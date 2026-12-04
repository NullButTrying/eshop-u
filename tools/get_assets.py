"""Download the original Wii U eShop images that the store page uses.

They are Nintendo's and are NOT part of this repository: each user downloads them for personal
use from a public archive of the original eShop web front-end
(github.com/Greeeeen-lol/Greeeeen-lol.github.io). Without them the store works but looks plainer.

Usage (from the project folder):
    python tools/get_assets.py
"""
import os
import struct
import sys
import urllib.request
import zlib
import colorsys

BASE = os.path.normpath(os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
OUT = os.path.join(BASE, "shop", "ninja", "img", "geisha")
ARCHIVE = ("https://raw.githubusercontent.com/Greeeeen-lol/Greeeeen-lol.github.io/main/"
           "geisha_wup.cdn.nintendo.net/geisha-wup.cdn.nintendo.net/")
FILES = {
    "bg_dialog.png": "geisha/image/bg_dialog_01.png",
    "eval_b1.png": "gameaboutpage_files/img_data01_01_evaluation_balloon_01.png",
    "eval_b2.png": "gameaboutpage_files/img_data01_01_evaluation_balloon_02.png",
    "eval_b3.png": "gameaboutpage_files/img_data01_01_evaluation_balloon_03.png",
    "eval_b4.png": "gameaboutpage_files/img_data01_01_evaluation_balloon_04.png",
    "eval_b5.png": "gameaboutpage_files/img_data01_01_evaluation_balloon_05.png",
    "eval_balloon.png": "geisha/image/data01_01/img_data01_01_evaluation_balloon.png",
    "ico_money06_credit.png": "geisha/image/buy/ico_money06_credit.png",
    "ico_money06_prepaid.png": "geisha/image/money/ico_money06_prepaid.png",
    "menu.png": "geisha/image/menu-s86d7c3ff7b.png",
    "pagination.png": "geisha/image/pagination-s043213fe99.png",
    "shot_back.png": "geisha/image/data01_01/btn_data01_01_back.png",
    "stars_l.png": "gameaboutpage_files/img_data01_01_evaluation_large_05.png",
    "stars_s.png": "gameaboutpage_files/img_data01_01_evaluation_small_05.png",
    "top.png": "geisha/image/top-sf60fceedc4.png",
}


def grey_version(png):
    """Same picture with a grey palette (the 'off' stars). Palette PNGs only."""
    out, p = [png[:8]], 8
    while p < len(png):
        n = struct.unpack(">I", png[p:p + 4])[0]
        tag, data = png[p + 4:p + 8], png[p + 8:p + 8 + n]
        if tag == b"PLTE":
            g = bytearray()
            for i in range(0, len(data), 3):
                r, gg, b = data[i:i + 3]
                v = int(150 + (0.299 * r + 0.587 * gg + 0.114 * b) * 0.35)
                g += bytes((v, v, v))
            data = bytes(g)
        out.append(struct.pack(">I", len(data)) + tag + data + struct.pack(">I", zlib.crc32(tag + data) & 0xFFFFFFFF))
        p += 12 + n
    return b"".join(out)


def dark_review_version(png, kind):
    """Darken pale review art while preserving gold ratings and PNG transparency."""
    out, p = bytearray(png), 8
    palette = None
    alpha = b""
    while p + 12 <= len(out):
        n = struct.unpack(">I", out[p:p + 4])[0]
        tag = bytes(out[p + 4:p + 8])
        data_at = p + 8
        if p + 12 + n > len(out):
            raise ValueError("invalid PNG chunk")
        if tag == b"PLTE":
            palette = data_at
        elif tag == b"tRNS":
            alpha = bytes(out[data_at:data_at + n])
        elif tag == b"IEND":
            break
        p += n + 12
    if palette is None:
        raise ValueError("review image has no palette")

    n = struct.unpack(">I", out[palette - 8:palette - 4])[0]
    for i in range(0, n, 3):
        index = i // 3
        if index < len(alpha) and alpha[index] == 0:
            continue
        r, g, b = out[palette + i:palette + i + 3]
        hi, lo = max(r, g, b), min(r, g, b)
        lum = (r + g + b) // 3
        if hi - lo > 110:
            continue  # keep the gold filled stars intact
        if kind == "bubble":
            if lum < 105:
                continue
            color = (37, 44, 56)
        else:
            if lum < 35:
                continue
            shade = (58 + (lum * 34 + 127) // 255) if kind == "empty" else (65 + (lum * 30 + 127) // 255)
            color = (shade - 5, shade, shade + 10)
        out[palette + i:palette + i + 3] = bytes(color)
    # PLTE participates in its own CRC; keep the output valid for the Wii U browser.
    tag_at = palette - 4
    crc_at = palette + n
    crc = zlib.crc32(bytes(out[tag_at:tag_at + 4]) + bytes(out[palette:crc_at])) & 0xFFFFFFFF
    out[crc_at:crc_at + 4] = struct.pack(">I", crc)
    return bytes(out)


def dark_menu_sprite(png, hue_degrees):
    """Make the native side-menu sheet crisp at 1:1 pixels and lift dark icon details."""
    if png[:8] != b"\x89PNG\r\n\x1a\n":
        raise ValueError("not a PNG")
    chunks, p, ihdr, compressed = [], 8, None, []
    while p + 12 <= len(png):
        n = struct.unpack(">I", png[p:p + 4])[0]
        tag, data = png[p + 4:p + 8], png[p + 8:p + 8 + n]
        if p + n + 12 > len(png):
            raise ValueError("invalid PNG chunk")
        if tag == b"IHDR":
            ihdr = data
        elif tag == b"IDAT":
            compressed.append(data)
        elif tag == b"IEND":
            break
        else:
            chunks.append((tag, data))
        p += n + 12
    if not ihdr or ihdr[8:13] != bytes((8, 6, 0, 0, 0)):
        raise ValueError("menu sprite must be non-interlaced RGBA8")
    w, h = struct.unpack(">II", ihdr[:8])
    bpp, stride = 4, w * 4
    raw = zlib.decompress(b"".join(compressed))
    if len(raw) != h * (stride + 1):
        raise ValueError("unexpected sprite data size")

    pixels = bytearray(h * stride)
    for y in range(h):
        src = y * (stride + 1)
        filt = raw[src]
        row = src + 1
        prev = (y - 1) * stride
        dst = y * stride
        for i in range(stride):
            a = pixels[dst + i - bpp] if i >= bpp else 0
            b = pixels[prev + i] if y else 0
            c = pixels[prev + i - bpp] if y and i >= bpp else 0
            if filt == 1:
                pixels[dst + i] = (raw[row + i] + a) & 255
            elif filt == 2:
                pixels[dst + i] = (raw[row + i] + b) & 255
            elif filt == 3:
                pixels[dst + i] = (raw[row + i] + (a + b) // 2) & 255
            elif filt == 4:
                q = a + b - c
                pa, pb, pc = abs(q - a), abs(q - b), abs(q - c)
                predictor = a if pa <= pb and pa <= pc else (b if pb <= pc else c)
                pixels[dst + i] = (raw[row + i] + predictor) & 255
            elif filt == 0:
                pixels[dst + i] = raw[row + i]
            else:
                raise ValueError("unsupported PNG filter")

    hue = (hue_degrees % 360.0) / 360.0
    for y in range(h):
        for x in range(w):
            i = (y * w + x) * 4
            r, g, b, a = pixels[i:i + 4]
            if not a:
                continue
            hh, sat, val = colorsys.rgb_to_hsv(r / 255.0, g / 255.0, b / 255.0)
            if sat >= 0.16 and 5 <= hh * 360 <= 65:
                rr, gg, bb = colorsys.hsv_to_rgb(hue, sat, val)
                pixels[i:i + 3] = bytes((round(rr * 255), round(gg * 255), round(bb * 255)))
                r, g, b = pixels[i:i + 3]
            in_icon = ((518 <= y < 630 and x < 55) or (630 <= y < 674 and x < 50) or
                       (718 <= y < 880 and x < 66) or (924 <= y < 1080 and x < 55))
            if not in_icon:
                continue
            hi, lo, lum = max(r, g, b), min(r, g, b), (r + g + b) // 3
            if lum >= 105 and hi - lo <= 110:
                shade = min(200, max(166, 166 + ((lum - 105) * 34 + 75) // 150))
                pixels[i:i + 3] = bytes((shade, shade + 3, shade + 8))
            elif lum < 70 and hi - lo <= 50:
                shade = 58 + lum // 7
                pixels[i:i + 3] = bytes((shade, shade + 5, shade + 12))

    def chunk(tag, data):
        return struct.pack(">I", len(data)) + tag + data + struct.pack(">I", zlib.crc32(tag + data) & 0xFFFFFFFF)

    scanlines = b"".join(b"\0" + pixels[y * stride:(y + 1) * stride] for y in range(h))
    return b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", ihdr) + chunk(b"IDAT", zlib.compress(scanlines, 6)) + chunk(b"IEND", b"")


def main():
    os.makedirs(OUT, exist_ok=True)
    print("Estas imagenes son de Nintendo: solo para uso personal, no las publiques.")
    bad = 0
    for name, rel in FILES.items():
        try:
            with urllib.request.urlopen(ARCHIVE + rel, timeout=30) as r:
                data = r.read()
        except Exception as e:  # noqa: BLE001 - report and go on
            print("  fallo  %s (%s)" % (name, e))
            bad += 1
            continue
        if data[:8] != b"\x89PNG\r\n\x1a\n":
            print("  fallo  %s (no es PNG)" % name)
            bad += 1
            continue
        with open(os.path.join(OUT, name), "wb") as f:
            f.write(data)
        if name in ("stars_l.png", "stars_s.png"):
            with open(os.path.join(OUT, name.replace(".png", "_off.png")), "wb") as f:
                f.write(grey_version(data))
        print("  ok     %s" % name)
    dark = {
        "eval_balloon.png": ("eval_balloon_dark.png", "bubble"),
        "stars_l_off.png": ("stars_l_off_dark.png", "empty"),
        "stars_s_off.png": ("stars_s_off_dark.png", "empty"),
        "stars_l.png": ("stars_l_dark.png", "filled"),
        "stars_s.png": ("stars_s_dark.png", "filled"),
    }
    dark.update({"eval_b%d.png" % i: ("eval_b%d_dark.png" % i, "filled") for i in range(1, 6)})
    for source, (name, kind) in dark.items():
        try:
            with open(os.path.join(OUT, source), "rb") as f:
                image = f.read()
            variant = dark_review_version(image, kind)
            with open(os.path.join(OUT, name), "wb") as f:
                f.write(variant)
            print("  ok     %s" % name)
        except (OSError, ValueError) as e:
            print("  fallo  %s (%s)" % (name, e))
            bad += 1
    try:
        with open(os.path.join(OUT, "menu.png"), "rb") as f:
            menu = f.read()
        for suffix, hue in (("", 30), ("-blue", 210), ("-green", 140), ("-pretendo", 270), ("-protarium", 350)):
            name = "menu%s-dark.png" % suffix
            with open(os.path.join(OUT, name), "wb") as f:
                f.write(dark_menu_sprite(menu, hue))
            print("  ok     %s" % name)
    except (OSError, ValueError) as e:
        print("  fallo  menu oscuro (%s)" % e)
        bad += 1
    print("Listo." if not bad else "%d imagenes fallaron; vuelve a intentarlo." % bad)
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
