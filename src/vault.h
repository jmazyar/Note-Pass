// The encrypted payload: note text and settings, sealed with a password.
//
// Payload layout (all integers little-endian):
//
//   off  size  field
//   0    8     magic "NotePass"
//   8    2     format version (1)
//   10   1     KDF id   (1 = Argon2id)
//   11   1     AEAD id  (1 = XChaCha20-Poly1305)
//   12   4     Argon2 memory (KiB)
//   16   4     Argon2 passes
//   20   4     Argon2 lanes
//   24   32    salt
//   56   24    nonce (fresh random value on every save)
//   80   8     ciphertext length N
//   88   N     ciphertext
//   88+N 16    Poly1305 tag
//
// Bytes 0..87 are authenticated as associated data, so no header field can be
// changed without detection. The plaintext is padded to a multiple of 4 KiB so
// that the size of the file reveals little about the size of the note.
#pragma once

#include "crypto.h"

#include <array>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace np {

struct Settings {
    int window_width = 900;
    int window_height = 640;
    int font_size = 14;
    int font = 0;  // index into the fonts of this system; see kFonts in ui.cpp
    bool word_wrap = true;
    int theme = 0;  // 0 = follow system, 1 = light, 2 = dark
    int color = 0;  // colour style; see kStyles in ui.cpp
    bool on_top = false;  // keep the window above all others

    bool operator==(const Settings &) const = default;
};

struct Document {
    std::string text;
    Settings settings;
    // Entries written by a newer version that this one does not understand;
    // kept so that saving does not lose them.
    std::map<std::string, std::string> unknown;

    Document() = default;
    Document(const Document &) = delete;
    Document &operator=(const Document &) = delete;
    Document(Document &&) = default;
    Document &operator=(Document &&) = default;
    ~Document() { secure_wipe(text); }
};

struct SealHeader {
    KdfParams kdf;
    std::array<std::uint8_t, kSaltSize> salt{};
};

constexpr std::size_t kPayloadHeaderSize = 88;

enum class OpenResult { Ok, WrongPassword, Damaged };

// Reads the header of a stored payload. Returns nullopt if it is not a
// payload this version can read.
std::optional<SealHeader> parse_seal_header(const std::vector<std::uint8_t> &payload,
                                            std::string *error);

// If a payload header starts at `data`, returns the size of the whole payload
// (which may be more than `available` if the file was cut off), otherwise 0.
std::uint64_t sealed_size_at(const std::uint8_t *data, std::size_t available);

// Fresh header with a new random salt and the default KDF parameters.
SealHeader new_seal_header();

// Encrypt `doc` with `key` under `header` (a new random nonce is used).
std::vector<std::uint8_t> seal(const Document &doc, const SecretBytes &key,
                               const SealHeader &header);

// Decrypt a payload with an already derived key.
OpenResult open_sealed(const std::vector<std::uint8_t> &payload, const SecretBytes &key,
                       Document &out);

// Plaintext encoding, exposed for tests.
SecretBytes encode_document(const Document &doc);
bool decode_document(const std::uint8_t *data, std::size_t size, Document &out);

}  // namespace np
