#include "flim.h"

#include <cmath>
#include <cstdlib>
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

static uint8_t paeth(uint8_t a, uint8_t b, uint8_t c) {
    int p = (int) a + b - c;
    int pa = abs(p - (int) a), pb = abs(p - (int) b), pc = abs(p - (int) c);
    return pa <= pb && pa <= pc ? a : (pb <= pc ? b : c);
}

static void rgb_to_hsv(uint8_t r8, uint8_t g8, uint8_t b8, double &h, double &s, double &v) {
    double r = r8 / 255.0, g = g8 / 255.0, b = b8 / 255.0;
    double mx = fmax(r, fmax(g, b)), mn = fmin(r, fmin(g, b)), d = mx - mn;
    h = 0; s = mx == 0 ? 0 : d / mx; v = mx;
    if (d == 0) return;
    if (mx == r) h = 60 * fmod((g - b) / d, 6.0);
    else if (mx == g) h = 60 * ((b - r) / d + 2);
    else h = 60 * ((r - g) / d + 4);
    if (h < 0) h += 360;
}

static void hsv_to_rgb(double h, double s, double v, uint8_t &r, uint8_t &g, uint8_t &b) {
    double c = v * s, x = c * (1 - fabs(fmod(h / 60.0, 2.0) - 1)), m = v - c;
    double rr = 0, gg = 0, bb = 0;
    if (h < 60) { rr = c; gg = x; }
    else if (h < 120) { rr = x; gg = c; }
    else if (h < 180) { gg = c; bb = x; }
    else if (h < 240) { gg = x; bb = c; }
    else if (h < 300) { rr = x; bb = c; }
    else { rr = c; bb = x; }
    r = (uint8_t) (fmin(255, fmax(0, (rr + m) * 255 + 0.5)));
    g = (uint8_t) (fmin(255, fmax(0, (gg + m) * 255 + 0.5)));
    b = (uint8_t) (fmin(255, fmax(0, (bb + m) * 255 + 0.5)));
}

struct PngMemoryOut { uint8_t *data; size_t cap, used; };
static bool png_memory_sink(void *ctx, const void *data, size_t n) {
    PngMemoryOut *o = (PngMemoryOut *) ctx;
    if (n > o->cap - o->used) return false;
    memcpy(o->data + o->used, data, n);
    o->used += n;
    return true;
}

