#include "platform.h"

#include "crypto.h"
#include "pathutil.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <stdexcept>
#include <thread>

#if defined(_WIN32)
#  include <windows.h>
#  include <shellapi.h>
#else
#  include <cerrno>
#  include <csignal>
#  include <cstddef>
#  include <cstdlib>
#  include <cstring>
#  include <fcntl.h>
#  include <spawn.h>
#  include <sys/socket.h>
#  include <sys/stat.h>
#  include <sys/un.h>
#  include <sys/wait.h>
#  include <sys/file.h>
#  include <unistd.h>
#  if defined(__APPLE__)
#    include <mach-o/dyld.h>
#  endif
extern char **environ;
#endif

namespace fs = std::filesystem;

namespace np {
namespace {

[[maybe_unused]] std::string hex_bytes(const std::uint8_t *p, std::size_t n) {
    static const char *digits = "0123456789abcdef";
    std::string s;
    for (std::size_t i = 0; i < n; ++i) {
        s += digits[p[i] >> 4];
        s += digits[p[i] & 15];
    }
    return s;
}

#if !defined(__APPLE__)
// Stable identifier for "this NotePass file", used for the instance lock.
std::string path_key(const fs::path &exe) {
    std::string s = path_utf8(exe);
#if defined(_WIN32)
    std::transform(s.begin(), s.end(), s.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
#endif
    std::uint64_t h = 1469598103934665603ull;  // FNV-1a 64
    for (unsigned char c : s) {
        h ^= c;
        h *= 1099511628211ull;
    }
    std::uint8_t b[8];
    for (int i = 0; i < 8; ++i) b[i] = static_cast<std::uint8_t>(h >> (8 * i));
    return hex_bytes(b, 8);
}
#endif

}  // namespace

#if defined(_WIN32)

namespace {

std::wstring widen(const std::string &s) {
    if (s.empty()) return {};
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring w(static_cast<std::size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(), n);
    return w;
}

// Quote one argument following the rules of CommandLineToArgvW.
void append_quoted(std::wstring &cmd, const std::wstring &arg) {
    if (!cmd.empty()) cmd += L' ';
    if (!arg.empty() && arg.find_first_of(L" \t\n\v\"") == std::wstring::npos) {
        cmd += arg;
        return;
    }
    cmd += L'"';
    for (auto it = arg.begin();; ++it) {
        std::size_t backslashes = 0;
        while (it != arg.end() && *it == L'\\') {
            ++it;
            ++backslashes;
        }
        if (it == arg.end()) {
            cmd.append(backslashes * 2, L'\\');
            break;
        }
        if (*it == L'"') {
            cmd.append(backslashes * 2 + 1, L'\\');
            cmd += L'"';
        } else {
            cmd.append(backslashes, L'\\');
            cmd += *it;
        }
    }
    cmd += L'"';
}

std::wstring command_line(const fs::path &program, const std::vector<std::string> &args) {
    std::wstring cmd;
    append_quoted(cmd, program.wstring());
    for (const auto &a : args) append_quoted(cmd, widen(a));
    return cmd;
}

}  // namespace

fs::path current_exe_path() {
    static const fs::path cached = [] {
        std::wstring buf(MAX_PATH, L'\0');
        for (;;) {
            DWORD n = GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()));
            if (n == 0) throw std::runtime_error("Cannot determine the program location.");
            if (n < buf.size()) {
                buf.resize(n);
                break;
            }
            buf.resize(buf.size() * 2);
        }
        return fs::absolute(fs::path(buf));
    }();
    return cached;
}

std::uint64_t current_pid() { return GetCurrentProcessId(); }

void wait_for_process_exit(std::uint64_t pid, int timeout_ms) {
    HANDLE h = OpenProcess(SYNCHRONIZE, FALSE, static_cast<DWORD>(pid));
    if (!h) return;  // already gone
    WaitForSingleObject(h, static_cast<DWORD>(timeout_ms));
    CloseHandle(h);
}

bool spawn_detached(const fs::path &program, const std::vector<std::string> &args) {
    std::wstring cmd = command_line(program, args);
    STARTUPINFOW si{};
    si.cb = sizeof si;
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(program.c_str(), cmd.data(), nullptr, nullptr, FALSE,
                        CREATE_NO_WINDOW | CREATE_NEW_PROCESS_GROUP, nullptr, nullptr, &si, &pi))
        return false;
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return true;
}

