"""Convert Wii U BFLIM textures (GX2 tiled) to PNG. No external modules.
Usage: python bflim2png.py <in.bflim> [...]   -> writes <name>.png next to each file
Supports formats: 0 L8, 1 A8, 5 RGB565, 9 RGBA8, 12 BC1, 13 BC2, 14 BC3, 15 BC4(L), 16 BC4(A), 17 BC5(LA)
Tile modes: 1 linear, 2 1D_TILED_THIN1, 4 2D_TILED_THIN1 (4 banks, 2 pipes, 256-byte interleave).
"""
import os, struct, sys, zlib

BANKS, PIPES, GROUP_BITS = 4, 2, 8


def pixel_index(x, y, bpp):
    if bpp == 8:
        b = [x & 1, (x >> 1) & 1, (x >> 2) & 1, (y >> 1) & 1, y & 1, (y >> 2) & 1]
    elif bpp == 16:
        b = [x & 1, (x >> 1) & 1, (x >> 2) & 1, y & 1, (y >> 1) & 1, (y >> 2) & 1]
    elif bpp == 32:
        b = [x & 1, (x >> 1) & 1, y & 1, (x >> 2) & 1, (y >> 1) & 1, (y >> 2) & 1]
    elif bpp == 64:
        b = [x & 1, y & 1, (x >> 1) & 1, (x >> 2) & 1, (y >> 1) & 1, (y >> 2) & 1]
    else:  # 128
        b = [y & 1, x & 1, (x >> 1) & 1, (x >> 2) & 1, (y >> 1) & 1, (y >> 2) & 1]
    v = 0
    for i, bit in enumerate(b):
        v |= bit << i
    return v


def addr_micro(x, y, bpp, pitch):
    tile_bytes = (64 * bpp + 7) // 8
    off = tile_bytes * ((x >> 3) + (y >> 3) * (pitch >> 3))
    return off + ((bpp * pixel_index(x, y, bpp)) >> 3)


