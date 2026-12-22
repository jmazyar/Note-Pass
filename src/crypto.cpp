#include "crypto.h"

#include <monocypher.h>

#include <memory>
#include <new>
#include <stdexcept>

#if defined(_WIN32)
#  include <windows.h>
#  include <bcrypt.h>
#elif defined(__APPLE__)
#  include <cstdlib>  // arc4random_buf: kernel CSPRNG, cannot fail
#else
#  include <cerrno>
#  include <sys/random.h>
#endif

namespace np {

SecretBytes &SecretBytes::operator=(SecretBytes &&other) noexcept {
    if (this != &other) {
        wipe();
        data_ = std::move(other.data_);
    }
    return *this;
}

void SecretBytes::wipe() {
    if (!data_.empty()) secure_wipe(data_.data(), data_.size());
    data_.clear();
}

void SecretBytes::resize(std::size_t n) {
    wipe();
    data_.assign(n, 0);
}

void secure_wipe(void *p, std::size_t n) {
    if (p && n) crypto_wipe(p, n);
}

void secure_wipe(std::string &s) {
    if (!s.empty()) crypto_wipe(s.data(), s.size());
    s.clear();
}

void random_bytes(std::uint8_t *out, std::size_t n) {
#if defined(_WIN32)
    while (n > 0) {
        ULONG chunk = n > 0x10000000 ? 0x10000000 : static_cast<ULONG>(n);
        if (BCryptGenRandom(nullptr, out, chunk, BCRYPT_USE_SYSTEM_PREFERRED_RNG) != 0)
            throw std::runtime_error("The system random number generator failed.");
        out += chunk;
        n -= chunk;
    }
#elif defined(__APPLE__)
    arc4random_buf(out, n);
#else
    while (n > 0) {
        ssize_t r = getrandom(out, n, 0);
        if (r < 0) {
            if (errno == EINTR) continue;
            throw std::runtime_error("The system random number generator failed.");
        }
        out += r;
        n -= static_cast<std::size_t>(r);
    }
#endif
}

std::string to_hex(const std::uint8_t *p, std::size_t n) {
    std::string s(2 * n, '0');
    for (std::size_t i = 0; i < n; ++i) {
        s[2 * i] = "0123456789abcdef"[p[i] >> 4];
        s[2 * i + 1] = "0123456789abcdef"[p[i] & 15];
    }
    return s;
}

KdfParams default_kdf_params() {
    KdfParams p;
    p.memory_kib = 256 * 1024;
    p.passes = 3;
    p.lanes = 1;
    return p;
}

bool kdf_params_acceptable(const KdfParams &p) {
    // Accept anything sane that a future version might have chosen, but refuse
    // absurd values that would hang or exhaust memory (e.g. damaged data).
    return p.lanes >= 1 && p.lanes <= 16 && p.passes >= 1 && p.passes <= 64 &&
           p.memory_kib >= 8 * p.lanes && p.memory_kib <= 4u * 1024 * 1024;
}

namespace {
struct FreeDeleter {
    std::size_t size;
    void operator()(void *p) const {
        if (p) {
            crypto_wipe(p, size);
            ::operator delete(p);
        }
    }
};
}  // namespace

SecretBytes derive_key(const std::string &password, const std::uint8_t *salt,
                       std::size_t salt_size, const KdfParams &params) {
    if (!kdf_params_acceptable(params) || salt_size < 8)
        throw std::runtime_error("Invalid key derivation parameters.");

    const std::size_t work_size = static_cast<std::size_t>(params.memory_kib) * 1024;
    std::unique_ptr<void, FreeDeleter> work(::operator new(work_size), FreeDeleter{work_size});

    crypto_argon2_config config{};
    config.algorithm = CRYPTO_ARGON2_ID;
    config.nb_blocks = params.memory_kib;
    config.nb_passes = params.passes;
    config.nb_lanes = params.lanes;

    crypto_argon2_inputs inputs{};
    inputs.pass = reinterpret_cast<const std::uint8_t *>(password.data());
    inputs.pass_size = static_cast<std::uint32_t>(password.size());
    inputs.salt = salt;
    inputs.salt_size = static_cast<std::uint32_t>(salt_size);

    SecretBytes key(kKeySize);
    crypto_argon2(key.data(), static_cast<std::uint32_t>(kKeySize), work.get(), config, inputs,
                  crypto_argon2_no_extras);
    return key;
}

bool keys_equal(const SecretBytes &a, const SecretBytes &b) {
    if (a.size() != kKeySize || b.size() != kKeySize) return false;
    return crypto_verify32(a.data(), b.data()) == 0;
}

void aead_encrypt(std::uint8_t *out, std::uint8_t mac[kMacSize], const SecretBytes &key,
                  const std::uint8_t nonce[kNonceSize], const std::uint8_t *ad, std::size_t ad_size,
                  const std::uint8_t *plain, std::size_t plain_size) {
    if (key.size() != kKeySize) throw std::logic_error("bad key size");
    crypto_aead_lock(out, mac, key.data(), nonce, ad, ad_size, plain, plain_size);
}

bool aead_decrypt(std::uint8_t *out, const std::uint8_t mac[kMacSize], const SecretBytes &key,
                  const std::uint8_t nonce[kNonceSize], const std::uint8_t *ad, std::size_t ad_size,
                  const std::uint8_t *cipher, std::size_t cipher_size) {
    if (key.size() != kKeySize) return false;
    if (crypto_aead_unlock(out, mac, key.data(), nonce, ad, ad_size, cipher, cipher_size) != 0) {
        secure_wipe(out, cipher_size);
        return false;
    }
    return true;
}

}  // namespace np
