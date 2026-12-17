#include "app.h"

#include "pathutil.h"

#include <FL/Fl.H>

#include <ctime>
#include <new>
#include <thread>

namespace fs = std::filesystem;

namespace np {
namespace {

constexpr std::size_t kMinPasswordLength = 8;

// Runs `work` on another thread, then `done` with its result on this one.
// `work` must not use the App: the program may end while it is running.
void run_on_thread(std::function<void()> work, std::function<void()> done) {
    std::thread([work = std::move(work), done = std::move(done)]() mutable {
        work();
        ui::post(std::move(done));
    }).detach();
}

template <typename Work, typename Done>
void run_async(Work work, Done done) {
    auto result = std::make_shared<decltype(work())>();
    run_on_thread([result, work = std::move(work)]() mutable { *result = work(); },
                  [result, done = std::move(done)]() mutable { done(*result); });
}

struct DerivedKey {
    SealHeader header;
    SecretBytes key;
    std::string error;
};

DerivedKey derive(const std::string &password, const SealHeader &header) {
    DerivedKey result;
    result.header = header;
    try {
        result.key = derive_key(password, header.salt.data(), header.salt.size(), header.kdf);
    } catch (const std::bad_alloc &) {
        result.error = "Not enough free memory: NotePass needs " + std::to_string(header.kdf.memory_kib / 1024) +
                       " MiB for a moment to check the password. Close other programs and try again.";
    } catch (const std::exception &e) {
        result.error = e.what();
    }
    return result;
}

std::string check_new_password(const std::string &first, const std::string &second) {
    if (utf8_length(first) < kMinPasswordLength) return "The password must have at least 8 characters.";
    if (first != second) return "The two passwords are not the same.";
    return {};
}

void wipe(std::vector<std::string> &passwords) {
    for (auto &p : passwords) secure_wipe(p);
}

std::string time_now() {
    const std::time_t now = std::time(nullptr);
    char text[16] = "";
    if (const std::tm *local = std::localtime(&now)) std::strftime(text, sizeof text, "%H:%M", local);
    return text;
}

}  // namespace

App::App(fs::path exe, bool just_updated) : exe_(std::move(exe)), just_updated_(just_updated) {}
App::~App() = default;

void App::run() {
    if (load()) Fl::run();
}

// ── Start ────────────────────────────────────────────────────────────────

bool App::load() {
    const auto fail = [](const std::string &text) {
        ui::show_message("NotePass cannot continue", text);
        return false;
    };
    instance_ = std::make_unique<SingleInstance>(exe_);
    if (!instance_->acquired()) return fail("This NotePass file is already open in another window.");

    Bytes file, payload;
    std::string error;
    if (!read_whole_file(exe_, file, &error)) return fail(error);
    switch (split_image(file, stub_, payload)) {
    case SplitResult::Ok:
        if (auto header = parse_seal_header(payload, &error)) {
            stored_.push_back({std::move(payload), *header});
            show_unlock({});
            return true;
        }
        return fail(error + " The file was not changed.");
    case SplitResult::NoPayload:
        if (find_stored_in_leftovers()) {
            recovering_ = true;
            show_unlock("This program holds no note yet, but a save or update next to it was interrupted. Unlock to "
                        "bring that note back. To start empty instead, first move " +
                        path_utf8(leftover_name_) + " to another folder.");
        } else {
            show_first_start();
        }
        return true;
    case SplitResult::Damaged:
        break;
    }
    std::string text = "The note stored in this NotePass file is damaged or cut off. The file was not changed. If you "
                       "have a backup copy of this file, use that one.";
    if (find_stored_in_leftovers())
        text += " An interrupted save also left a copy in the same folder: " + path_utf8(leftover_name_) + ".";
    return fail(text);
}

// This program holds no readable note, but a file from an interrupted save or
// update might.
bool App::find_stored_in_leftovers() {
    for (const auto &path : find_leftovers(exe_)) {
        Bytes file, stub, payload;
        if (!read_whole_file(path, file, nullptr) || split_image(file, stub, payload) != SplitResult::Ok) continue;
        const auto header = parse_seal_header(payload, nullptr);
        if (!header) continue;
        if (stored_.empty()) leftover_name_ = path.filename();
        stored_.push_back({std::move(payload), *header});
    }
    return !stored_.empty();
}

void App::show_first_start() {
    form_ = std::make_unique<ui::PasswordForm>(ui::PasswordForm::Content{
        "Welcome to NotePass",
        {"Choose a password for this notepad. Your notes and settings are encrypted and kept inside this program file."},
        "There is no way to recover a forgotten password.",
        {"Password (at least 8 characters)", "Repeat password"},
        "Create notepad"});
    form_->on_submit = [this](std::vector<std::string> passwords) { create(std::move(passwords)); };
}

void App::create(std::vector<std::string> passwords) {
    const std::string problem = check_new_password(passwords[0], passwords[1]);
    if (!problem.empty()) {
        wipe(passwords);
        form_->set_error(problem);
        return;
    }
    form_->set_busy("Securing your notepad…");
    run_async(
        [passwords]() mutable {
            auto result = derive(passwords[0], new_seal_header());
            wipe(passwords);
            return result;
        },
        [this](DerivedKey &result) {
            form_->set_busy({});
            if (!result.error.empty()) return form_->set_error(result.error);
            header_ = result.header;
            key_ = std::move(result.key);
            std::string error;
            if (!save(&error)) {
                key_.wipe();
                return form_->set_error("Could not save into the program file: " + error +
                                        " Move NotePass to a folder you can write to (for example Documents) and "
                                        "start it again.");
            }
            remove_leftovers(exe_);
            Document empty;
            open_editor(empty);
            editor_->set_status("Your notepad is ready. Everything you write is encrypted when you save.");
        });
    wipe(passwords);
}

void App::show_unlock(const std::string &notice) {
    ui::PasswordForm::Content content{"NotePass is locked", {}, {}, {"Password"}, "Unlock"};
    if (!notice.empty()) content.texts.push_back(notice);
    form_ = std::make_unique<ui::PasswordForm>(std::move(content));
    form_->on_submit = [this](std::vector<std::string> passwords) { unlock(std::move(passwords[0])); };
}

void App::unlock(std::string password) {
    if (password.empty()) return;
    struct Result {
        OpenResult opened = OpenResult::Damaged;
        DerivedKey derived;
        Document doc;
    };
    form_->set_busy("Unlocking…");
    run_async(
        [password, stored = stored_]() mutable {
            Result result;
            for (const auto &candidate : stored) {
                result.derived = derive(password, candidate.header);
                if (!result.derived.error.empty()) break;
                result.opened = open_sealed(candidate.payload, result.derived.key, result.doc);
                if (result.opened == OpenResult::Ok) break;
            }
            secure_wipe(password);
            return result;
        },
        [this](Result &result) {
            form_->set_busy({});
            if (!result.derived.error.empty()) return form_->set_error(result.derived.error);
            if (result.opened == OpenResult::WrongPassword) return form_->set_error("Wrong password.");
            if (result.opened == OpenResult::Damaged)
                return form_->set_error("The stored note could not be read. The file was not changed.");
            header_ = result.derived.header;
            key_ = std::move(result.derived.key);
            stored_.clear();
            open_editor(result.doc);
            if (recovering_) {
                editor_->set_modified(true);
                if (!save()) return;  // everything stays where it is
                editor_->set_status("Your note was brought back from an interrupted save.");
            }
            // The note in the program file has just proved to be readable.
            remove_leftovers(exe_);
        });
    secure_wipe(password);
}

void App::open_editor(Document &doc) {
    settings_ = saved_settings_ = doc.settings;
    unknown_ = std::move(doc.unknown);
    ui::apply_style(settings_);
    editor_ = std::make_unique<ui::EditorWindow>(doc.text, settings_);
    editor_->on_save = [this] { save(); };
    editor_->on_password = [this] { show_change_password(); };
    editor_->on_settings = [this] { show_settings(); };
    editor_->on_close = [this] { close(); };
    editor_->on_update = [this] { install_update(); };
    editor_->on_whats_new = [this] { open_url(release_->page_url); };
    editor_->on_pin = [this] {
        settings_.on_top = !settings_.on_top;
        change_settings();
    };
    editor_->on_font_size = [this](int size) {
        settings_.font_size = size;
        change_settings();
    };
    editor_->set_status(just_updated_ ? std::string("NotePass was updated to version ") + update::current_version() + "."
                                      : "Unlocked");
    just_updated_ = false;
    form_->hide();
}

// ── Saving ───────────────────────────────────────────────────────────────

// Encrypts the note and settings and writes them into the program file.
bool App::save(std::string *error_out) {
    std::string error;
    Document doc;
    if (editor_) {
        doc.text = editor_->text();
        editor_->store_size(settings_);
        editor_->set_busy("Saving…");
    }
    doc.settings = settings_;
    doc.unknown = unknown_;
    try {
        const Bytes sealed = seal(doc, key_, header_);
        // Decrypt what is about to be written and compare, so a fault can
        // never replace a good note with an unreadable one.
        Document check;
        if (open_sealed(sealed, key_, check) != OpenResult::Ok || check.text != doc.text)
            throw std::runtime_error("The encryption self-check failed. Nothing was written.");
        const auto outcome = replace_file_atomically(exe_, join_image(stub_, sealed),
                                                     [this](const fs::path &next) { instance_->before_swap(next); });
        instance_->after_swap(outcome.ok);
        if (!outcome.moved_aside.empty()) moved_aside_ = outcome.moved_aside;
        if (!outcome.ok) error = outcome.error;
    } catch (const std::exception &e) {
        error = e.what();
    }
    if (error.empty()) saved_settings_ = settings_;
    if (editor_) {
        editor_->set_busy({});
        if (error.empty()) editor_->set_modified(false);
        editor_->set_status(error.empty() ? "Saved at " + time_now() : "Not saved: " + error, !error.empty());
    }
    if (error_out) *error_out = error;
    return error.empty();
}

bool App::has_unsaved_changes() {
    editor_->store_size(settings_);
    return editor_->modified() || settings_ != saved_settings_;
}

void App::close() {
    bool store = has_unsaved_changes();  // settings and window size are kept without asking
    if (editor_->modified()) {
        const auto choice = ui::ask_save_changes();
        if (choice == ui::CloseChoice::Cancel) return;
        store = choice == ui::CloseChoice::Save;
    }
    std::string error;
    if (store && !save(&error)) {
        ui::show_message("Not saved", error);
        return;
    }
    editor_->hide();
}

// ── Settings and password ────────────────────────────────────────────────

void App::change_settings() {
    ui::apply_style(settings_);
    editor_->apply(settings_);
}

void App::show_settings() {
    settings_window_ = std::make_unique<ui::SettingsWindow>(settings_, update::current_version(), update::enabled());
    settings_window_->on_change = [this] { change_settings(); };
    settings_window_->on_check_update = [this] { check_update(); };
}

void App::show_change_password() {
    form_ = std::make_unique<ui::PasswordForm>(ui::PasswordForm::Content{
        "Change password",
        {},
        {},
        {"Current password", "New password (at least 8 characters)", "Repeat new password"},
        "Change password",
        true});
    form_->on_submit = [this](std::vector<std::string> passwords) { change_password(std::move(passwords)); };
}

void App::change_password(std::vector<std::string> passwords) {
    const std::string problem = check_new_password(passwords[1], passwords[2]);
    if (!problem.empty()) {
        wipe(passwords);
        form_->set_error(problem, 1);
        return;
    }
    struct Result {
        DerivedKey current, next;
    };
    form_->set_busy("Changing password…");
    run_async(
        [passwords, header = header_]() mutable {
            Result result;
            result.current = derive(passwords[0], header);
            if (result.current.error.empty()) result.next = derive(passwords[1], new_seal_header());
            wipe(passwords);
            return result;
        },
        [this](Result &result) {
            form_->set_busy({});
            const std::string &error = result.current.error.empty() ? result.next.error : result.current.error;
            if (!error.empty()) return form_->set_error(error);
            if (!keys_equal(result.current.key, key_)) return form_->set_error("The current password is wrong.");
            std::swap(key_, result.next.key);
            std::swap(header_, result.next.header);
            std::string save_error;
            if (!save(&save_error)) {
                std::swap(key_, result.next.key);
                std::swap(header_, result.next.header);
                return form_->set_error("The password was not changed: " + save_error);
            }
            form_->hide();
            editor_->set_status("Password changed at " + time_now());
        });
    wipe(passwords);
}

// ── Updates ──────────────────────────────────────────────────────────────

void App::check_update() {
    const auto report = [this](const std::string &text) {
        if (settings_window_) settings_window_->set_update_status(text);
    };
    if (checking_update_) return;
    checking_update_ = true;
    report("Checking for updates…");
    struct Result {
        update::CheckStatus status;
        update::Release release;
        std::string error;
    };
    run_async(
        [] {
            Result result;
            result.status = update::check(result.release, result.error);
            return result;
        },
        [this, report](Result &result) {
            checking_update_ = false;
            switch (result.status) {
            case update::CheckStatus::Available:
                release_ = result.release;
                editor_->offer_update(release_->version);
                report("NotePass " + release_->version + " is available. Close this window to install it.");
                break;
            case update::CheckStatus::UpToDate:
                report("You have the latest version.");
                break;
            case update::CheckStatus::Failed:
                report("Could not check for updates. " + result.error);
                break;
            }
        });
}

void App::install_update() {
    struct Result {
        Bytes program;
        std::string error;
    };
    editor_->set_busy("Downloading NotePass " + release_->version + "…");
    run_async(
        [release = *release_] {
            Result result;
            try {
                update::download(release, result.program, result.error);
            } catch (const std::exception &e) {
                result.error = e.what();
            }
            return result;
        },
        [this](Result &result) {
            editor_->set_busy({});
            if (!result.error.empty()) return editor_->set_status("Update failed: " + result.error, true);
            // Put the note into the new program and let that replace this one,
            // with the same safe steps as every save.
            std::swap(stub_, result.program);
            if (!save()) {
                std::swap(stub_, result.program);
                return;
            }
            restart_ = true;
            editor_->hide();
        });
}

}  // namespace np
