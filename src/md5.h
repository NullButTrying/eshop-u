#pragma once
// Minimal MD5 (RFC 1321), used to check Homebrew App Store packages (repo.json gives an md5 per zip).
#include <cstddef>
#include <cstdint>

struct Md5 {
    uint32_t a, b, c, d;
    uint64_t len;
    uint8_t buf[64];
    uint32_t used;
};

void md5_init(Md5 &m);
void md5_update(Md5 &m, const void *data, size_t n);
void md5_hex(Md5 &m, char out[33]); // finishes the hash
