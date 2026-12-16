// UTF-8 <-> std::filesystem::path helpers (C++20 made u8string() return
// std::u8string, which does not mix with std::string).
#pragma once

#include <filesystem>
#include <string>

namespace np {

inline std::string path_utf8(const std::filesystem::path &p) {
    const std::u8string s = p.u8string();
    return std::string(s.begin(), s.end());
}

inline std::filesystem::path utf8_path(const std::string &s) {
    return std::filesystem::path(std::u8string(s.begin(), s.end()));
}

// Number of characters (code points) in a UTF-8 string.
inline std::size_t utf8_length(const std::string &s) {
    std::size_t n = 0;
    for (unsigned char c : s) n += (c & 0xC0) != 0x80;
    return n;
}

}  // namespace np
