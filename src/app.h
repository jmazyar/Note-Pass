// What NotePass does: create, unlock, save, change the password, update.
#pragma once

#include "image.h"
#include "platform.h"
#include "ui.h"
#include "updater.h"
#include "vault.h"

#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace np {

class App {
public:
    App(std::filesystem::path exe, bool just_updated);
    ~App();

    void run();  // returns when the program should end

    bool restart_requested() const { return restart_; }
    // Windows: the old program file, to be deleted after this process ended.
    const std::filesystem::path &moved_aside() const { return moved_aside_; }

private:
    using Bytes = std::vector<std::uint8_t>;
    struct Stored {
        Bytes payload;
        SealHeader header;
    };

    bool load();
    bool find_stored_in_leftovers();
    void show_first_start();
    void show_unlock(const std::string &notice);
    void create(std::vector<std::string> passwords);
    void unlock(std::string password);
    void open_editor(Document &doc);

    bool save(std::string *error = nullptr);
    bool has_unsaved_changes();
    void close();
    void change_settings();
    void show_settings();
    void show_change_password();
    void change_password(std::vector<std::string> passwords);

    void check_update(bool quiet);
    void install_update();

    std::filesystem::path exe_;
    std::unique_ptr<SingleInstance> instance_;
    Bytes stub_;                  // this program without stored data
    std::vector<Stored> stored_;  // what can be unlocked; several only when recovering
    std::filesystem::path leftover_name_;
    bool recovering_ = false;

    SealHeader header_;
    SecretBytes key_;
    Settings settings_, saved_settings_;
    std::map<std::string, std::string> unknown_;

    std::unique_ptr<ui::PasswordForm> form_;
    std::unique_ptr<ui::EditorWindow> editor_;
    std::unique_ptr<ui::SettingsWindow> settings_window_;

    std::filesystem::path moved_aside_;
    std::optional<update::Release> release_;
    bool just_updated_ = false, checking_update_ = false, restart_ = false;
};

}  // namespace np
