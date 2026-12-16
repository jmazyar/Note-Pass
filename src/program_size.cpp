#include "program_size.h"

#include <algorithm>
#include <cstring>

namespace np {
namespace {

// Bounds-checked reads; any read outside the file marks the result invalid.
struct Reader {
    const std::vector<std::uint8_t> &file;
    bool ok = true;
    std::uint64_t end = 0;

    std::uint64_t le(std::uint64_t pos, int bytes) { return get(pos, bytes, false); }
    std::uint64_t be(std::uint64_t pos, int bytes) { return get(pos, bytes, true); }

    std::uint64_t get(std::uint64_t pos, int bytes, bool big) {
        if (pos > file.size() || file.size() - pos < static_cast<std::uint64_t>(bytes)) {
            ok = false;
            return 0;
        }
        std::uint64_t v = 0;
        for (int i = 0; i < bytes; ++i)
            v = (v << 8) | file[static_cast<std::size_t>(pos) + static_cast<std::size_t>(big ? i : bytes - 1 - i)];
        return v;
    }

    // The program contains the bytes [offset, offset + size).
    void part(std::uint64_t offset, std::uint64_t size) {
        if (size == 0) return;
        if (offset > file.size() || size > file.size() - offset) {
            ok = false;
            return;
        }
        end = std::max(end, offset + size);
    }
};

void read_pe(Reader &r) {
    const std::uint64_t pe = r.le(0x3c, 4);
    if (r.le(pe, 4) != 0x4550) {
        r.ok = false;
        return;
    }
    const std::uint64_t sections = r.le(pe + 6, 2);
    const std::uint64_t symbols = r.le(pe + 12, 4);
    const std::uint64_t symbol_count = r.le(pe + 16, 4);
    const std::uint64_t optional_size = r.le(pe + 20, 2);
    const std::uint64_t optional = pe + 24;
    const std::uint64_t table = optional + optional_size;
    r.part(0, table + sections * 40);
    for (std::uint64_t i = 0; i < sections && r.ok; ++i) {
        const std::uint64_t s = table + i * 40;
        r.part(r.le(s + 20, 4), r.le(s + 16, 4));
    }
    if (symbols != 0) {  // symbol table and string table (MinGW debug builds)
        const std::uint64_t strings = symbols + symbol_count * 18;
        r.part(symbols, symbol_count * 18);
        r.part(strings, r.le(strings, 4));
    }
    // Authenticode signature, if the program is ever signed.
    const std::uint64_t directories = optional + (r.le(optional, 2) == 0x20b ? 112 : 96);
    if (directories + 40 <= table && r.le(directories - 4, 4) > 4)
        r.part(r.le(directories + 32, 4), r.le(directories + 36, 4));
}

void read_elf(Reader &r) {
    const bool wide = r.le(4, 1) == 2;
    if (r.le(5, 1) != 1) {  // little-endian only
        r.ok = false;
        return;
    }
    const int word = wide ? 8 : 4;
    const std::uint64_t phoff = r.le(wide ? 32 : 28, word), shoff = r.le(wide ? 40 : 32, word);
    const std::uint64_t counts = wide ? 54 : 42;
    const std::uint64_t phentsize = r.le(counts, 2), phnum = r.le(counts + 2, 2);
    const std::uint64_t shentsize = r.le(counts + 4, 2), shnum = r.le(counts + 6, 2);
    r.part(phoff, phentsize * phnum);
    r.part(shoff, shentsize * shnum);
    for (std::uint64_t i = 0; i < phnum && r.ok; ++i) {
        const std::uint64_t p = phoff + i * phentsize;
        r.part(r.le(p + (wide ? 8 : 4), word), r.le(p + (wide ? 32 : 16), word));
    }
    for (std::uint64_t i = 0; i < shnum && r.ok; ++i) {
        const std::uint64_t s = shoff + i * shentsize;
        if (r.le(s + 4, 4) == 8) continue;  // SHT_NOBITS occupies no file space
        r.part(r.le(s + (wide ? 24 : 16), word), r.le(s + (wide ? 32 : 20), word));
    }
}

void read_macho(Reader &r) {
    const std::uint64_t commands = r.le(16, 4);
    std::uint64_t pos = 32;
    for (std::uint64_t i = 0; i < commands && r.ok; ++i) {
        const std::uint64_t size = r.le(pos + 4, 4);
        if (size < 8) {
            r.ok = false;
            return;
        }
        if (r.le(pos, 4) == 0x19) r.part(r.le(pos + 40, 8), r.le(pos + 48, 8));  // LC_SEGMENT_64
        pos += size;
    }
}

void read_macho_universal(Reader &r) {
    const std::uint64_t count = r.be(4, 4);
    for (std::uint64_t i = 0; i < count && r.ok; ++i)
        r.part(r.be(8 + i * 20 + 8, 4), r.be(8 + i * 20 + 12, 4));
}

}  // namespace

std::optional<std::size_t> program_size(const std::vector<std::uint8_t> &file) {
    if (file.size() < 64) return std::nullopt;
    Reader r{file};
    if (file[0] == 'M' && file[1] == 'Z') read_pe(r);
    else if (std::memcmp(file.data(), "\x7f" "ELF", 4) == 0) read_elf(r);
    else if (r.le(0, 4) == 0xFEEDFACF) read_macho(r);
    else if (r.be(0, 4) == 0xCAFEBABE) read_macho_universal(r);
    else return std::nullopt;
    return r.ok ? static_cast<std::size_t>(r.end) : 0;
}

}  // namespace np
