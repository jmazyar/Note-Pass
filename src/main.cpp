// NotePass: a password-protected notepad that keeps its notes and settings,
// encrypted, inside its own executable file.
#include "app.h"
#include "image.h"
#include "pathutil.h"
#include "platform.h"
#include "program_size.h"
#include "ui.h"
#include "updater.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <string_view>
#include <thread>

namespace fs = std::filesystem;
using namespace np;

namespace {

constexpr int kWaitForPreviousMs = 15000;

// For the release workflow: does this build recognise its own file as empty,
// holding a note, or damaged?
int print_storage_status() {
    std::vector<std::uint8_t> file, stub, payload;
    if (!read_whole_file(current_exe_path(), file, nullptr)) return 1;
    const char *status = "damaged";
    if (!program_size(file)) status = "unknown program format";
    else if (auto result = split_image(file, stub, payload); result == SplitResult::NoPayload) status = "empty";
    else if (result == SplitResult::Ok && parse_seal_header(payload, nullptr)) status = "note";
    std::printf("%s\n", status);
    return 0;
}

// Windows helper: waits for the previous process to end, then deletes the
// program file it had to move aside while saving.
int clean_up_after(std::uint64_t pid) {
    wait_for_process_exit(pid, kWaitForPreviousMs);
    const fs::path exe = current_exe_path();
    if (!has_complete_payload(exe)) return 0;  // keep the old copy if the new file looks incomplete
    for (int attempt = 0; attempt < 20 && !find_leftovers(exe).empty(); ++attempt) {
        remove_leftovers(exe);
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    return 0;
}

void run(bool just_updated) {
    fs::path exe = current_exe_path();
#if defined(_WIN32)
    exe = restore_moved_aside(exe);
#endif
    fs::path named = exe;  // on macOS: NotePass.app/Contents/MacOS/notepass
#if defined(__APPLE__)
    if (named.parent_path().parent_path().filename() == "Contents") named = named.parent_path().parent_path().parent_path();
#endif
    ui::init(path_utf8(named.stem()));
    fs::path moved_aside;
    bool restart = false;
    {
        App app(exe, just_updated);
        app.run();
        moved_aside = app.moved_aside();
        restart = app.restart_requested();
    }  // releases the single-instance lock and erases the key

    const std::string pid = std::to_string(current_pid());
    if (restart) spawn_detached(exe, {"--wait-for", pid, "--updated"});
    else if (!moved_aside.empty()) spawn_detached(exe, {"--cleanup-after", pid});
}

}  // namespace

int main(int argc, char **argv) {
    try {
        bool just_updated = false;
        for (int i = 1; i < argc; ++i) {
            const std::string_view arg = argv[i];
            const auto pid = [&] { return i + 1 < argc ? std::strtoull(argv[++i], nullptr, 10) : 0; };
            if (arg == "--version") return std::printf("NotePass %s\n", update::current_version()), 0;
            if (arg == "--storage-status") return print_storage_status();
            if (arg == "--cleanup-after") return clean_up_after(pid());
            if (arg == "--wait-for") wait_for_process_exit(pid(), kWaitForPreviousMs);
            if (arg == "--updated") just_updated = true;
        }
        run(just_updated);
    } catch (const std::exception &e) {
        show_fatal_error(std::string("NotePass stopped because of an unexpected error: ") + e.what());
        return 1;
    }
    std::_Exit(0);  // do not wait for an update check that is still running
}
