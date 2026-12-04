#pragma once
/**
 * Small image helpers with no Wii U dependencies (they are also built and tested on the PC):
 *  - find a file inside a Wii U SARC archive (the eShop applet's layout .arc files),
 *  - turn a BFLIM texture (GX2 tiled, BC1) into a PNG, written through a callback,
 *  - make the grey "off" copy of a palette PNG (the empty review stars).
 */
#include <cstddef>
#include <cstdint>

// Inflates a zlib-compressed archive (optionally with a 4-byte size prefix) into out.
// Returns the inflated size, or 0 on error / when it does not fit.
size_t arc_inflate(const uint8_t *in, size_t inLen, uint8_t *out, size_t outCap);

// Finds name (e.g. "timg/BG_00^i.bflim") in a SARC archive. Returns false if it is not there.
bool sarc_find(const uint8_t *sarc, size_t len, const char *name, const uint8_t **file, size_t *fileLen);

// Writes len bytes somewhere; returns false to stop.
typedef bool (*ByteSink)(void *ctx, const void *data, size_t len);

// BFLIM (BC1, tile modes 1/2/4, up to 2048x2048) -> RGBA PNG through sink. False if not supported.
// Uses static buffers: one conversion at a time.
bool flim_to_png(const uint8_t *flim, size_t len, ByteSink sink, void *ctx);

// Same PNG with a grey palette (only PLTE changes). out must hold len bytes. False if not a PNG.
bool png_grey_palette(const uint8_t *png, size_t len, uint8_t *out);

// Recolor orange pixels in an 8-bit RGBA PNG and write a new PNG with the same dimensions.
// hueDegrees is the replacement hue (0-360); output length is returned through outLen.
bool png_recolor_orange(const uint8_t *png, size_t len, double hueDegrees,
                        uint8_t *out, size_t outCap, size_t *outLen);
// Recolor a Nintendo sprite for a theme and darken its bright neutral icon pixels.
// kind: 1=menu sprite, 2=top bar sprite, 3=pagination sprite.
bool png_recolor_orange_dark(const uint8_t *png, size_t len, double hueDegrees, int kind,
                             uint8_t *out, size_t outCap, size_t *outLen);
// Create dark-mode review art: bubble (4), empty stars (5), filled/rating stars (6).
bool png_dark_review_asset(const uint8_t *png, size_t len, int kind,
                           uint8_t *out, size_t outCap, size_t *outLen);
