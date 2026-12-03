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
    print("Listo." if not bad else "%d imagenes fallaron; vuelve a intentarlo." % bad)
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
