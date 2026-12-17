// Test helper for interface-check.sh, built from the NotePass sources.
//   notefile make <program> <out> <theme> <color> <width> <height>
//       copies <program> to <out> with a sample note, password "longpassword"
//   notefile read <file> <password>
//       prints "[note] theme=<n> font=<n>", or why it cannot
#include "crypto.h"
#include "image.h"
#include "vault.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>

using namespace np;

static int make(char **a) {
    std::vector<std::uint8_t> program;
    if (!read_whole_file(a[0], program, nullptr)) return 1;
    SealHeader header = new_seal_header();
    header.kdf = {1024, 1, 1};  // fast; the program accepts any stored settings
    const auto key = derive_key("longpassword", header.salt.data(), header.salt.size(), header.kdf);
    Document doc;
    doc.settings.theme = std::atoi(a[2]);
    doc.settings.color = std::atoi(a[3]);
    doc.settings.window_width = std::atoi(a[4]);
    doc.settings.window_height = std::atoi(a[5]);
    doc.text = "Weekend trip\n\n- Book the train before Thursday\n- Ask Anna about the cabin key\n"
               "- Pack: rain jacket, charger, maps\n\nWi-Fi at the cabin: see the note on the fridge\n\n"
               "Ideas for the garden\n\nTomatoes along the south wall, herbs near the kitchen door.\n"
               "The old apple tree needs pruning in February.\n";
    return replace_file_atomically(a[1], join_image(program, seal(doc, key, header))).ok ? 0 : 1;
}

static int read(char **a) {
    std::vector<std::uint8_t> file, stub, payload;
    if (!read_whole_file(a[0], file, nullptr) || split_image(file, stub, payload) != SplitResult::Ok)
        return std::puts("NO NOTE"), 1;
    const auto header = parse_seal_header(payload, nullptr);
    if (!header) return std::puts("BAD HEADER"), 1;
    const auto key = derive_key(a[1], header->salt.data(), header->salt.size(), header->kdf);
    Document doc;
    if (open_sealed(payload, key, doc) != OpenResult::Ok) return std::puts("WRONG PASSWORD"), 1;
    std::printf("[%s] theme=%d font=%d\n", doc.text.c_str(), doc.settings.theme, doc.settings.font_size);
    return 0;
}

int main(int argc, char **argv) {
    if (argc == 8 && std::strcmp(argv[1], "make") == 0) return make(argv + 2);
    if (argc == 4 && std::strcmp(argv[1], "read") == 0) return read(argv + 2);
    std::fputs("usage: notefile make <program> <out> <theme> <color> <width> <height>\n"
               "       notefile read <file> <password>\n", stderr);
    return 2;
}