int run_capture(const fs::path &program, const std::vector<std::string> &args,
                std::string &stdout_text, std::size_t max_output) {
    stdout_text.clear();
    SECURITY_ATTRIBUTES sa{sizeof sa, nullptr, TRUE};
    HANDLE read_end = nullptr, write_end = nullptr;
    if (!CreatePipe(&read_end, &write_end, &sa, 0)) return -1;
    SetHandleInformation(read_end, HANDLE_FLAG_INHERIT, 0);
    HANDLE nul = CreateFileW(L"NUL", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                             &sa, OPEN_EXISTING, 0, nullptr);

    std::wstring cmd = command_line(program, args);
    STARTUPINFOW si{};
    si.cb = sizeof si;
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = nul;
    si.hStdOutput = write_end;
    si.hStdError = nul;
    PROCESS_INFORMATION pi{};
    BOOL started = CreateProcessW(program.c_str(), cmd.data(), nullptr, nullptr, TRUE,
                                  CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi);
    CloseHandle(write_end);
    if (nul != INVALID_HANDLE_VALUE) CloseHandle(nul);
    if (!started) {
        CloseHandle(read_end);
        return -1;
    }
    char buf[4096];
    DWORD got = 0;
    while (ReadFile(read_end, buf, sizeof buf, &got, nullptr) && got > 0) {
        if (stdout_text.size() + got > max_output) {
            TerminateProcess(pi.hProcess, 1);
            break;
        }
        stdout_text.append(buf, got);
    }
    CloseHandle(read_end);
    WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD code = 1;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return static_cast<int>(code);
}

fs::path system_tool(const char *name) {
    wchar_t dir[MAX_PATH];
    UINT n = GetSystemDirectoryW(dir, MAX_PATH);
    fs::path base = (n > 0 && n < MAX_PATH) ? fs::path(dir) : fs::path(L"C:\\Windows\\System32");
    return base / (widen(name) + L".exe");
}

fs::path make_private_temp_dir() {
    wchar_t buf[MAX_PATH + 1];
    DWORD n = GetTempPathW(MAX_PATH + 1, buf);
    if (n == 0 || n > MAX_PATH) throw std::runtime_error("Cannot find the temporary folder.");
    std::uint8_t r[8];
    random_bytes(r, sizeof r);
    fs::path dir = fs::path(buf) / ("NotePass-" + hex_bytes(r, sizeof r));
    fs::create_directories(dir);
    return dir;
}

void open_url(const std::string &url) {
    if (url.rfind("https://", 0) != 0) return;
    ShellExecuteW(nullptr, L"open", widen(url).c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

bool system_prefers_dark() {
    DWORD light = 1, size = sizeof light;
    RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                 L"AppsUseLightTheme", RRF_RT_REG_DWORD, nullptr, &light, &size);
    return light == 0;
}

SingleInstance::SingleInstance(const fs::path &exe) {
    std::wstring name = L"Local\\NotePass-" + widen(path_key(exe));
    HANDLE h = CreateMutexW(nullptr, TRUE, name.c_str());
    if (!h) return;
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        CloseHandle(h);
        return;
    }
    handle_ = h;
    acquired_ = true;
}

SingleInstance::~SingleInstance() {
    if (handle_) {
        ReleaseMutex(static_cast<HANDLE>(handle_));
        CloseHandle(static_cast<HANDLE>(handle_));
    }
}

void SingleInstance::before_swap(const fs::path &) {}
void SingleInstance::after_swap(bool) {}

void show_fatal_error(const std::string &message) {
    MessageBoxW(nullptr, widen(message).c_str(), L"NotePass", MB_OK | MB_ICONERROR);
}

#else  // Linux and macOS

namespace {

std::vector<char *> make_argv(std::vector<std::string> &storage) {
    std::vector<char *> argv;
    for (auto &s : storage) argv.push_back(s.data());
    argv.push_back(nullptr);
    return argv;
}

bool process_alive(std::uint64_t pid) {
    if (::kill(static_cast<pid_t>(pid), 0) != 0 && errno == ESRCH) return false;
#if defined(__APPLE__)
    return true;
#else
    // An exited process whose parent has not collected it yet is a zombie.
    std::FILE *stat = std::fopen(("/proc/" + std::to_string(pid) + "/stat").c_str(), "r");
    if (!stat) return false;
    char line[256] = "";
    const bool read = std::fgets(line, sizeof line, stat) != nullptr;
    std::fclose(stat);
    const char *close = std::strrchr(line, ')');
    return read && !(close && close[1] == ' ' && close[2] == 'Z');
#endif
}

}  // namespace

