// Storing the encrypted payload inside the NotePass executable itself.
//
// The payload is appended to the end of the program file, followed by a
// fixed 24-byte trailer:
//
//   [ program (stub) ][ payload ][ u64 payload length ][ "NotePass~Data~v1" ]
//
// Windows (PE) and Linux (ELF) loaders ignore bytes after the last section,
// so the program runs unchanged. Saving writes a complete new copy next to
// the program and swaps it into place with an atomic rename, so a crash or
// power loss leaves either the old or the new file, never a mix.
#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

namespace np {

constexpr std::size_t kTrailerSize = 24;

enum class SplitResult { NoPayload, Ok, Damaged };

// Splits an executable file into program bytes and stored payload.
//
// NoPayload means there is nothing after the end of the program. If there is
// something but the trailer is missing or wrong, the payload is located by its
// own header and returned (Ok) when it is complete; otherwise the result is
// Damaged, never NoPayload.
SplitResult split_image(const std::vector<std::uint8_t> &file, std::vector<std::uint8_t> &stub,
                        std::vector<std::uint8_t> &payload);

// Builds the file contents: stub + payload + trailer. An empty payload
// produces the plain stub.
std::vector<std::uint8_t> join_image(const std::vector<std::uint8_t> &stub,
                                     const std::vector<std::uint8_t> &payload);

struct ReplaceOutcome {
    bool ok = false;
    std::string error;
    // Windows only: the running program was moved aside to this path and must
    // be deleted once this process has exited. Also set if `ok` is false and
    // the previous file could not be moved back.
    std::filesystem::path moved_aside;
};

// Writes `bytes` to `target` atomically. A temporary file is created in the
// same folder, flushed to disk, verified by reading it back and then renamed
// over `target`. `before_swap` is called with the finished temporary file.
ReplaceOutcome replace_file_atomically(
    const std::filesystem::path &target, const std::vector<std::uint8_t> &bytes,
    const std::function<void(const std::filesystem::path &)> &before_swap = {});

// The replacement used when `target` is a running program on Windows: rename
// target -> aside, then tmp -> target. If the second step fails, the first is
// undone. If that fails too, both files are kept and named in the error.
ReplaceOutcome swap_with_aside(const std::filesystem::path &tmp, const std::filesystem::path &target,
                               const std::filesystem::path &aside);

// Where the running program is moved on Windows: "NotePass.previous.exe". The
// name is a runnable one so that starting it can bring NotePass.exe back.
std::filesystem::path moved_aside_path(const std::filesystem::path &exe);

// If `self` is a moved-aside program and the original file is missing (power
// loss in the middle of a swap), renames it back. Returns the path to use.
std::filesystem::path restore_moved_aside(const std::filesystem::path &self);

// Files from an interrupted save or update, newest first.
std::vector<std::filesystem::path> find_leftovers(const std::filesystem::path &exe);

// Deletes them. Call only when the note in `exe` is known to be readable.
void remove_leftovers(const std::filesystem::path &exe);

// True if `exe` contains a complete payload (not decrypted, so not proof that
// it is authentic).
bool has_complete_payload(const std::filesystem::path &exe);

// Tests set this to make a step fail (return true) or to end the process
// there. Steps: write, sync, verify, swap, aside, place, undo.
extern bool (*test_fault)(const char *step);

bool read_whole_file(const std::filesystem::path &path, std::vector<std::uint8_t> &out,
                     std::string *error);

}  // namespace np
