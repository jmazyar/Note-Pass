#include "image.h"

#include "crypto.h"
#include "pathutil.h"
#include "program_size.h"
#include "vault.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <system_error>
#include <thread>

#if defined(_WIN32)
#  include <windows.h>
#else
#  include <cerrno>
#  include <fcntl.h>
#  include <sys/stat.h>
#  include <unistd.h>
#endif

namespace fs = std::filesystem;

namespace np {

bool (*test_fault)(const char *step) = nullptr;

namespace {

bool fault(const char *step) { return test_fault && test_fault(step); }

// Assembled at run time so the program text never contains the full marker
// as one contiguous string that could be confused with a real trailer.
std::string trailer_magic() {
    std::string m = "NotePass";
    m += "~Data~v1";
    return m;  // 16 bytes
}

std::string random_hex(std::size_t bytes) {
    std::uint8_t b[16];
    random_bytes(b, bytes);
    return to_hex(b, bytes);
}

// Leftover names: ".<program file name>.<12 hex digits>.tmp" or ".old".
constexpr std::size_t kLeftoverRandom = 6;

std::string leftover_prefix(const fs::path &exe) {
    return "." + path_utf8(exe.filename()) + ".";
}

constexpr std::size_t kWriteChunk = 64 * 1024;

std::string system_error_text(int code) { return std::system_category().message(code); }

#if defined(_WIN32)
std::string last_error() { return system_error_text(static_cast<int>(GetLastError())); }

bool write_new_file(const fs::path &path, const std::vector<std::uint8_t> &bytes,
                    std::string &error) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        error = last_error();
        return false;
    }
    std::size_t done = 0;
    bool ok = true;
    while (done < bytes.size()) {
        DWORD chunk = static_cast<DWORD>(std::min<std::size_t>(bytes.size() - done, kWriteChunk));
        DWORD written = 0;
        if (done > 0 && fault("write")) SetLastError(ERROR_DISK_FULL), ok = false;
        if (!ok || !WriteFile(h, bytes.data() + done, chunk, &written, nullptr) || written == 0) {
            ok = false;
            break;
        }
        done += written;
    }
    if (ok && (fault("sync") || !FlushFileBuffers(h))) ok = false;
    if (!ok) error = last_error();
    CloseHandle(h);
    return ok;
}
#else
std::string last_error() { return system_error_text(errno); }

