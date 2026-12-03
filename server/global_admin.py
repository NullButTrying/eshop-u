"""
eShop-U - GLOBAL admin panel (for the project owner only).

The plugin's default store and the "global" apps, news and notice that every eShop-U user sees,
whatever store they use, live on a static site (by default http://eshop-u.surge.sh).
This panel edits that content on your PC and publishes it with one button.

    python server/global_admin.py            ->  http://127.0.0.1:8600/admin

Data (never committed, see .gitignore):
  global/catalog.json      apps, news, store name and notice of the global site
  global/files/, img/      uploaded programs and images
  global/cache/            admin password hash
  global/out/              the last published copy

Publishing uses surge (https://surge.sh, free):  first run  `npx surge login`  yourself.
Nintendo's images (tools/get_assets.py) are never published.

This is not the per-store portal: each store owner manages their own server at /admin of
server/shop_server.py.
"""

import hashlib
import json
import os
import shutil
import subprocess
import sys
from http.server import SimpleHTTPRequestHandler, ThreadingHTTPServer

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import admin  # noqa: E402

BASE = admin.BASE
GLOBAL = os.path.join(BASE, "global")
OUT = os.path.join(GLOBAL, "out")
NINJA = os.path.join(BASE, "shop", "ninja")
SITE = os.environ.get("ESHOPU_GLOBAL", "eshop-u.surge.sh")
PORT = 8600

# The admin module works on the global data instead of a store's.
admin.MODE = "global"
admin.SITE = SITE
admin.SHOP = GLOBAL
admin.CATALOG = os.path.join(GLOBAL, "catalog.json")
admin.CACHE = os.path.join(GLOBAL, "cache")
admin.USERS = os.path.join(admin.CACHE, "users.json")
admin.STATS = os.path.join(admin.CACHE, "stats.json")
admin.ADMIN = os.path.join(admin.CACHE, "admin.json")
admin.REVIEWS = os.path.join(admin.CACHE, "reviews.json")
admin.ACCOUNTS = os.path.join(admin.CACHE, "accounts.json")


def seed():
    """First run: start from the repository's shop/catalog.json."""
    if os.path.exists(admin.CATALOG):
        return
    c = admin.read_json(os.path.join(BASE, "shop", "catalog.json"), {})
    c["title"] = c.get("title") or "eShop-U"
    admin.write_json(admin.CATALOG, c)
    for sub in ("files", "img"):
        src = os.path.join(BASE, "shop", sub)
        if os.path.isdir(src):
            shutil.copytree(src, os.path.join(GLOBAL, sub), dirs_exist_ok=True,
                            ignore=shutil.ignore_patterns(".gitkeep", "*.part"))


def nintendo_asset(rel):
    """Images downloaded by tools/get_assets.py: personal use only, never published."""
    rel = rel.replace("\\", "/")
    name = rel.rsplit("/", 1)[-1]
    if rel.startswith("img/native/") and name.endswith(".png"):
        return True
    return rel.startswith("img/geisha/") and name.endswith(".png") and not name.startswith("cc_")


