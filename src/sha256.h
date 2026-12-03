#pragma once
#include <cstddef>
#include <cstdint>

struct Sha256 {
    uint32_t h[8];
    uint64_t len;
    uint8_t buf[64];
    uint32_t used;
};

void sha256_init(Sha256 &c);
void sha256_update(Sha256 &c, const void *data, size_t n);
void sha256_hex(Sha256 &c, char out[65]); // finalises
