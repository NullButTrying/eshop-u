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
import re
import shutil
import subprocess
import sys
import time
import urllib.error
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


def fingerprint(c):
    """Identifies the published content (apps, news, notice, name), to tell if the site is up to date."""
    keep = {k: c.get(k) for k in ("title", "notice", "items", "featured", "news", "sections", "categories")}
    return hashlib.sha1(json.dumps(keep, ensure_ascii=False, sort_keys=True).encode("utf-8")).hexdigest()[:16]


def site_status():
    """Asks the published site itself: is it on surge, and is it what the panel has now?"""
    import urllib.request
    url = "http://%s/global.json" % SITE
    out = {"url": url, "online": False, "current": False}
    try:
        req = urllib.request.Request(url + "?t=%d" % int(time.time()), headers={"User-Agent": "eShop-U admin", "Cache-Control": "no-cache"})
        class NoRedirect(urllib.request.HTTPRedirectHandler):  # the console does not follow them
            def redirect_request(self, *a, **k):
                return None
        with urllib.request.build_opener(NoRedirect).open(req, timeout=10) as r:
            out["code"] = r.status
            out["server"] = r.headers.get("Server", "")
            g = json.loads(r.read().decode("utf-8"))
        out["online"] = g.get("site") == SITE
        out["current"] = out["online"] and g.get("pub") == fingerprint(admin.catalog())
        out["news"] = len(g.get("news", []))
        out["apps"] = len(g.get("items", []))
    except urllib.error.HTTPError as e:
        out["code"] = e.code
        if e.code == 404:
            out["err"] = "El sitio no existe todavía (HTTP 404): publícalo."
        elif e.code in (301, 302, 307, 308):
            out["err"] = ("El sitio redirige a HTTPS y la Wii U no puede abrirlo. Ejecuta: "
                          "npx surge %s config --force http" % SITE)
        else:
            out["err"] = "HTTP %d" % e.code
    except Exception as e:  # noqa: BLE001 - shown to the owner as is
        out["err"] = str(e)
    return out


def api_site(q):
    return dict(site_status(), ok=1)


def build():
    """Write the static site to global/out. Returns the number of files."""
    os.makedirs(OUT, exist_ok=True)
    for name in os.listdir(OUT):  # empty it (the folder itself may be in use, e.g. open in Explorer)
        p = os.path.join(OUT, name)
        if os.path.isdir(p):
            shutil.rmtree(p)
        else:
            os.remove(p)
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
    c["pub"] = fingerprint(c)
    admin.write_json(os.path.join(OUT, "catalog.json"), c)
    rev = hashlib.sha1(json.dumps([[n.get("title"), n.get("date"), n.get("body")] for n in c.get("news", [])],
                                  ensure_ascii=False).encode("utf-8")).hexdigest()[:16]
    g = {"news_rev": rev, "pub": c["pub"], "site": SITE, "title": c.get("title", "eShop-U"), "items": c.get("items", []),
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
    log = re.sub(r"\x1b\[[0-9;]*m", "", log)  # surge's terminal colours
    log = "\n".join(l for l in log.splitlines() if l.strip())[-3000:]
    if code != 0:
        raise ValueError("surge falló:\n" + log)
    # New surge.sh sites redirect http:// to https://, which the Wii U eShop cannot open.
    # Keep the site on plain HTTP (the plugin and the store page need it).
    try:
        code2, out2 = run([exe, "--yes", "surge", SITE, "config", "--force", "http"], 120)
        if code2 != 0:
            log += "\nAviso: no se pudo dejar el sitio en HTTP (surge config --force http)."
    except subprocess.TimeoutExpired:
        log += "\nAviso: surge config no respondió."
    st = {}
    for _ in range(6):  # surge may take a few seconds to serve the new copy
        st = site_status()
        if st["current"]:
            break
        time.sleep(3)
    return {"ok": 1, "files": n, "site": SITE, "log": log, "status": st}


admin.API["publish"] = api_publish
admin.API["site"] = api_site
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