fs::path current_exe_path() {
    static const fs::path cached = [] {
        std::error_code ec;
#if defined(__APPLE__)
        std::uint32_t size = 0;
        _NSGetExecutablePath(nullptr, &size);
        std::string buf(size, '\0');
        if (_NSGetExecutablePath(buf.data(), &size) != 0)
            throw std::runtime_error("Cannot determine the program location.");
        buf.resize(std::strlen(buf.c_str()));
        fs::path p = fs::canonical(fs::path(buf), ec);
#else
        fs::path p = fs::read_symlink("/proc/self/exe", ec);
#endif
        if (ec) throw std::runtime_error("Cannot determine the program location.");
        return p;
    }();
    return cached;
}

std::uint64_t current_pid() { return static_cast<std::uint64_t>(::getpid()); }

void wait_for_process_exit(std::uint64_t pid, int timeout_ms) {
    auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
    while (process_alive(pid) && std::chrono::steady_clock::now() < deadline)
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
}

bool spawn_detached(const fs::path &program, const std::vector<std::string> &args) {
    std::vector<std::string> storage{program.string()};
    storage.insert(storage.end(), args.begin(), args.end());
    auto argv = make_argv(storage);
    posix_spawnattr_t attr;
    posix_spawnattr_init(&attr);
    posix_spawnattr_setflags(&attr, POSIX_SPAWN_SETSID);
    pid_t pid = 0;
    const bool search = program.string().find('/') == std::string::npos;
    int rc = search ? posix_spawnp(&pid, storage[0].c_str(), nullptr, &attr, argv.data(), environ)
                    : posix_spawn(&pid, storage[0].c_str(), nullptr, &attr, argv.data(), environ);
    posix_spawnattr_destroy(&attr);
    return rc == 0;
}

int run_capture(const fs::path &program, const std::vector<std::string> &args,
                std::string &stdout_text, std::size_t max_output) {
    stdout_text.clear();
    int fds[2];
#if defined(__APPLE__)
    if (::pipe(fds) != 0) return -1;
    ::fcntl(fds[0], F_SETFD, FD_CLOEXEC);
    ::fcntl(fds[1], F_SETFD, FD_CLOEXEC);
#else
    if (::pipe2(fds, O_CLOEXEC) != 0) return -1;
#endif

    posix_spawn_file_actions_t actions;
    posix_spawn_file_actions_init(&actions);
    posix_spawn_file_actions_addopen(&actions, 0, "/dev/null", O_RDONLY, 0);
    posix_spawn_file_actions_adddup2(&actions, fds[1], 1);
    posix_spawn_file_actions_addopen(&actions, 2, "/dev/null", O_WRONLY, 0);

    std::vector<std::string> storage{program.string()};
    storage.insert(storage.end(), args.begin(), args.end());
    auto argv = make_argv(storage);
    pid_t pid = 0;
    const bool search = program.string().find('/') == std::string::npos;
    int rc = search ? posix_spawnp(&pid, storage[0].c_str(), &actions, nullptr, argv.data(), environ)
                    : posix_spawn(&pid, storage[0].c_str(), &actions, nullptr, argv.data(), environ);
    posix_spawn_file_actions_destroy(&actions);
    ::close(fds[1]);
    if (rc != 0) {
        ::close(fds[0]);
        return -1;
    }
    char buf[4096];
    for (;;) {
        ssize_t n = ::read(fds[0], buf, sizeof buf);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) break;
        if (stdout_text.size() + static_cast<std::size_t>(n) > max_output) {
            ::kill(pid, SIGKILL);
            break;
        }
        stdout_text.append(buf, static_cast<std::size_t>(n));
    }
    ::close(fds[0]);
    int status = 0;
    while (::waitpid(pid, &status, 0) < 0 && errno == EINTR) {
    }
    return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

fs::path system_tool(const char *name) {
#if defined(__APPLE__)
    return fs::path("/usr/bin") / name;  // curl and ditto ship with macOS
#else
    return fs::path(name);
#endif
}

