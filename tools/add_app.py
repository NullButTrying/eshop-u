"""Add (or update) a downloadable homebrew in the eShop-U catalog.

Copies the file to shop/files/, the images to shop/img/<id>/, computes size and SHA-256
(the plugin checks it after downloading) and writes the entry in shop/catalog.json.

Examples (PowerShell, from the project folder):
  python tools/add_app.py E:\\ruta\\miapp.wuhb --id miapp --name "Mi App" --dest apps `
      --icon icono.png --banner banner.png --screens cap1.png cap2.png --desc "Que hace" --genre Utilidad
  python tools/add_app.py miplugin.wps --id miplugin --name "Mi Plugin" --dest plugins

Only publish homebrew you made or whose license allows redistribution (keep its LICENSE/credits).
"""
import argparse
import hashlib
import json
import os
import shutil
from datetime import date

BASE = os.path.normpath(os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
SHOP = os.path.join(BASE, "shop")
CATALOG = os.path.join(SHOP, "catalog.json")
EXT = {"apps": (".wuhb", ".rpx"), "plugins": (".wps",)}


def copy_img(src, item_id, name):
    if not src:
        return ""
    ext = os.path.splitext(src)[1].lower()
    if ext not in (".png", ".jpg", ".jpeg", ".gif"):
        raise SystemExit("Imagen no soportada (usa png/jpg/gif): " + src)
    d = os.path.join(SHOP, "img", item_id)
    os.makedirs(d, exist_ok=True)
    shutil.copyfile(src, os.path.join(d, name + ext))
    return "/img/%s/%s%s" % (item_id, name, ext)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("file")
    ap.add_argument("--id", required=True)
    ap.add_argument("--name", required=True)
    ap.add_argument("--dest", choices=("apps", "plugins"), required=True)
    ap.add_argument("--publisher", default="")
    ap.add_argument("--desc", default="")
    ap.add_argument("--genre", default="")
    ap.add_argument("--version", default="1.0")
    ap.add_argument("--color", default="#3a7bd5")
    ap.add_argument("--icon")
    ap.add_argument("--banner")
    ap.add_argument("--screens", nargs="*", default=[])
    ap.add_argument("--section", default="Novedades", help="seccion de la portada donde aparece")
    a = ap.parse_args()

    fname = os.path.basename(a.file)
    if not fname.lower().endswith(EXT[a.dest]):
        raise SystemExit("Para --dest %s el archivo debe ser %s" % (a.dest, "/".join(EXT[a.dest])))
    if not all(c.isalnum() or c in "._-" for c in fname):
        raise SystemExit("El nombre del archivo solo puede tener letras, numeros, . _ -")
    os.makedirs(os.path.join(SHOP, "files"), exist_ok=True)
    shutil.copyfile(a.file, os.path.join(SHOP, "files", fname))
    data = open(a.file, "rb").read()

    cat = json.load(open(CATALOG, encoding="utf-8"))
    old = next((i for i in cat["items"] if i.get("id") == a.id), {})
    item = dict(old)
    item.update({
        "id": a.id, "name": a.name,
        "publisher": a.publisher or old.get("publisher", ""),
        "category": "Plugin de Aroma" if a.dest == "plugins" else "App de Wii U (homebrew)",
        "genre": a.genre or old.get("genre", ""),
        "release": old.get("release") or date.today().strftime("%d/%m/%Y"),
        "size": "%.1f MB" % (len(data) / 1048576.0),
        "version": a.version, "color": old.get("color", a.color),
        "description": a.desc or old.get("description", ""),
        "download": {"url": "/files/" + fname, "file": fname, "dest": a.dest, "size": len(data),
                     "sha256": hashlib.sha256(data).hexdigest()},
    })
    if a.icon:
        item["icon"] = copy_img(a.icon, a.id, "icon")
    if a.banner:
        item["banner"] = copy_img(a.banner, a.id, "banner")
    if a.screens:
        item["screens"] = [copy_img(s, a.id, "shot%d" % (n + 1)) for n, s in enumerate(a.screens)]
    cat["items"] = [i for i in cat["items"] if i.get("id") != a.id]
    cat["items"].insert(0, item)
    sec = next((s for s in cat.setdefault("sections", []) if s["title"] == a.section), None)
    if not sec:
        sec = {"title": a.section, "items": []}
        cat["sections"].insert(0, sec)
    if a.id not in sec["items"]:
        sec["items"].insert(0, a.id)
    json.dump(cat, open(CATALOG, "w", encoding="utf-8"), ensure_ascii=False, indent=2)
    print("OK: %s (%s, %d bytes, sha256 %s)" % (a.name, fname, len(data), item["download"]["sha256"][:16] + "..."))


if __name__ == "__main__":
    main()