bool write_new_file(const fs::path &path, const std::vector<std::uint8_t> &bytes, mode_t mode,
                    std::string &error) {
    int fd = ::open(path.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
    if (fd < 0) {
        error = last_error();
        return false;
    }
    bool ok = true;
    std::size_t done = 0;
    while (done < bytes.size()) {
        if (done > 0 && fault("write")) {
            errno = ENOSPC;
            ok = false;
            break;
        }
        ssize_t r = ::write(fd, bytes.data() + done, std::min(bytes.size() - done, kWriteChunk));
        if (r < 0) {
            if (errno == EINTR) continue;
            ok = false;
            break;
        }
        done += static_cast<std::size_t>(r);
    }
    if (ok && ::fchmod(fd, mode) != 0) ok = false;
    if (ok && fault("sync")) {
        errno = EIO;
        ok = false;
    }
#if defined(__APPLE__)
    // fsync() on macOS does not flush the drive's cache; F_FULLFSYNC does.
    if (ok && ::fcntl(fd, F_FULLFSYNC) != 0 && ::fsync(fd) != 0) ok = false;
#else
    if (ok && ::fsync(fd) != 0) ok = false;
#endif
    if (!ok) error = last_error();
    if (::close(fd) != 0 && ok) {
        ok = false;
        error = last_error();
    }
    return ok;
}

void sync_directory(const fs::path &dir) {
    int fd = ::open(dir.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (fd >= 0) {
        ::fsync(fd);
        ::close(fd);
    }
}
#endif

}  // namespace

SplitResult split_image(const std::vector<std::uint8_t> &file, std::vector<std::uint8_t> &stub,
                        std::vector<std::uint8_t> &payload) {
    stub.clear();
    payload.clear();
    auto take = [&](std::size_t start, std::size_t size) {
        const auto first = file.begin() + static_cast<std::ptrdiff_t>(start);
        stub.assign(file.begin(), first);
        payload.assign(first, first + static_cast<std::ptrdiff_t>(size));
        return SplitResult::Ok;
    };

    const auto known_size = program_size(file);
    const std::size_t program = known_size.value_or(0);
    const std::string magic = trailer_magic();
    const bool has_trailer =
        file.size() >= program + kTrailerSize &&
        std::memcmp(file.data() + file.size() - magic.size(), magic.data(), magic.size()) == 0;
    std::size_t trailer_start = 0;  // where the trailer says the payload begins
    if (has_trailer) {
        const std::uint8_t *t = file.data() + file.size() - kTrailerSize;
        std::uint64_t len = 0;
        for (int i = 7; i >= 0; --i) len = (len << 8) | t[i];
        if (len != 0 && len <= file.size() - kTrailerSize - program) {
            trailer_start = file.size() - kTrailerSize - static_cast<std::size_t>(len);
            if (sealed_size_at(file.data() + trailer_start, static_cast<std::size_t>(len)) == len)
                return take(trailer_start, static_cast<std::size_t>(len));
        }
    } else if (program != 0 && file.size() == program) {
        stub = file;
        return SplitResult::NoPayload;
    }

    // Bytes follow the program, but the trailer is unusable. The payload also
    // describes itself, so look for its header.
    bool cut_off = false;
    static const std::string start = "NotePass";
    for (auto it = file.begin() + static_cast<std::ptrdiff_t>(program);; ++it) {
        it = std::search(it, file.end(), start.begin(), start.end());
        if (it == file.end()) break;
        const std::size_t pos = static_cast<std::size_t>(it - file.begin());
        const std::uint64_t size = sealed_size_at(file.data() + pos, file.size() - pos);
        if (size == 0) continue;
        if (size <= file.size() - pos) return take(pos, static_cast<std::size_t>(size));
        cut_off = true;
    }
    // A format this version does not know: the caller reports what is wrong.
    if (trailer_start != 0) return take(trailer_start, file.size() - kTrailerSize - trailer_start);
    if (has_trailer || cut_off || known_size) return SplitResult::Damaged;
    stub = file;
    return SplitResult::NoPayload;
}

std::vector<std::uint8_t> join_image(const std::vector<std::uint8_t> &stub,
                                     const std::vector<std::uint8_t> &payload) {
    std::vector<std::uint8_t> out;
    if (payload.empty()) return stub;
    out.reserve(stub.size() + payload.size() + kTrailerSize);
    out.insert(out.end(), stub.begin(), stub.end());
    out.insert(out.end(), payload.begin(), payload.end());
    std::uint64_t len = payload.size();
    for (int i = 0; i < 8; ++i) out.push_back(static_cast<std::uint8_t>(len >> (8 * i)));
    const std::string magic = trailer_magic();
    out.insert(out.end(), magic.begin(), magic.end());
    return out;
}

bool read_whole_file(const fs::path &path, std::vector<std::uint8_t> &out, std::string *error) {
#if defined(_WIN32)
    std::FILE *file = _wfopen(path.c_str(), L"rb");
#else
    std::FILE *file = std::fopen(path.c_str(), "rb");
#endif
    if (!file) {
        if (error) *error = "Cannot open " + path_utf8(path) + ".";
        return false;
    }
    std::error_code ec;
    const auto size = fs::file_size(path, ec);
    bool ok = !ec;
    if (ok) {
        out.resize(static_cast<std::size_t>(size));
        ok = std::fread(out.data(), 1, out.size(), file) == out.size();
    }
    std::fclose(file);
    if (!ok && error) *error = "Cannot read " + path_utf8(path) + ".";
    return ok;
}

fs::path moved_aside_path(const fs::path &exe) {
    fs::path name = exe.stem();
    name += ".previous";
    name += exe.extension();
    return exe.parent_path() / name;
}

fs::path restore_moved_aside(const fs::path &self) {
    const fs::path name = self.stem();
    if (name.extension() != ".previous") return self;
    fs::path original = name.stem();
    original += self.extension();
    original = self.parent_path() / original;
    std::error_code ec;
    if (fs::exists(original, ec) || ec) return self;
    fs::rename(self, original, ec);
    return ec ? self : original;
}

std::vector<fs::path> find_leftovers(const fs::path &exe) {
    const std::string prefix = leftover_prefix(exe);
    std::vector<fs::path> paths;  // newest first
    std::vector<fs::file_time_type> times;
    std::error_code ec;
    for (fs::directory_iterator it(exe.parent_path(), ec), end; !ec && it != end; it.increment(ec)) {
        const std::string name = path_utf8(it->path().filename());
        // Exactly the names NotePass makes, so that a user's own file is never taken.
        const auto hex = [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); };
        bool ours = name.size() == prefix.size() + 2 * kLeftoverRandom + 4 && name.compare(0, prefix.size(), prefix) == 0 &&
                    std::all_of(name.end() - 4 - 2 * kLeftoverRandom, name.end() - 4, hex) &&
                    (name.compare(name.size() - 4, 4, ".tmp") == 0 || name.compare(name.size() - 4, 4, ".old") == 0);
#if defined(_WIN32)
        // Only a hidden one: a visible file of that name may be the user's own.
        if (it->path() == moved_aside_path(exe)) {
            const DWORD attributes = GetFileAttributesW(it->path().c_str());
            ours = attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_HIDDEN);
        }
#endif
        if (!ours) continue;
        std::error_code ignored;
        const auto time = fs::last_write_time(it->path(), ignored);
        std::size_t at = 0;
        while (at < times.size() && times[at] >= time) ++at;
        times.insert(times.begin() + static_cast<std::ptrdiff_t>(at), time);
        paths.insert(paths.begin() + static_cast<std::ptrdiff_t>(at), it->path());
    }
    return paths;
}

