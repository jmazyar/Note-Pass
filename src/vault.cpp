#include "vault.h"

#include <algorithm>
#include <charconv>
#include <cstring>
#include <stdexcept>

namespace np {
namespace {

constexpr char kMagic[8] = {'N', 'o', 't', 'e', 'P', 'a', 's', 's'};
constexpr std::uint16_t kFormatVersion = 1;
constexpr std::uint8_t kKdfArgon2id = 1;
constexpr std::uint8_t kAeadXChaCha20Poly1305 = 1;
constexpr std::size_t kPadBlock = 4096;
// Hard upper bound for a note (plaintext), to reject damaged length fields.
constexpr std::uint64_t kMaxPlaintext = 1ull << 31;

void put_u16(std::uint8_t *p, std::uint16_t v) {
    p[0] = static_cast<std::uint8_t>(v);
    p[1] = static_cast<std::uint8_t>(v >> 8);
}
void put_u32(std::uint8_t *p, std::uint32_t v) {
    for (int i = 0; i < 4; ++i) p[i] = static_cast<std::uint8_t>(v >> (8 * i));
}
void put_u64(std::uint8_t *p, std::uint64_t v) {
    for (int i = 0; i < 8; ++i) p[i] = static_cast<std::uint8_t>(v >> (8 * i));
}
std::uint16_t get_u16(const std::uint8_t *p) {
    return static_cast<std::uint16_t>(p[0] | (p[1] << 8));
}
std::uint32_t get_u32(const std::uint8_t *p) {
    std::uint32_t v = 0;
    for (int i = 3; i >= 0; --i) v = (v << 8) | p[i];
    return v;
}
std::uint64_t get_u64(const std::uint8_t *p) {
    std::uint64_t v = 0;
    for (int i = 7; i >= 0; --i) v = (v << 8) | p[i];
    return v;
}

// Key/value entries of a document.
constexpr const char *kKeyText = "text";
constexpr const char *kKeyWidth = "window.width";
constexpr const char *kKeyHeight = "window.height";
constexpr const char *kKeyFontSize = "font.size";
constexpr const char *kKeyFont = "font.face";
constexpr const char *kKeyWrap = "editor.wrap";
constexpr const char *kKeyTheme = "theme";
constexpr const char *kKeyColor = "color";
constexpr const char *kKeyOnTop = "window.top";
constexpr const char *kKeyUpdates = "updates.check";  // used up to 2026-12; dropped

std::optional<int> parse_int(const std::string &s) {
    int v = 0;
    auto [ptr, ec] = std::from_chars(s.data(), s.data() + s.size(), v);
    if (ec != std::errc() || ptr != s.data() + s.size()) return std::nullopt;
    return v;
}

}  // namespace

SecretBytes encode_document(const Document &doc) {
    std::vector<std::pair<std::string, const std::string *>> entries;
    std::string width = std::to_string(doc.settings.window_width);
    std::string height = std::to_string(doc.settings.window_height);
    std::string font = std::to_string(doc.settings.font_size);
    std::string face = std::to_string(doc.settings.font);
    std::string wrap = doc.settings.word_wrap ? "1" : "0";
    std::string theme = std::to_string(doc.settings.theme);
    std::string color = std::to_string(doc.settings.color);
    std::string on_top = doc.settings.on_top ? "1" : "0";
    entries.emplace_back(kKeyWidth, &width);
    entries.emplace_back(kKeyHeight, &height);
    entries.emplace_back(kKeyFontSize, &font);
    entries.emplace_back(kKeyFont, &face);
    entries.emplace_back(kKeyWrap, &wrap);
    entries.emplace_back(kKeyTheme, &theme);
    entries.emplace_back(kKeyColor, &color);
    entries.emplace_back(kKeyOnTop, &on_top);
    for (const auto &[k, v] : doc.unknown) entries.emplace_back(k, &v);
    entries.emplace_back(kKeyText, &doc.text);

    std::size_t content = 0;
    for (const auto &[k, v] : entries) {
        if (k.size() > 0xFFFF || v->size() > 0xFFFFFFFFu)
            throw std::runtime_error("The note is too large.");
        content += 2 + k.size() + 4 + v->size();
    }
    if (content + 4 > kMaxPlaintext) throw std::runtime_error("The note is too large.");

    std::size_t total = 4 + content;
    total = (total + kPadBlock - 1) / kPadBlock * kPadBlock;

    SecretBytes out(total);  // zero-filled, so padding is zeros
    std::uint8_t *p = out.data();
    put_u32(p, static_cast<std::uint32_t>(content));
    p += 4;
    for (const auto &[k, v] : entries) {
        put_u16(p, static_cast<std::uint16_t>(k.size()));
        p += 2;
        std::memcpy(p, k.data(), k.size());
        p += k.size();
        put_u32(p, static_cast<std::uint32_t>(v->size()));
        p += 4;
        if (!v->empty()) std::memcpy(p, v->data(), v->size());
        p += v->size();
    }
    return out;
}

bool decode_document(const std::uint8_t *data, std::size_t size, Document &out) {
    if (size < 4) return false;
    const std::size_t content = get_u32(data);
    if (content > size - 4) return false;
    const std::uint8_t *p = data + 4;
    const std::uint8_t *end = p + content;

    Document doc;
    bool have_text = false;
    while (p < end) {
        if (end - p < 2) return false;
        std::size_t klen = get_u16(p);
        p += 2;
        if (static_cast<std::size_t>(end - p) < klen + 4) return false;
        std::string key(reinterpret_cast<const char *>(p), klen);
        p += klen;
        std::size_t vlen = get_u32(p);
        p += 4;
        if (static_cast<std::size_t>(end - p) < vlen) return false;
        std::string value(reinterpret_cast<const char *>(p), vlen);
        p += vlen;

        auto set_int = [&](int &field, int lo, int hi) {
            if (auto v = parse_int(value)) field = std::clamp(*v, lo, hi);
        };
        if (key == kKeyText) {
            doc.text = std::move(value);
            have_text = true;
        } else if (key == kKeyWidth) {
            set_int(doc.settings.window_width, 320, 10000);
        } else if (key == kKeyHeight) {
            set_int(doc.settings.window_height, 240, 10000);
        } else if (key == kKeyFontSize) {
            set_int(doc.settings.font_size, 8, 48);
        } else if (key == kKeyFont) {
            set_int(doc.settings.font, 0, 15);
        } else if (key == kKeyWrap) {
            doc.settings.word_wrap = value != "0";
        } else if (key == kKeyTheme) {
            set_int(doc.settings.theme, 0, 2);
        } else if (key == kKeyColor) {
            set_int(doc.settings.color, 0, 6);
        } else if (key == kKeyOnTop) {
            doc.settings.on_top = value != "0";
        } else if (key == kKeyUpdates) {
            // ignored
        } else {
            doc.unknown[key] = std::move(value);
        }
        secure_wipe(value);
    }
    if (!have_text) return false;
    secure_wipe(out.text);
    out.text = std::move(doc.text);
    out.settings = doc.settings;
    out.unknown = std::move(doc.unknown);
    return true;
}

SealHeader new_seal_header() {
    SealHeader h;
    h.kdf = default_kdf_params();
    random_bytes(h.salt.data(), h.salt.size());
    return h;
}

std::optional<SealHeader> parse_seal_header(const std::vector<std::uint8_t> &payload,
                                            std::string *error) {
    auto fail = [&](const char *msg) -> std::optional<SealHeader> {
        if (error) *error = msg;
        return std::nullopt;
    };
    if (payload.size() < kPayloadHeaderSize + kMacSize) return fail("The stored data is truncated.");
    if (std::memcmp(payload.data(), kMagic, sizeof kMagic) != 0)
        return fail("The stored data is not NotePass data.");
    const std::uint8_t *p = payload.data();
    if (get_u16(p + 8) != kFormatVersion)
        return fail("The note was saved by a newer version of NotePass. Please update.");
    if (p[10] != kKdfArgon2id || p[11] != kAeadXChaCha20Poly1305)
        return fail("The note uses an unsupported encryption method.");

    SealHeader h;
    h.kdf.memory_kib = get_u32(p + 12);
    h.kdf.passes = get_u32(p + 16);
    h.kdf.lanes = get_u32(p + 20);
    if (!kdf_params_acceptable(h.kdf)) return fail("The stored data is damaged (bad parameters).");
    std::memcpy(h.salt.data(), p + 24, kSaltSize);

    const std::uint64_t n = get_u64(p + 80);
    if (n > kMaxPlaintext || payload.size() != kPayloadHeaderSize + n + kMacSize)
        return fail("The stored data is damaged (bad length).");
    return h;
}

std::uint64_t sealed_size_at(const std::uint8_t *p, std::size_t available) {
    if (available < kPayloadHeaderSize || std::memcmp(p, kMagic, sizeof kMagic) != 0) return 0;
    if (get_u16(p + 8) != kFormatVersion || p[10] != kKdfArgon2id || p[11] != kAeadXChaCha20Poly1305)
        return 0;
    const KdfParams kdf{get_u32(p + 12), get_u32(p + 16), get_u32(p + 20)};
    const std::uint64_t n = get_u64(p + 80);
    if (!kdf_params_acceptable(kdf) || n == 0 || n > kMaxPlaintext) return 0;
    return kPayloadHeaderSize + n + kMacSize;
}

std::vector<std::uint8_t> seal(const Document &doc, const SecretBytes &key,
                               const SealHeader &header) {
    SecretBytes plain = encode_document(doc);
    std::vector<std::uint8_t> out(kPayloadHeaderSize + plain.size() + kMacSize);
    std::uint8_t *p = out.data();
    std::memcpy(p, kMagic, sizeof kMagic);
    put_u16(p + 8, kFormatVersion);
    p[10] = kKdfArgon2id;
    p[11] = kAeadXChaCha20Poly1305;
    put_u32(p + 12, header.kdf.memory_kib);
    put_u32(p + 16, header.kdf.passes);
    put_u32(p + 20, header.kdf.lanes);
    std::memcpy(p + 24, header.salt.data(), kSaltSize);
    random_bytes(p + 56, kNonceSize);
    put_u64(p + 80, plain.size());

    aead_encrypt(p + kPayloadHeaderSize, p + kPayloadHeaderSize + plain.size(), key, p + 56, p,
                 kPayloadHeaderSize, plain.data(), plain.size());
    return out;
}

OpenResult open_sealed(const std::vector<std::uint8_t> &payload, const SecretBytes &key,
                       Document &out) {
    if (!parse_seal_header(payload, nullptr)) return OpenResult::Damaged;
    const std::uint8_t *p = payload.data();
    const std::size_t n = static_cast<std::size_t>(get_u64(p + 80));
    SecretBytes plain(n);
    if (!aead_decrypt(plain.data(), p + kPayloadHeaderSize + n, key, p + 56, p, kPayloadHeaderSize,
                      p + kPayloadHeaderSize, n))
        return OpenResult::WrongPassword;
    // Authentic data that does not decode means a bug, not a wrong password.
    if (!decode_document(plain.data(), plain.size(), out)) return OpenResult::Damaged;
    return OpenResult::Ok;
}

}  // namespace np
