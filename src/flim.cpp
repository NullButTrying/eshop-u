#include "flim.h"

#include <cstring>
#include <zlib.h>

static uint32_t be32(const uint8_t *p) { return (uint32_t) p[0] << 24 | (uint32_t) p[1] << 16 | (uint32_t) p[2] << 8 | p[3]; }
static uint16_t be16(const uint8_t *p) { return (uint16_t) (p[0] << 8 | p[1]); }
static uint32_t le32(const uint8_t *p) { return (uint32_t) p[3] << 24 | (uint32_t) p[2] << 16 | (uint32_t) p[1] << 8 | p[0]; }
static uint16_t le16(const uint8_t *p) { return (uint16_t) (p[1] << 8 | p[0]); }

// ---------------------------------------------------------------------------
// zlib archive
// ---------------------------------------------------------------------------
size_t arc_inflate(const uint8_t *in, size_t inLen, uint8_t *out, size_t outCap) {
    if (inLen >= 4 && memcmp(in, "SARC", 4) == 0) { // not compressed
        if (inLen > outCap) return 0;
        memcpy(out, in, inLen);
        return inLen;
    }
    size_t skip = 0;
    if (inLen > 6 && in[0] != 0x78 && in[4] == 0x78) skip = 4; // 4-byte size prefix
    z_stream z;
    memset(&z, 0, sizeof(z));
    if (inflateInit(&z) != Z_OK) return 0;
    z.next_in   = (Bytef *) (in + skip);
    z.avail_in  = (uInt) (inLen - skip);
    z.next_out  = out;
    z.avail_out = (uInt) outCap;
    int r       = inflate(&z, Z_FINISH);
    size_t n    = z.total_out;
    inflateEnd(&z);
    return r == Z_STREAM_END ? n : 0;
}

// ---------------------------------------------------------------------------
// SARC
// ---------------------------------------------------------------------------
bool sarc_find(const uint8_t *d, size_t len, const char *name, const uint8_t **file, size_t *fileLen) {
    if (len < 0x20 || memcmp(d, "SARC", 4) != 0) return false;
    bool be = d[6] == 0xFE && d[7] == 0xFF;
    auto u16 = [&](size_t o) { return be ? be16(d + o) : le16(d + o); };
    auto u32 = [&](size_t o) { return be ? be32(d + o) : le32(d + o); };
    uint32_t dataOff = u32(12);
    if (memcmp(d + 0x14, "SFAT", 4) != 0) return false;
    uint32_t count = u16(0x1A);
    size_t nodes   = 0x20;
    size_t sfnt    = nodes + (size_t) count * 16;
    if (sfnt + 8 > len || memcmp(d + sfnt, "SFNT", 4) != 0) return false;
    size_t names = sfnt + 8;
    size_t want  = strlen(name);
    for (uint32_t i = 0; i < count; i++) {
        size_t p      = nodes + (size_t) i * 16;
        uint32_t attr = u32(p + 4), s = u32(p + 8), e = u32(p + 12);
        if (!(attr & 0x01000000)) continue;
        size_t no = names + (size_t) (attr & 0xFFFF) * 4;
        if (no + want + 1 > len) continue;
        if (memcmp(d + no, name, want) != 0 || d[no + want] != 0) continue;
        if (e < s || (size_t) dataOff + e > len) return false;
        *file    = d + dataOff + s;
        *fileLen = e - s;
        return true;
    }
    return false;
}

// ---------------------------------------------------------------------------
// BFLIM -> PNG. GX2 address math as in tools/bflim2png.py (4 banks, 2 pipes, 256-byte groups).
// ---------------------------------------------------------------------------
static uint32_t pixel_index(uint32_t x, uint32_t y, uint32_t bpp) {
    uint32_t b[6];
    if (bpp == 8)       { b[0] = x & 1; b[1] = (x >> 1) & 1; b[2] = (x >> 2) & 1; b[3] = (y >> 1) & 1; b[4] = y & 1; b[5] = (y >> 2) & 1; }
    else if (bpp == 16) { b[0] = x & 1; b[1] = (x >> 1) & 1; b[2] = (x >> 2) & 1; b[3] = y & 1; b[4] = (y >> 1) & 1; b[5] = (y >> 2) & 1; }
    else if (bpp == 32) { b[0] = x & 1; b[1] = (x >> 1) & 1; b[2] = y & 1; b[3] = (x >> 2) & 1; b[4] = (y >> 1) & 1; b[5] = (y >> 2) & 1; }
    else if (bpp == 64) { b[0] = x & 1; b[1] = y & 1; b[2] = (x >> 1) & 1; b[3] = (x >> 2) & 1; b[4] = (y >> 1) & 1; b[5] = (y >> 2) & 1; }
    else                { b[0] = y & 1; b[1] = x & 1; b[2] = (x >> 1) & 1; b[3] = (x >> 2) & 1; b[4] = (y >> 1) & 1; b[5] = (y >> 2) & 1; }
    uint32_t v = 0;
    for (int i = 0; i < 6; i++) v |= b[i] << i;
    return v;
}