def build():
    """Write the static site to global/out. Returns the number of files."""
    if os.path.isdir(OUT):
        shutil.rmtree(OUT)
    os.makedirs(OUT)
    n = 0
    for root, _dirs, files in os.walk(NINJA):
        for f in files:
            src = os.path.join(root, f)
            rel = os.path.relpath(src, NINJA)
            if nintendo_asset(rel) or f.endswith((".bak", ".tmp", ".part")):
                continue
            dst = os.path.join(OUT, "ninja", rel)
            os.makedirs(os.path.dirname(dst), exist_ok=True)
            shutil.copy2(src, dst)
            n += 1
    for sub in ("files", "img"):
        src = os.path.join(GLOBAL, sub)
        if os.path.isdir(src):
            shutil.copytree(src, os.path.join(OUT, sub), ignore=shutil.ignore_patterns("*.part"))
            n += sum(len(f) for _r, _d, f in os.walk(os.path.join(OUT, sub)))
    c = admin.catalog()
    c["site"] = SITE
    admin.write_json(os.path.join(OUT, "catalog.json"), c)
    rev = hashlib.sha1(json.dumps([[n.get("title"), n.get("date"), n.get("body")] for n in c.get("news", [])],
                                  ensure_ascii=False).encode("utf-8")).hexdigest()[:16]
    g = {"news_rev": rev, "site": SITE, "title": c.get("title", "eShop-U"), "items": c.get("items", []),
         "featured": c.get("featured", []), "news": c.get("news", [])}
    if c.get("notice"):
        g["notice"] = c["notice"]
    admin.write_json(os.path.join(OUT, "global.json"), g)
    with open(os.path.join(OUT, "CNAME"), "w") as f:
        f.write(SITE)
    with open(os.path.join(OUT, "index.html"), "w", encoding="utf-8") as f:
        f.write('<!DOCTYPE html><meta charset="utf-8"><title>eShop-U</title>'
                '<p>eShop-U default store. Open the Nintendo eShop on a Wii U with the eShop-U plugin.</p>')
    return n + 4


def npx():
    exe = shutil.which("npx") or shutil.which("npx.cmd")
    if not exe:
        raise ValueError("No se encontró npx. Instala Node.js (https://nodejs.org).")
    return exe


def run(args, timeout):
    p = subprocess.run(args, capture_output=True, text=True, timeout=timeout, stdin=subprocess.DEVNULL,
                       encoding="utf-8", errors="replace")
    return p.returncode, (p.stdout + p.stderr)


def api_publish(q):
    n = build()
    if q.get("dry"):
        return {"ok": 1, "files": n, "out": OUT, "log": "Copia generada (sin publicar)."}
    exe = npx()
    try:
        code, who = run([exe, "--yes", "surge", "whoami"], 120)
    except subprocess.TimeoutExpired:
        raise ValueError("surge no respondió.")
    if code != 0 or "not authenticated" in who.lower():
        raise ValueError("Primero inicia sesión en surge: abre una terminal y ejecuta  npx surge login")
    try:
        code, log = run([exe, "--yes", "surge", OUT, SITE], 600)
    except subprocess.TimeoutExpired:
        raise ValueError("La publicación tardó demasiado.")
    log = "\n".join(l for l in log.splitlines() if l.strip())[-3000:]
    if code != 0:
        raise ValueError("surge falló:\n" + log)
    return {"ok": 1, "files": n, "site": SITE, "log": log}


admin.API["publish"] = api_publish
for k in ("users", "ban", "user_del", "reviews", "review_del"):  # no users or reviews on a static site
    admin.API.pop(k, None)


class Handler(SimpleHTTPRequestHandler):
    def __init__(self, *a, **kw):
        super().__init__(*a, directory=GLOBAL, **kw)

    def log_message(self, fmt, *args):
        pass

    def do_GET(self):
        if self.path == "/" :
            self.send_response(302)
            self.send_header("Location", "/admin")
            self.end_headers()
            return
        if self.path == "/admin" or self.path.startswith(("/admin/", "/admin?")):
            return admin.handle(self, "GET")
        if self.path.startswith(("/files/", "/img/")):   # previews in the panel
            return super().do_GET()
        self.send_error(404)

    def do_POST(self):
        if self.path.startswith("/admin/api/"):
            return admin.handle(self, "POST")
        self.send_error(404)


def main():
    seed()
    srv = ThreadingHTTPServer(("127.0.0.1", PORT), Handler)
    print("eShop-U global admin: http://127.0.0.1:%d/admin   (site: http://%s)" % (PORT, SITE))
    try:
        srv.serve_forever()
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    if len(sys.argv) > 1 and sys.argv[1].isdigit():
        PORT = int(sys.argv[1])
    main()
