// Small operating-system helpers (Windows, macOS and Linux).
#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace np {

// Absolute path of the running executable (resolved once at startup and
// cached; later renames of the file do not change it).
std::filesystem::path current_exe_path();

std::uint64_t current_pid();

// Waits until the process exits or the timeout elapses.
void wait_for_process_exit(std::uint64_t pid, int timeout_ms);

// Start a program without waiting for it. No console window on Windows.
bool spawn_detached(const std::filesystem::path &program, const std::vector<std::string> &args);

// Run a program, capture its standard output, wait for it to finish.
// Returns the exit code, or -1 if it could not be started.
int run_capture(const std::filesystem::path &program, const std::vector<std::string> &args,
                std::string &stdout_text, std::size_t max_output = 16u << 20);

// Where helper programs live: on Windows the full path of curl.exe/tar.exe
// in System32 (never a copy from the current folder); on Linux the bare name,
// looked up in PATH.
std::filesystem::path system_tool(const char *name);

// A fresh private directory in the system temp folder.
std::filesystem::path make_private_temp_dir();

void open_url(const std::string &url);

// The light/dark choice in the system settings (false if unknown).
bool system_prefers_dark();

#if !defined(_WIN32)
// Advisory lock on a file itself (kernel state only, nothing on disk). Used
// for the single-instance check on macOS.
class FileLock {
public:
    FileLock() = default;
    ~FileLock();
    FileLock(const FileLock &) = delete;
    FileLock &operator=(const FileLock &) = delete;

    enum class Result { Locked, Busy, Unavailable };
    Result lock(const std::filesystem::path &path);
    // Around replacing the file: lock the new file before it gets the name, so
    // the name never refers to an unlocked file; then keep or drop that lock.
    void prepare(const std::filesystem::path &next);
    void finish(bool replaced);

private:
    int fd_ = -1;
    int next_ = -1;
};
#endif

// Prevents two copies of the same NotePass file from running at once (they
// would overwrite each other's saves). Leaves nothing on disk.
class SingleInstance {
public:
    explicit SingleInstance(const std::filesystem::path &exe);
    ~SingleInstance();
    SingleInstance(const SingleInstance &) = delete;
    SingleInstance &operator=(const SingleInstance &) = delete;
    bool acquired() const { return acquired_; }
    // Call around replacing the program file (macOS locks the file itself).
    void before_swap(const std::filesystem::path &next);
    void after_swap(bool replaced);

private:
    bool acquired_ = false;
#if defined(_WIN32)
    void *handle_ = nullptr;
#elif defined(__APPLE__)
    FileLock lock_;
#else
    int fd_ = -1;
#endif
};

// Shows a native error box (used before the UI exists).
void show_fatal_error(const std::string &message);

}  // namespace np