def addr_macro(x, y, bpp, pitch, pipe_swz, bank_swz):
    elem = (bpp * pixel_index(x, y, bpp)) >> 3
    pipe = ((y >> 3) ^ (x >> 3)) & 1
    bank = (((y // (16 * PIPES)) ^ (x >> 3)) & 1) | (2 * (((y // (8 * PIPES)) ^ (x >> 4)) & 1))
    bank_pipe = pipe + PIPES * bank
    swizzle = pipe_swz + PIPES * bank_swz
    bank_pipe ^= swizzle  # slice 0, no sample split
    bank_pipe %= PIPES * BANKS
    pipe = bank_pipe % PIPES
    bank = bank_pipe // PIPES
    mt_w, mt_h = 8 * BANKS, 8 * PIPES
    mt_bytes = (bpp * mt_h * mt_w + 7) // 8
    mt_off = ((x // mt_w) + (pitch // mt_w) * (y // mt_h)) * mt_bytes
    total = elem + (mt_off >> 3)  # >> (bank bits + pipe bits)
    gmask = (1 << GROUP_BITS) - 1
    high = (total & ~gmask) << 3
    low = total & gmask
    return (bank << (1 + GROUP_BITS)) | (pipe << GROUP_BITS) | low | high


def rgb565(c):
    r, g, b = (c >> 11) & 31, (c >> 5) & 63, c & 31
    return (r << 3 | r >> 2, g << 2 | g >> 4, b << 3 | b >> 2)


def bc1_colors(blk, force4=False):
    c0, c1 = struct.unpack('<HH', blk[:4])
    a, b = rgb565(c0), rgb565(c1)
    if c0 > c1 or force4:
        cs = [a + (255,), b + (255,),
              tuple((2 * a[i] + b[i]) // 3 for i in range(3)) + (255,),
              tuple((a[i] + 2 * b[i]) // 3 for i in range(3)) + (255,)]
    else:
        cs = [a + (255,), b + (255,), tuple((a[i] + b[i]) // 2 for i in range(3)) + (255,), (0, 0, 0, 0)]
    idx = struct.unpack('<I', blk[4:8])[0]
    return [cs[(idx >> (2 * i)) & 3] for i in range(16)]


def bc4_vals(blk):
    a0, a1 = blk[0], blk[1]
    if a0 > a1:
        v = [a0, a1] + [((7 - i) * a0 + i * a1) // 7 for i in range(1, 7)]
    else:
        v = [a0, a1] + [((5 - i) * a0 + i * a1) // 5 for i in range(1, 5)] + [0, 255]
    bits = int.from_bytes(blk[2:8], 'little')
    return [v[(bits >> (3 * i)) & 7] for i in range(16)]


def decode_block(fmt, blk):
    """Return 16 RGBA tuples for a 4x4 block."""
    if fmt == 12:
        return bc1_colors(blk)
    if fmt == 13:
        cols = bc1_colors(blk[8:], True)
        al = int.from_bytes(blk[:8], 'little')
        return [c[:3] + ((((al >> (4 * i)) & 15) * 17),) for i, c in enumerate(cols)]
    if fmt == 14:
        al = bc4_vals(blk[:8])
        cols = bc1_colors(blk[8:], True)
        return [c[:3] + (al[i],) for i, c in enumerate(cols)]
    if fmt == 15:
        return [(v, v, v, 255) for v in bc4_vals(blk)]
    if fmt == 16:
        return [(255, 255, 255, v) for v in bc4_vals(blk)]
    if fmt == 17:
        l, a = bc4_vals(blk[:8]), bc4_vals(blk[8:])
        return [(l[i], l[i], l[i], a[i]) for i in range(16)]
    raise ValueError(fmt)


FMT = {  # fmt: (is_block, bits per element)
    0: (False, 8), 1: (False, 8), 5: (False, 16), 9: (False, 32),
    12: (True, 64), 13: (True, 128), 14: (True, 128), 15: (True, 64), 16: (True, 64), 17: (True, 128),
}


def write_png(path, w, h, rgba):
    raw = b''.join(b'\0' + bytes(rgba[y * w * 4:(y + 1) * w * 4]) for y in range(h))
    def chunk(t, d):
        return struct.pack('>I', len(d)) + t + d + struct.pack('>I', zlib.crc32(t + d) & 0xffffffff)
    png = b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', w, h, 8, 6, 0, 0, 0)) + \
        chunk(b'IDAT', zlib.compress(raw, 9)) + chunk(b'IEND', b'')
    open(path, 'wb').write(png)


def convert(path):
    d = open(path, 'rb').read()
    t = d[-0x28:]
    if t[:4] != b'FLIM':
        raise ValueError('not FLIM')
    w, h, _al, fmt, st, ds = struct.unpack('>HHHBBI', t[0x1c:0x28])
    tile, swz = st & 31, st >> 5
    pipe_swz, bank_swz = swz & 1, (swz >> 1) & 3
    block, bpp = FMT[fmt]
    bw, bh = ((w + 3) // 4, (h + 3) // 4) if block else (w, h)
    hal = (bh + 15) // 16 * 16 if tile == 4 else ((bh + 7) // 8 * 8 if tile == 2 else bh)
    pitch = ds * 8 // bpp // hal
    data = d[:ds]
    eb = bpp // 8
    out = bytearray(w * h * 4)
    for y in range(bh):
        for x in range(bw):
            if tile == 4:
                a = addr_macro(x, y, bpp, pitch, pipe_swz, bank_swz)
            elif tile == 2:
                a = addr_micro(x, y, bpp, pitch)
            else:
                a = (y * pitch + x) * eb
            e = data[a:a + eb]
            if block:
                px = decode_block(fmt, e)
                for j in range(16):
                    X, Y = x * 4 + (j & 3), y * 4 + (j >> 2)
                    if X < w and Y < h:
                        o = (Y * w + X) * 4
                        out[o:o + 4] = bytes(px[j])
            else:
                if fmt == 0:
                    p = (e[0], e[0], e[0], 255)
                elif fmt == 1:
                    p = (255, 255, 255, e[0])
                elif fmt == 5:
                    p = rgb565(struct.unpack('<H', e)[0]) + (255,)
                else:
                    p = tuple(e)
                o = (y * w + x) * 4
                out[o:o + 4] = bytes(p)
    dst = os.path.splitext(path)[0] + '.png'
    write_png(dst, w, h, out)
    return dst, w, h, fmt, tile


for p in sys.argv[1:]:
    try:
        print(convert(p))
    except Exception as ex:
        print(p, 'ERROR', ex)
