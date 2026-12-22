// Cryptographic primitives used by NotePass.
//
//   Key derivation : Argon2id (memory-hard), parameters stored with the data
//   Encryption     : XChaCha20-Poly1305 (authenticated, 192-bit random nonce)
//   Randomness     : the operating system CSPRNG
//
// Everything is backed by Monocypher (audited, single C file, vendored).
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace np {

// A byte buffer that is wiped when it is destroyed or reassigned.
class SecretBytes {
public:
    SecretBytes() = default;
    explicit SecretBytes(std::size_t n) : data_(n) {}
    SecretBytes(const SecretBytes &) = delete;
    SecretBytes &operator=(const SecretBytes &) = delete;
    SecretBytes(SecretBytes &&other) noexcept : data_(std::move(other.data_)) {}
    SecretBytes &operator=(SecretBytes &&other) noexcept;
    ~SecretBytes() { wipe(); }

    void wipe();
    void resize(std::size_t n);  // wipes the old contents first
    std::uint8_t *data() { return data_.data(); }
    const std::uint8_t *data() const { return data_.data(); }
    std::size_t size() const { return data_.size(); }
    bool empty() const { return data_.empty(); }

private:
    std::vector<std::uint8_t> data_;
};

// Overwrite memory so the compiler cannot optimise it away.
void secure_wipe(void *p, std::size_t n);
void secure_wipe(std::string &s);

// Fill with bytes from the OS CSPRNG. Throws std::runtime_error on failure.
void random_bytes(std::uint8_t *out, std::size_t n);

// Lower-case hex text of the bytes, two digits each.
std::string to_hex(const std::uint8_t *p, std::size_t n);

struct KdfParams {
    std::uint32_t memory_kib = 0;  // Argon2 memory cost in KiB
    std::uint32_t passes = 0;      // Argon2 time cost
    std::uint32_t lanes = 0;       // Argon2 parallelism (computed sequentially)
};

// Defaults for new data: 256 MiB, 3 passes. Takes roughly 0.5–1.5 s on a
// typical desktop, which makes each password guess expensive.
KdfParams default_kdf_params();
// Sanity limits used when reading parameters from disk.
bool kdf_params_acceptable(const KdfParams &p);

constexpr std::size_t kKeySize = 32;
constexpr std::size_t kSaltSize = 32;
constexpr std::size_t kNonceSize = 24;
constexpr std::size_t kMacSize = 16;

// Derive a 32-byte key with Argon2id. Throws std::bad_alloc if the work area
// cannot be allocated, std::runtime_error on invalid parameters.
SecretBytes derive_key(const std::string &password, const std::uint8_t *salt,
                       std::size_t salt_size, const KdfParams &params);

// Constant-time comparison of two 32-byte keys.
bool keys_equal(const SecretBytes &a, const SecretBytes &b);

// XChaCha20-Poly1305. `out` receives ciphertext (same size as plaintext).
void aead_encrypt(std::uint8_t *out, std::uint8_t mac[kMacSize], const SecretBytes &key,
                  const std::uint8_t nonce[kNonceSize], const std::uint8_t *ad, std::size_t ad_size,
                  const std::uint8_t *plain, std::size_t plain_size);

// Returns false if authentication fails (wrong key or tampered data); `out`
// is then wiped.
bool aead_decrypt(std::uint8_t *out, const std::uint8_t mac[kMacSize], const SecretBytes &key,
                  const std::uint8_t nonce[kNonceSize], const std::uint8_t *ad, std::size_t ad_size,
                  const std::uint8_t *cipher, std::size_t cipher_size);

}  // namespace np