void remove_leftovers(const fs::path &exe) {
    for (const auto &path : find_leftovers(exe)) {
        std::error_code ignored;
        fs::remove(path, ignored);  // fails harmlessly if still in use
    }
}

bool has_complete_payload(const fs::path &exe) {
    std::vector<std::uint8_t> file, stub, payload;
    return read_whole_file(exe, file, nullptr) && split_image(file, stub, payload) == SplitResult::Ok &&
           parse_seal_header(payload, nullptr).has_value();
}

namespace {

bool rename_file(const char *step, const fs::path &from, const fs::path &to, std::string &error) {
    if (fault(step)) {
        error = "simulated failure";
        return false;
    }
#if defined(_WIN32)
    // A virus scanner or the search index can hold a new file for a moment.
    for (int attempt = 0;; ++attempt) {
        if (MoveFileExW(from.c_str(), to.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
            return true;
        error = last_error();
        if (attempt == 20) return false;
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
#else
    if (::rename(from.c_str(), to.c_str()) == 0) return true;
    error = last_error();
    return false;
#endif
}

void discard(const fs::path &tmp) {
    std::error_code ignored;
    fs::remove(tmp, ignored);
}

}  // namespace

ReplaceOutcome swap_with_aside(const fs::path &tmp, const fs::path &target, const fs::path &aside) {
    ReplaceOutcome result;
    std::string error;
    if (!rename_file("aside", target, aside, error)) {
        result.error = "Cannot replace " + path_utf8(target) + ": " + error;
        discard(tmp);
        return result;
    }
    if (rename_file("place", tmp, target, error)) {
        result.moved_aside = aside;
        result.ok = true;
        return result;
    }
    result.error = "Cannot replace " + path_utf8(target) + ": " + error;
    if (rename_file("undo", aside, target, error)) {
        discard(tmp);
        return result;
    }
    // Neither file could be put in place: keep both.
    result.moved_aside = aside;
    result.error += ". The previous file could not be moved back either. Keep NotePass open and save "
                    "again. Nothing was deleted: the last saved note is in " +
                    path_utf8(aside.filename()) + ", and the new one is in " +
                    path_utf8(tmp.filename()) + ".";
    return result;
}

ReplaceOutcome replace_file_atomically(const fs::path &target, const std::vector<std::uint8_t> &bytes,
                                       const std::function<void(const fs::path &)> &before_swap) {
    ReplaceOutcome result;
    const fs::path dir = target.parent_path();
    const fs::path tmp = dir / utf8_path(leftover_prefix(target) + random_hex(kLeftoverRandom) + ".tmp");
    std::string error;

#if defined(_WIN32)
    const bool written = write_new_file(tmp, bytes, error);
#else
    mode_t mode = 0755;
    struct stat st{};
    if (::stat(target.c_str(), &st) == 0) mode = st.st_mode & 07777;
    const bool written = write_new_file(tmp, bytes, mode, error);
#endif
    if (!written) {
        result.error = "Cannot write in " + path_utf8(dir) + ": " + error;
        discard(tmp);
        return result;
    }

    // Read the new file back and compare before it replaces anything.
    std::vector<std::uint8_t> check;
    if (fault("verify") || !read_whole_file(tmp, check, nullptr) || check != bytes) {
        result.error = "The new file could not be verified after writing. The disk may be full or failing.";
        discard(tmp);
        return result;
    }
    check.clear();
    check.shrink_to_fit();
    if (before_swap) before_swap(tmp);

#if defined(_WIN32)
    fault("swap");
    if (MoveFileExW(tmp.c_str(), target.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        result.ok = true;
        return result;
    }
    // The running program cannot be overwritten or deleted, but it can be
    // renamed. Move it aside, then put the new file in its place.
    fs::path aside = moved_aside_path(target);
    // Never overwrite an earlier one: it may hold the only good copy of a note.
    if (GetFileAttributesW(aside.c_str()) != INVALID_FILE_ATTRIBUTES)
        aside = dir / utf8_path(leftover_prefix(target) + random_hex(kLeftoverRandom) + ".old");
    result = swap_with_aside(tmp, target, aside);
    if (result.ok) SetFileAttributesW(aside.c_str(), FILE_ATTRIBUTE_HIDDEN);
    return result;
#else
    // On Linux and macOS a running program can be replaced by rename: the old inode
    // stays alive until the process exits and is then freed.
    if (!rename_file("swap", tmp, target, error)) {
        result.error = "Cannot replace " + path_utf8(target) + ": " + error;
        discard(tmp);
        return result;
    }
    sync_directory(dir);
    result.ok = true;
    return result;
#endif
}

}  // namespace np