static uint32_t addr_micro(uint32_t x, uint32_t y, uint32_t bpp, uint32_t pitch) {
    uint32_t tileBytes = (64 * bpp + 7) / 8;
    uint32_t off       = tileBytes * ((x >> 3) + (y >> 3) * (pitch >> 3));
    return off + ((bpp * pixel_index(x, y, bpp)) >> 3);
}

static uint32_t addr_macro(uint32_t x, uint32_t y, uint32_t bpp, uint32_t pitch, uint32_t pipeSwz, uint32_t bankSwz) {
    const uint32_t BANKS = 4, PIPES = 2, GROUP_BITS = 8;
    uint32_t elem     = (bpp * pixel_index(x, y, bpp)) >> 3;
    uint32_t pipe     = ((y >> 3) ^ (x >> 3)) & 1;
    uint32_t bank     = (((y / (16 * PIPES)) ^ (x >> 3)) & 1) | (2 * (((y / (8 * PIPES)) ^ (x >> 4)) & 1));
    uint32_t bankPipe = pipe + PIPES * bank;
    bankPipe ^= pipeSwz + PIPES * bankSwz;
    bankPipe %= PIPES * BANKS;
    pipe = bankPipe % PIPES;
    bank = bankPipe / PIPES;
    uint32_t mtW = 8 * BANKS, mtH = 8 * PIPES;
    uint32_t mtBytes = (bpp * mtH * mtW + 7) / 8;
    uint32_t mtOff   = ((x / mtW) + (pitch / mtW) * (y / mtH)) * mtBytes;
    uint32_t total   = elem + (mtOff >> 3);
    uint32_t gmask   = (1u << GROUP_BITS) - 1;
    uint32_t high    = (total & ~gmask) << 3;
    uint32_t low     = total & gmask;
    return (bank << (1 + GROUP_BITS)) | (pipe << GROUP_BITS) | low | high;
}

static void rgb565(uint16_t c, uint8_t *o) {
    uint32_t r = (c >> 11) & 31, g = (c >> 5) & 63, b = c & 31;
    o[0] = (uint8_t) (r << 3 | r >> 2);
    o[1] = (uint8_t) (g << 2 | g >> 4);
    o[2] = (uint8_t) (b << 3 | b >> 2);
}

// 16 RGBA pixels of a BC1 block.
static void bc1_block(const uint8_t *blk, uint8_t px[16][4]) {
    uint16_t c0 = le16(blk), c1 = le16(blk + 2);
    uint8_t cs[4][4];
    rgb565(c0, cs[0]);
    rgb565(c1, cs[1]);
    cs[0][3] = cs[1][3] = 255;
    for (int i = 0; i < 3; i++) {
        if (c0 > c1) {
            cs[2][i] = (uint8_t) ((2 * cs[0][i] + cs[1][i]) / 3);
            cs[3][i] = (uint8_t) ((cs[0][i] + 2 * cs[1][i]) / 3);
        } else {
            cs[2][i] = (uint8_t) ((cs[0][i] + cs[1][i]) / 2);
            cs[3][i] = 0;
        }
    }
    cs[2][3] = 255;
    cs[3][3] = c0 > c1 ? 255 : 0;
    uint32_t idx = le32(blk + 4);
    for (int i = 0; i < 16; i++) memcpy(px[i], cs[(idx >> (2 * i)) & 3], 4);
}

struct PngOut {
    ByteSink sink;
    void *ctx;
};

static bool png_chunk(PngOut &o, const char *tag, const uint8_t *data, uint32_t n) {
    uint8_t h[8] = {(uint8_t) (n >> 24), (uint8_t) (n >> 16), (uint8_t) (n >> 8), (uint8_t) n,
                    (uint8_t) tag[0], (uint8_t) tag[1], (uint8_t) tag[2], (uint8_t) tag[3]};
    uLong crc = crc32(0, (const Bytef *) tag, 4);
    if (n) crc = crc32(crc, data, n);
    uint8_t c[4] = {(uint8_t) (crc >> 24), (uint8_t) (crc >> 16), (uint8_t) (crc >> 8), (uint8_t) crc};
    return o.sink(o.ctx, h, 8) && (n == 0 || o.sink(o.ctx, data, n)) && o.sink(o.ctx, c, 4);
}