fs::path make_private_temp_dir() {
    const char *base = std::getenv("TMPDIR");
    std::string tmpl = std::string(base && *base ? base : "/tmp") + "/notepass-XXXXXX";
    if (!::mkdtemp(tmpl.data())) throw std::runtime_error("Cannot create a temporary folder.");
    return fs::path(tmpl);
}

void open_url(const std::string &url) {
    if (url.rfind("https://", 0) != 0) return;
#if defined(__APPLE__)
    spawn_detached("/usr/bin/open", {url});
#else
    spawn_detached("xdg-open", {url});
#endif
}

bool system_prefers_dark() {
    std::string answer;
#if defined(__APPLE__)
    run_capture("/usr/bin/defaults", {"read", "-g", "AppleInterfaceStyle"}, answer);
    return answer.find("Dark") != std::string::npos;
#else
    run_capture("gsettings", {"get", "org.gnome.desktop.interface", "color-scheme"}, answer);
    return answer.find("dark") != std::string::npos;
#endif
}

FileLock::~FileLock() {
    if (next_ >= 0) ::close(next_);
    if (fd_ >= 0) ::close(fd_);
}

FileLock::Result FileLock::lock(const fs::path &path) {
    for (int attempt = 0; attempt < 10; ++attempt) {
        int fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
        if (fd < 0) return Result::Unavailable;
        if (::flock(fd, LOCK_EX | LOCK_NB) != 0) {
            const bool busy = errno == EWOULDBLOCK;
            ::close(fd);
            return busy ? Result::Busy : Result::Unavailable;
        }
        // The file may have been replaced between open and flock; then this is
        // a lock on the old, nameless file. Try again with the current one.
        struct stat locked{}, named{};
        if (::fstat(fd, &locked) == 0 && ::stat(path.c_str(), &named) == 0 &&
            locked.st_dev == named.st_dev && locked.st_ino == named.st_ino) {
            if (fd_ >= 0) ::close(fd_);
            fd_ = fd;
            return Result::Locked;
        }
        ::close(fd);
    }
    return Result::Busy;
}

void FileLock::prepare(const fs::path &next) {
    if (next_ >= 0) ::close(next_);
    next_ = ::open(next.c_str(), O_RDONLY | O_CLOEXEC);
    if (next_ >= 0 && ::flock(next_, LOCK_EX | LOCK_NB) != 0) {
        ::close(next_);
        next_ = -1;
    }
}

void FileLock::finish(bool replaced) {
    if (replaced && next_ >= 0) {
        if (fd_ >= 0) ::close(fd_);
        fd_ = next_;
    } else if (next_ >= 0) {
        ::close(next_);
    }
    next_ = -1;
}

#if defined(__APPLE__)
// macOS has no abstract sockets, so the program file itself is locked.
SingleInstance::SingleInstance(const fs::path &exe) {
    // Unavailable (for example on some network drives): do not block the user.
    acquired_ = lock_.lock(exe) != FileLock::Result::Busy;
}
SingleInstance::~SingleInstance() = default;
void SingleInstance::before_swap(const fs::path &next) { lock_.prepare(next); }
void SingleInstance::after_swap(bool replaced) { lock_.finish(replaced); }
#else
SingleInstance::SingleInstance(const fs::path &exe) {
    int fd = ::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) {
        acquired_ = true;  // cannot check; do not block the user
        return;
    }
    // Abstract socket: exists only in memory, disappears with the process.
    sockaddr_un addr{};
    addr.sun_family = AF_UNIX;
    const std::string name = "notepass-" + path_key(exe);
    std::memcpy(addr.sun_path + 1, name.data(), name.size());
    socklen_t len = static_cast<socklen_t>(offsetof(sockaddr_un, sun_path) + 1 + name.size());
    if (::bind(fd, reinterpret_cast<sockaddr *>(&addr), len) != 0) {
        ::close(fd);
        return;
    }
    fd_ = fd;
    acquired_ = true;
}

void SingleInstance::before_swap(const fs::path &) {}
void SingleInstance::after_swap(bool) {}

SingleInstance::~SingleInstance() {
    if (fd_ >= 0) ::close(fd_);
}
#endif

void show_fatal_error(const std::string &message) { std::fprintf(stderr, "NotePass: %s\n", message.c_str()); }

#endif

}  // namespace np
