// SHA-256 (FIPS 180-4), used to verify downloaded updates against the
// release's SHA256SUMS.txt.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

namespace np {

class Sha256 {
public:
    Sha256();
    void update(const void *data, std::size_t size);
    // Returns the digest as 64 lowercase hex characters.
    std::string hex_digest();

private:
    void block(const std::uint8_t *p);
    std::uint32_t h_[8];
    std::uint8_t buf_[64];
    std::size_t buf_len_ = 0;
    std::uint64_t total_ = 0;
};

std::string sha256_hex(const void *data, std::size_t size);

}  // namespace np