bool flim_to_png(const uint8_t *d, size_t len, ByteSink sink, void *ctx) {
    if (len < 0x28) return false;
    const uint8_t *t = d + len - 0x28;
    if (memcmp(t, "FLIM", 4) != 0 || t[4] != 0xFE || t[5] != 0xFF) return false; // big endian only (Wii U)
    uint32_t w = be16(t + 0x1C), h = be16(t + 0x1E), fmt = t[0x22], st = t[0x23], ds = be32(t + 0x24);
    uint32_t tile = st & 31, swz = st >> 5;
    if (fmt != 12 || w == 0 || h == 0 || w > 2048 || h > 2048 || ds > len) return false; // BC1 only
    if (tile != 1 && tile != 2 && tile != 4) return false;
    const uint32_t bpp = 64, eb = 8;
    uint32_t bw = (w + 3) / 4, bh = (h + 3) / 4;
    uint32_t hal   = tile == 4 ? (bh + 15) / 16 * 16 : tile == 2 ? (bh + 7) / 8 * 8 : bh;
    uint32_t pitch = ds * 8 / bpp / hal;
    if (pitch < bw) return false;

    PngOut o = {sink, ctx};
    static const uint8_t sig[8] = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
    if (!sink(ctx, sig, 8)) return false;
    uint8_t ihdr[13] = {(uint8_t) (w >> 24), (uint8_t) (w >> 16), (uint8_t) (w >> 8), (uint8_t) w,
                        (uint8_t) (h >> 24), (uint8_t) (h >> 16), (uint8_t) (h >> 8), (uint8_t) h, 8, 6, 0, 0, 0};
    if (!png_chunk(o, "IHDR", ihdr, 13)) return false;

    // One block row (4 pixel rows, each with its filter byte) at a time.
    const size_t rowBytes = 1 + (size_t) w * 4;
    static uint8_t rows[4 * (1 + 2048 * 4)]; // not thread safe: one conversion at a time
    static uint8_t zout[0x4000];
    z_stream z;
    memset(&z, 0, sizeof(z));
    if (deflateInit(&z, 6) != Z_OK) return false;
    bool ok = true;
    for (uint32_t by = 0; by < bh && ok; by++) {
        uint32_t nrows = h - by * 4 < 4 ? h - by * 4 : 4;
        for (uint32_t r = 0; r < 4; r++) rows[r * rowBytes] = 0;
        for (uint32_t bx = 0; bx < bw; bx++) {
            uint32_t a = tile == 4 ? addr_macro(bx, by, bpp, pitch, swz & 1, (swz >> 1) & 3)
                       : tile == 2 ? addr_micro(bx, by, bpp, pitch)
                                   : (by * pitch + bx) * eb;
            if ((size_t) a + eb > ds) { ok = false; break; }
            uint8_t px[16][4];
            bc1_block(d + a, px);
            for (int j = 0; j < 16; j++) {
                uint32_t X = bx * 4 + (j & 3), Y = (uint32_t) (j >> 2);
                if (X < w && Y < nrows) memcpy(rows + Y * rowBytes + 1 + X * 4, px[j], 4);
            }
        }
        if (!ok) break;
        z.next_in  = rows;
        z.avail_in = (uInt) (rowBytes * nrows);
        int flush  = by + 1 == bh ? Z_FINISH : Z_NO_FLUSH;
        for (;;) {
            z.next_out  = zout;
            z.avail_out = sizeof(zout);
            int r       = deflate(&z, flush);
            if (r == Z_STREAM_ERROR) { ok = false; break; }
            uint32_t got = (uint32_t) (sizeof(zout) - z.avail_out);
            if (got && !png_chunk(o, "IDAT", zout, got)) { ok = false; break; }
            if (flush == Z_FINISH ? r == Z_STREAM_END : z.avail_out != 0) break;
        }
    }
    deflateEnd(&z);
    return ok && png_chunk(o, "IEND", nullptr, 0);
}

// ---------------------------------------------------------------------------
// Grey palette (same numbers as tools/get_assets.py)
// ---------------------------------------------------------------------------
bool png_grey_palette(const uint8_t *png, size_t len, uint8_t *out) {
    static const uint8_t sig[8] = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
    if (len < 8 || memcmp(png, sig, 8) != 0) return false;
    memcpy(out, png, len);
    size_t p = 8;
    while (p + 12 <= len) {
        uint32_t n = be32(png + p);
        if (p + 12 + (size_t) n > len) return false;
        if (memcmp(png + p + 4, "PLTE", 4) == 0) {
            uint8_t *data = out + p + 8;
            for (uint32_t i = 0; i + 2 < n; i += 3) {
                double l = 0.299 * data[i] + 0.587 * data[i + 1] + 0.114 * data[i + 2];
                uint8_t v = (uint8_t) (int) (150 + l * 0.35);
                data[i] = data[i + 1] = data[i + 2] = v;
            }
            uLong crc = crc32(0, out + p + 4, 4 + n);
            uint8_t *c = out + p + 8 + n;
            c[0] = (uint8_t) (crc >> 24); c[1] = (uint8_t) (crc >> 16); c[2] = (uint8_t) (crc >> 8); c[3] = (uint8_t) crc;
            return true;
        }
        p += 12 + n;
    }
    return false;
}
