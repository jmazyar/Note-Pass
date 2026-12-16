// Where a program file ends according to its own headers (PE, ELF, Mach-O).
// Anything after that point was appended later: the stored note.
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

namespace np {

// Returns nothing for other files, and 0 if the program is itself cut off.
std::optional<std::size_t> program_size(const std::vector<std::uint8_t> &file);

}  // namespace np