static bool png_recolor_impl(const uint8_t *png, size_t len, double hueDegrees, bool dark, int kind,
                             uint8_t *out, size_t outCap, size_t *outLen) {
    static const uint8_t sig[8] = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
    if (!png || !out || !outLen || len < 33 || memcmp(png, sig, 8) != 0) return false;
    uint32_t w = 0, h = 0;
    size_t idatLen = 0;
    uint8_t ihdr[13], palette[768], paletteAlpha[256];
    memset(palette, 0, sizeof(palette));
    memset(paletteAlpha, 255, sizeof(paletteAlpha));
    uint32_t paletteEntries = 0, alphaEntries = 0;
    bool gotHeader = false, gotEnd = false;
    for (size_t p = 8; p + 12 <= len;) {
        uint32_t n = be32(png + p);
        if ((size_t) n > len - p - 12) return false;
        const uint8_t *tag = png + p + 4, *data = png + p + 8;
        if (!memcmp(tag, "IHDR", 4)) {
            if (n != 13) return false;
            memcpy(ihdr, data, 13); w = be32(data); h = be32(data + 4); gotHeader = true;
        } else if (!memcmp(tag, "PLTE", 4)) {
            if (!n || n > sizeof(palette) || n % 3) return false;
            memcpy(palette, data, n); paletteEntries = n / 3;
        } else if (!memcmp(tag, "tRNS", 4)) {
            if (n > sizeof(paletteAlpha)) return false;
            memcpy(paletteAlpha, data, n); alphaEntries = n;
        } else if (!memcmp(tag, "IDAT", 4)) {
            if (n > (size_t) -1 - idatLen) return false;
            idatLen += n;
        } else if (!memcmp(tag, "IEND", 4)) { gotEnd = true; break; }
        p += (size_t) n + 12;
    }
    if (!gotHeader || !gotEnd || !idatLen || w == 0 || h == 0 || w > 512 || h > 2048 ||
        ihdr[8] != 8 || (ihdr[9] != 6 && ihdr[9] != 3) || ihdr[10] != 0 || ihdr[11] != 0 || ihdr[12] != 0 ||
        (ihdr[9] == 3 && !paletteEntries)) return false;
    uint8_t inputBpp = ihdr[9] == 6 ? 4 : 1;
    size_t stride = (size_t) w * inputBpp, rowBytes = stride + 1;
    if ((size_t) h > (size_t) -1 / rowBytes) return false;
    size_t rawLen = rowBytes * h;
    uint8_t *compressed = (uint8_t *) malloc(idatLen);
    uint8_t *raw = (uint8_t *) malloc(rawLen);
    if (!compressed || !raw) { free(compressed); free(raw); return false; }
    size_t cp = 0;
    for (size_t p = 8; p + 12 <= len;) {
        uint32_t n = be32(png + p);
        const uint8_t *tag = png + p + 4, *data = png + p + 8;
        if (!memcmp(tag, "IDAT", 4)) { memcpy(compressed + cp, data, n); cp += n; }
        p += (size_t) n + 12;
        if (!memcmp(tag, "IEND", 4)) break;
    }
    uLongf rawGot = (uLongf) rawLen;
    bool ok = uncompress(raw, &rawGot, compressed, (uLong) idatLen) == Z_OK && rawGot == rawLen;
    free(compressed);
    if (!ok) { free(raw); return false; }
    for (uint32_t y = 0; y < h; y++) {
        uint8_t *row = raw + (size_t) y * rowBytes + 1;
        const uint8_t *prev = y ? raw + (size_t) (y - 1) * rowBytes + 1 : nullptr;
        uint8_t filter = row[-1];
        if (filter > 4) { free(raw); return false; }
        for (size_t i = 0; i < stride; i++) {
            uint8_t a = i >= inputBpp ? row[i - inputBpp] : 0, b = prev ? prev[i] : 0;
            uint8_t c = (prev && i >= inputBpp) ? prev[i - inputBpp] : 0;
            if (filter == 1) row[i] = (uint8_t) (row[i] + a);
            else if (filter == 2) row[i] = (uint8_t) (row[i] + b);
            else if (filter == 3) row[i] = (uint8_t) (row[i] + ((int) a + b) / 2);
            else if (filter == 4) row[i] = (uint8_t) (row[i] + paeth(a, b, c));
        }
        row[-1] = 0;
    }
    if (ihdr[9] == 3) {
        size_t rgbaStride = (size_t) w * 4, rgbaRowBytes = rgbaStride + 1;
        if ((size_t) h > (size_t) -1 / rgbaRowBytes) { free(raw); return false; }
        size_t rgbaLen = rgbaRowBytes * h;
        uint8_t *rgba = (uint8_t *) malloc(rgbaLen);
        if (!rgba) { free(raw); return false; }
        for (uint32_t y = 0; y < h; y++) {
            const uint8_t *srcRow = raw + (size_t) y * rowBytes + 1;
            uint8_t *dstRow = rgba + (size_t) y * rgbaRowBytes;
            dstRow[0] = 0;
            for (uint32_t x = 0; x < w; x++) {
                uint8_t index = srcRow[x];
                if (index >= paletteEntries) { free(rgba); free(raw); return false; }
                dstRow[1 + x * 4] = palette[index * 3];
                dstRow[2 + x * 4] = palette[index * 3 + 1];
                dstRow[3 + x * 4] = palette[index * 3 + 2];
                dstRow[4 + x * 4] = index < alphaEntries ? paletteAlpha[index] : 255;
            }
        }
        free(raw);
        raw = rgba;
        stride = rgbaStride;
        rowBytes = rgbaRowBytes;
        rawLen = rgbaLen;
        ihdr[9] = 6;
    }
    // Decode every row before changing colors, since PNG filters use the prior original row.
    for (uint32_t y = 0; y < h; y++) {
        uint8_t *row = raw + (size_t) y * rowBytes + 1;
        for (size_t i = 0; i < stride; i += 4) {
            if (!row[i + 3]) continue;
            double hue, sat, val;
            rgb_to_hsv(row[i], row[i + 1], row[i + 2], hue, sat, val);
            if (kind < 4 && sat >= 0.16 && hue >= 5 && hue <= 65)
                hsv_to_rgb(hueDegrees, sat, val, row[i], row[i + 1], row[i + 2]);

            if (!dark) continue;
            if (kind == 4 || kind == 5 || kind == 6) {
                int r = row[i], g = row[i + 1], b = row[i + 2];
                int hi = r > g ? r : g; if (b > hi) hi = b;
                int lo = r < g ? r : g; if (b < lo) lo = b;
                int lum = (r + g + b) / 3;
                if (hi - lo > 110) continue;
                if (kind == 4) {
                    if (lum < 105) continue;
                    row[i] = 37; row[i + 1] = 44; row[i + 2] = 56;
                } else {
                    if (lum < 35) continue;
                    int shade = kind == 5 ? 58 + (lum * 34 + 127) / 255
                                          : 65 + (lum * 30 + 127) / 255;
                    row[i] = (uint8_t) (shade - 5);
                    row[i + 1] = (uint8_t) shade;
                    row[i + 2] = (uint8_t) (shade + 10);
                }
                continue;
            }
            uint32_t x = (uint32_t) (i / 4);
            bool iconPixel = kind != 1 ||
                ((y >= 518 && y < 630 && x < 55) || (y >= 630 && y < 674 && x < 50) ||
                 (y >= 718 && y < 880 && x < 66) || (y >= 924 && y < 1080 && x < 55));
            if (!iconPixel) continue;
            int r = row[i], g = row[i + 1], b = row[i + 2];
            int hi = r > g ? r : g; if (b > hi) hi = b;
            int lo = r < g ? r : g; if (b < lo) lo = b;
            int lum = (r + g + b) / 3;
            if (lum >= 105 && hi - lo <= 110) {
                int shade = 166 + ((lum - 105) * 34 + 75) / 150;
                if (shade < 166) shade = 166;
                if (shade > 200) shade = 200;
                row[i] = (uint8_t) shade;
                row[i + 1] = (uint8_t) (shade + 3);
                row[i + 2] = (uint8_t) (shade + 8);
            } else if (lum < 70 && hi - lo <= 50) {
                // Lift near-black sprite details (button icons and their glossy edges) off the
                // dark background without changing the untouched pixels around the sprites.
                int shade = 58 + lum / 7;
                row[i] = (uint8_t) shade;
                row[i + 1] = (uint8_t) (shade + 5);
                row[i + 2] = (uint8_t) (shade + 12);
            }
        }
    }
    uLongf deflatedCap = compressBound((uLong) rawLen);
    uint8_t *deflated = (uint8_t *) malloc(deflatedCap);
    if (!deflated) { free(raw); return false; }
    uLongf deflatedLen = deflatedCap;
    ok = compress2(deflated, &deflatedLen, raw, (uLong) rawLen, 6) == Z_OK;
    free(raw);
    if (!ok) { free(deflated); return false; }
    PngMemoryOut mem = {out, outCap, 0};
    PngOut pngOut = {png_memory_sink, &mem};
    ok = png_memory_sink(&mem, sig, 8) && png_chunk(pngOut, "IHDR", ihdr, 13) &&
         png_chunk(pngOut, "IDAT", deflated, (uint32_t) deflatedLen) && png_chunk(pngOut, "IEND", nullptr, 0);
    free(deflated);
    if (ok) *outLen = mem.used;
    return ok;
}

bool png_recolor_orange(const uint8_t *png, size_t len, double hueDegrees,
                        uint8_t *out, size_t outCap, size_t *outLen) {
    return png_recolor_impl(png, len, hueDegrees, false, 0, out, outCap, outLen);
}

bool png_recolor_orange_dark(const uint8_t *png, size_t len, double hueDegrees, int kind,
                             uint8_t *out, size_t outCap, size_t *outLen) {
    if (kind < 1 || kind > 3) return false;
    return png_recolor_impl(png, len, hueDegrees, true, kind, out, outCap, outLen);
}

bool png_dark_review_asset(const uint8_t *png, size_t len, int kind,
                           uint8_t *out, size_t outCap, size_t *outLen) {
    if (kind < 4 || kind > 6) return false;
    return png_recolor_impl(png, len, 30.0, true, kind, out, outCap, outLen);
}
