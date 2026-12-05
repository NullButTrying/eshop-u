#!/usr/bin/env python3
"""
eShop-U - static server for the custom eShop page.

The eShop-U plugin (v11) makes the native eShop applet load
    http://<this PC>/ninja/wood_index.html?...
This server serves the files in ../shop/ over plain HTTP. No DNS, no TLS:
the console keeps its normal DNS and Pretendo keeps working for everything else.

Console sync (Mii + background music):
    While the eShop (an applet) is open, normal Aroma plugins such as FTPiiU are paused,
    so the console cannot be reached over FTP from inside the eShop. A background thread
    therefore talks to the console only when FTPiiU answers (Wii U Menu, games...):
      - it copies each account's Mii portrait (miiimg00.dat) into shop_cache/mii/<pid>.png,
        which the page then shows from /mii/<pid>.png;
      - it writes the music selected in Settings (bgm=...) into eshop-u.ini on the SD,
        which the plugin reads the next time the eShop opens.
    The console's IP is learned from its first request (saved in shop_cache/console.txt).

Usage (PowerShell, from the project folder):
    python server\\shop_server.py                     # port 80
    python server\\shop_server.py 8080                # another port (also set port= in eshop-u.ini)
    python server\\shop_server.py 80 192.168.100.4    # port + console IP (otherwise learned)
"""

import ftplib
import io
import json
from urllib.parse import urlsplit, parse_qs
import os
import re
import ssl
import struct
import sys
import threading
import time
import zlib
from datetime import datetime
from http.server import SimpleHTTPRequestHandler, ThreadingHTTPServer

import admin
import archived_videos

BASE = os.path.normpath(os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
ROOT = os.path.join(BASE, "shop")
LOG = os.path.join(BASE, "shop_requests.log")
CACHE = os.path.join(BASE, "shop_cache")
MII_CACHE = os.path.join(CACHE, "mii")
CONSOLE_FILE = os.path.join(CACHE, "console.txt")      # last console IP seen
BGM_PENDING = os.path.join(CACHE, "bgm_pending.txt")   # music chosen but not yet written to the console
ACCOUNTS = os.path.join(MII_CACHE, "accounts.json")   # principal id -> account id + Mii name
REVIEWS = os.path.join(CACHE, "reviews.json")          # reviews written from the store (kept on this PC)

PNG_SIG = bytes((0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A))
ZLIB_HDR = bytes((0x78, 0xDA))
INI_PATH = "/fs/vol/external01/wiiu/eshop-u.ini"      # plugin config on the console SD
ACT_DIR = "/storage_mlc/usr/save/system/act"            # account folders on the console
BGM_ALLOWED = ("BGM_WOOD_MAIN", "BGM_WOOD_SETTING", "BGM_WOOD_BOOT_0")
HBAS_HOST = "wiiu.cdn.fortheusers.org"                 # Homebrew App Store (hb-app.store) Wii U CDN
GLOBAL_HOST = os.environ.get("ESHOPU_GLOBAL", "eshop-u.surge.sh")    # global eShop-U site (default store, global apps and news)
PLUGIN_UPDATE_REPO = "eithancrea-true/eshop-u"
PLUGIN_UPDATE_DIR = os.path.join(CACHE, "plugin_update")
PLUGIN_UPDATE_FILE = os.path.join(PLUGIN_UPDATE_DIR, "eshop-u.wps")
PLUGIN_UPDATE_META = os.path.join(PLUGIN_UPDATE_DIR, "latest.json")
PLUGIN_UPDATE_TTL = 3600
PLUGIN_UPDATE_MAX = 32 * 1024 * 1024
NINTENDO_CA_FILE = os.path.join(os.path.dirname(os.path.abspath(__file__)), "certs", "nintendo-ca.pem")
_nintendo_tls_context = None
SYNC_EVERY = 10         # seconds between attempts to reach FTPiiU
MII_REFRESH = 3600       # re-read the Mii portraits at most once an hour

LOCAL = ("127.0.0.1", "::1")
lock = threading.Lock()
plugin_update_lock = threading.Lock()
wake = threading.Event()


def say(msg):
    print("[%s] %s" % (datetime.now().strftime("%H:%M:%S"), msg), flush=True)


def read_text(path):
    try:
        with open(path, encoding="utf-8") as f:
            return f.read().strip()
    except OSError:
        return ""


def write_text(path, text):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "w", encoding="utf-8") as f:
        f.write(text)


def load_plugin_update():
    """Download and cache the latest stable Aroma plugin release from the fixed GitHub repo."""
    with plugin_update_lock:
        old = read_json(PLUGIN_UPDATE_META, {})
        if (old.get("version") and old.get("size") and old.get("sha256") and
                time.time() - old.get("checked", 0) < PLUGIN_UPDATE_TTL and os.path.isfile(PLUGIN_UPDATE_FILE)):
            return old

        import hashlib
        import urllib.request
        request = urllib.request.Request(
            "https://api.github.com/repos/%s/releases/latest" % PLUGIN_UPDATE_REPO,
            headers={"Accept": "application/vnd.github+json", "User-Agent": "eShop-U-updater"})
        with urllib.request.urlopen(request, timeout=20) as response:
            release = json.loads(response.read(2 * 1024 * 1024))
        version = str(release.get("tag_name", ""))[:32]
        if not re.match(r"^v?\d+(?:\.\d+){1,3}(?:[-+][A-Za-z0-9.-]+)?$", version):
            raise ValueError("invalid release version")
        assets = release.get("assets") or []
        asset = next((a for a in assets if str(a.get("name", "")).lower() == "eshop-u.wps"), None)
        if asset is None:
            candidates = [a for a in assets if "eshop-u" in str(a.get("name", "")).lower() and str(a.get("name", "")).lower().endswith(".wps")]
            if len(candidates) == 1:
                asset = candidates[0]
        if not asset or not asset.get("browser_download_url"):
            raise ValueError("release has no eshop-u.wps asset")
        expected_size = int(asset.get("size") or 0)
        if expected_size <= 0 or expected_size > PLUGIN_UPDATE_MAX:
            raise ValueError("release asset size is invalid")

        req = urllib.request.Request(str(asset["browser_download_url"]), headers={"User-Agent": "eShop-U-updater"})
        with urllib.request.urlopen(req, timeout=60) as response:
            binary = response.read(PLUGIN_UPDATE_MAX + 1)
        if len(binary) != expected_size or len(binary) > PLUGIN_UPDATE_MAX:
            raise ValueError("release asset size mismatch")
        digest = hashlib.sha256(binary).hexdigest()
        published_digest = str(asset.get("digest") or "")
        if published_digest.startswith("sha256:") and published_digest[7:].lower() != digest:
            raise ValueError("release asset digest mismatch")

        os.makedirs(PLUGIN_UPDATE_DIR, exist_ok=True)
        tmp = PLUGIN_UPDATE_FILE + ".part"
        with open(tmp, "wb") as f:
            f.write(binary)
        os.replace(tmp, PLUGIN_UPDATE_FILE)
        info = {"checked": time.time(), "version": version, "size": len(binary), "sha256": digest}
        write_text(PLUGIN_UPDATE_META, json.dumps(info))
        say("[plugin update] cached GitHub release %s (%d bytes)" % (version, len(binary)))
        return info


# --------------------------------------------------------------------------- images
def tga_to_png(t):
    """Uncompressed 24/32-bit TGA (the console's Mii portrait) -> PNG bytes, no extra libraries."""
    w, h = struct.unpack("<HH", t[12:16])
    bpp, desc, off = t[16], t[17], 18 + t[0]
    n = bpp // 8
    px = t[off:off + w * h * n]
    rows = []
    for y in range(h):
        yy = y if desc & 0x20 else h - 1 - y
        r = px[yy * w * n:(yy + 1) * w * n]
        out = bytearray(1)
        for x in range(w):
            i = x * n
            out += bytes((r[i + 2], r[i + 1], r[i], r[i + 3] if n == 4 else 255))
        rows.append(bytes(out))

    def chunk(tag, d):
        return struct.pack(">I", len(d)) + tag + d + struct.pack(">I", zlib.crc32(tag + d) & 0xFFFFFFFF)
    return (PNG_SIG + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 6, 0, 0, 0)) +
            chunk(b"IDAT", zlib.compress(b"".join(rows), 9)) + chunk(b"IEND", b""))



def read_json(path, default):
    try:
        with open(path, encoding="utf-8") as f:
            return json.load(f)
    except (OSError, ValueError):
        return default


def write_json(path, obj):
    tmp = path + ".tmp"
    with open(tmp, "w", encoding="utf-8") as f:
        json.dump(obj, f, ensure_ascii=False, indent=1)
    os.replace(tmp, path)


# --------------------------------------------------------------------------- reviews
# The Homebrew App Store has no ratings, so this store keeps its own: one review per user and title,
# with the user's Mii (copied from the console) as name and picture.
ITEM_RE = re.compile(r"^[A-Za-z0-9_.:+-]{1,80}$")
USER_RE = re.compile(r"^[A-Za-z0-9_.-]{1,16}$")
WHO = ("everyone", "gamers")
STYLE = ("casual", "intense")
MAX_TEXT = 200


def who_is(q):
    """(key, pid, name) of the person asking, from the page's pid and/or account id."""
    accounts = read_json(ACCOUNTS, {})
    pid = q.get("pid", "")
    user = q.get("user", "")
    if not pid.isdigit() or not (0 < int(pid) < 2 ** 32):
        pid = ""
    if not USER_RE.match(user):
        user = ""
    if not pid and user:
        for k, v in accounts.items():
            if v.get("account") == user:
                pid = k
                break
    if not pid and not user and len(accounts) == 1:   # only one account on the console
        pid = next(iter(accounts))
    if not pid and not user:
        return None
    info = accounts.get(pid, {}) if pid else {}
    name = info.get("mii") or info.get("account") or user or "Mii"
    return ("p:" + pid if pid else "u:" + user), pid, name


def review_list(item, me):
    data = read_json(REVIEWS, {})
    out = []
    for key, r in (data.get(item) or {}).items():
        r = dict(r)
        r["mine"] = bool(me and key == me[0])
        out.append(r)
    out.sort(key=lambda r: r.get("time", 0), reverse=True)
    return out


def clean_text(t):
    t = re.sub(r"[\x00-\x08\x0b-\x1f\x7f]", "", t).strip()
    t = re.sub(r"\n{3,}", "\n\n", t)
    return t[:MAX_TEXT]

# --------------------------------------------------------------------------- console (FTPiiU)
def ftp_get(ftp, path):
    buf = io.BytesIO()
    ftp.retrbinary("RETR " + path, buf.write)
    return buf.getvalue()


def copy_miis(ftp):
    """Every account on the console -> shop_cache/mii/<principal id>.png. Returns how many were saved."""
    saved = 0
    accounts = {}
    for name in ftp.nlst(ACT_DIR):
        folder = name if name.startswith("/") else ACT_DIR + "/" + name
        if not re.search(r"/8[0-9a-fA-F]{7}$", folder):
            continue
        try:
            acct = ftp_get(ftp, folder + "/account.dat")
        except ftplib.all_errors:
            continue
        m = re.search(rb"PrincipalId=([0-9a-fA-F]{8})", acct)
        if not m or int(m.group(1), 16) == 0:
            continue
        pid = int(m.group(1), 16)
        info = {}
        a = re.search(rb"AccountId=([A-Za-z0-9_.-]{1,16})", acct)
        if a:
            info["account"] = a.group(1).decode("ascii")
        n = re.search(rb"MiiName=([0-9a-fA-F]{4,44})", acct)
        if n:
            try:
                info["mii"] = bytes.fromhex(n.group(1).decode("ascii")).decode("utf-16-be").split("\x00")[0]
            except (ValueError, UnicodeDecodeError):
                pass
        accounts[str(pid)] = info
        try:
            data = ftp_get(ftp, folder + "/miiimg00.dat")
        except ftplib.all_errors:
            continue
        if data[:2] == ZLIB_HDR:
            data = zlib.decompress(data)
        os.makedirs(MII_CACHE, exist_ok=True)
        with open(os.path.join(MII_CACHE, "%d.png" % int(m.group(1), 16)), "wb") as f:
            f.write(tga_to_png(data))
        saved += 1
    if accounts:
        with lock:
            write_json(ACCOUNTS, accounts)
    return saved


def write_bgm(ftp, bgm):
    """Set bgm=<track> in the plugin's ini, keeping every other line."""
    try:
        lines = ftp_get(ftp, INI_PATH).decode("utf-8", "replace").splitlines()
    except ftplib.all_errors:
        lines = []
    out, done = [], False
    for line in lines:
        if re.match(r"^\s*bgm\s*=", line):
            if not done:
                out.append("bgm=" + bgm)
                done = True
            continue
        out.append(line)
    if not done:
        out.append("# Background music: BGM_WOOD_MAIN, BGM_WOOD_SETTING, or BGM_WOOD_BOOT_0")
        out.append("bgm=" + bgm)
    ftp.storbinary("STOR " + INI_PATH, io.BytesIO(("\n".join(out) + "\n").encode("utf-8")))


def sync_once(console, force_mii=False):
    """One attempt. Returns False when FTPiiU does not answer (e.g. the eShop is open)."""
    try:
        ftp = ftplib.FTP()
        ftp.connect(console, 21, timeout=4)
        ftp.login()
    except ftplib.all_errors:
        return False
    try:
        with lock:
            bgm = read_text(BGM_PENDING)
        if bgm in BGM_ALLOWED:
            write_bgm(ftp, bgm)
            with lock:
                if read_text(BGM_PENDING) == bgm:
                    os.remove(BGM_PENDING)
            say("[sync] music saved to the console: bgm=%s (takes effect when the eShop opens)" % bgm)
        stamp = os.path.join(MII_CACHE, ".updated")
        if force_mii or not os.path.exists(stamp) or not os.path.exists(ACCOUNTS) or time.time() - os.path.getmtime(stamp) > MII_REFRESH:
            n = copy_miis(ftp)
            write_text(stamp, str(int(time.time())))
            say("[sync] Mii copied from the console: %d" % n)
    except ftplib.all_errors + (ValueError, struct.error, zlib.error) as e:
        say("[sync] FTPiiU error on %s: %s" % (console, e))
    finally:
        try:
            ftp.quit()
        except ftplib.all_errors:
            pass
    return True


def sync_loop():
    reachable = None
    while True:
        console = read_text(CONSOLE_FILE)
        if console:
            try:
                ok = sync_once(console)
            except Exception as e:  # never let the sync thread die
                say("[sync] unexpected error: %s" % e)
                ok = False
            if ok != reachable:
                say("[sync] FTPiiU on %s: %s" % (console, "available" if ok else
                                                  "not responding (normal while the eShop is open)"))
                reachable = ok
        wake.wait(SYNC_EVERY)
        wake.clear()


# --------------------------------------------------------------------------- HTTP
class ShopHandler(SimpleHTTPRequestHandler):
    extensions_map = {
        **SimpleHTTPRequestHandler.extensions_map,
        ".html": "text/html; charset=utf-8",
        ".js": "application/javascript; charset=utf-8",
        ".json": "application/json; charset=utf-8",
        ".css": "text/css; charset=utf-8",
    }

    def __init__(self, *args, **kwargs):
        super().__init__(*args, directory=ROOT, **kwargs)

    def do_GET(self):
        update_path = urlsplit(self.path).path
        if update_path.startswith("/ninja/wayback/"):
            if not archived_videos.serve(self, update_path.rsplit("/", 1)[-1]):
                self.send_error(404, "unknown archived video")
            return
        if update_path == "/__eshopu__/plugin-update":
            self.plugin_update_manifest()
            return
        if update_path == "/__eshopu__/plugin-update/file":
            self.serve_plugin_update()
            return
        ip = self.client_address[0]
        ua = self.headers.get("User-Agent", "")
        if ip not in LOCAL and ("NX/" in ua or "Nintendo" in ua) and read_text(CONSOLE_FILE) != ip:
            write_text(CONSOLE_FILE, ip)            # remember the console for the sync thread
            say("[sync] console detected at %s" % ip)
        if self.path == "/admin" or self.path.startswith(("/admin/", "/admin?")):
            admin.handle(self, "GET")
            return
        if self.path.startswith("/__eshopu__/hello"):
            self.hello(ip)
            return
        if self.path.startswith("/files/"):
            if admin.is_banned(ip):
                self.send_error(403, "blocked")
                return
            if os.path.isfile(os.path.join(ROOT, "files", os.path.basename(urlsplit(self.path).path))):
                admin.count_download(self.path, ip)
        m = re.match(r"^/__eshopu__/bgm\?id=([A-Z0-9_]+)", self.path)
        if m:
            self.save_bgm(m.group(1))
            return
        if self.path.startswith("/__eshopu__/whoami"):   # the console's own IP (diagnostics)
            body = ip.encode()
            self.send_response(200)
            self.send_header("Content-Type", "text/plain")
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)
            return
        if re.match(r"^/__eshopu__/(reviews|review|review_del|me|ratings)\?", self.path):
            self.reviews_api()
            return
        # Beacons from the page (/__eshopu__/event?e=...): logged, answered with 204.
        if self.path.startswith("/__eshopu__/"):
            self.send_response(204)
            self.end_headers()
            return
        # Global eShop-U site (apps and news for everyone). On the console the plugin answers
        # /__global__/ itself; this copy is for testing the page on the PC.
        if self.path.startswith("/__global__/") and ".." not in self.path:
            self.serve_remote(GLOBAL_HOST, self.path[len("/__global__"):])
            return
        m = re.match(r"^/__kanzashi__/i/([0-9a-f]{64}\.jpg)$", urlsplit(self.path).path, re.I)
        if m:
            self.serve_kanzashi(m.group(1).lower())
            return
        m = re.match(r"^/mii/(\d{1,12})\.png", self.path)
        if m:
            self.serve_mii(m.group(1))
            return
        # Homebrew App Store list and images. On the console the plugin answers /__hbas__/ itself;
        # this copy is for testing the page on the PC.
        m = re.match(r"^/__hbas__/(repo\.json|packages/[A-Za-z0-9_.+-]{1,64}/(?:icon|screen\d{0,2})\.png|packages/[A-Za-z0-9_.+-]{1,64}/manifest\.install)(?:\?.*)?$", self.path)
        if m:
            self.serve_hbas(m.group(1))
            return
        super().do_GET()

    def do_HEAD(self):
        path = urlsplit(self.path).path
        if path.startswith("/ninja/wayback/"):
            if not archived_videos.serve(self, path.rsplit("/", 1)[-1]):
                self.send_error(404, "unknown archived video")
            return
        super().do_HEAD()

    def do_POST(self):
        if self.path.startswith("/admin/api/"):
            admin.handle(self, "POST")
            return
        self.send_error(405)

    def hello(self, ip):
        """The page opened: remember the user; tell the page if it is blocked and the store's notice."""
        q = {k: v[0] for k, v in parse_qs(urlsplit(self.path).query, keep_blank_values=True).items()}
        pid = q.get("pid", "") if q.get("pid", "").isdigit() else ""
        user = q.get("user", "") if USER_RE.match(q.get("user", "")) else ""
        u = admin.seen(ip, pid, user, q.get("lang", "")[:5], q.get("v", "")[:10])
        self.send_json({"ok": 1, "banned": 1 if u.get("banned") else 0, "reason": u.get("ban_reason", "") if u.get("banned") else "",
                        "notice": admin.store_notice()})

    def send_json(self, obj, code=200):
        body = json.dumps(obj, ensure_ascii=False).encode("utf-8")
        self.send_response(code)
        self.send_header("Content-Type", "application/json; charset=utf-8")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def plugin_update_manifest(self):
        try:
            info = load_plugin_update()
        except Exception as e:
            say("[plugin update] check failed: %s" % e)
            self.send_json({"ok": 0, "err": "unavailable"}, 503)
            return
        self.send_json({"ok": 1, "version": info["version"], "size": info["size"],
                        "sha256": info["sha256"], "url": "/__eshopu__/plugin-update/file"})

    def serve_plugin_update(self):
        try:
            info = load_plugin_update()
            with open(PLUGIN_UPDATE_FILE, "rb") as f:
                body = f.read(PLUGIN_UPDATE_MAX + 1)
        except Exception as e:
            say("[plugin update] download failed: %s" % e)
            self.send_json({"ok": 0, "err": "unavailable"}, 503)
            return
        if len(body) != info["size"] or len(body) > PLUGIN_UPDATE_MAX:
            self.send_json({"ok": 0, "err": "invalid_asset"}, 503)
            return
        self.send_response(200)
        self.send_header("Content-Type", "application/octet-stream")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def reviews_api(self):
        u = urlsplit(self.path)
        what = u.path.rsplit("/", 1)[-1]
        q = {k: v[0] for k, v in parse_qs(u.query, keep_blank_values=True).items()}
        me = who_is(q)
        if what == "ratings":   # every title: [sum of stars, votes]
            data = read_json(REVIEWS, {})
            out = {}
            for item, revs in data.items():
                if revs:
                    out[item] = [sum(r.get("stars", 0) for r in revs.values()), len(revs)]
            self.send_json({"ok": 1, "r": out})
            return
        if what == "me":
            self.send_json({"ok": 1, "pid": me[1] if me else "", "name": me[2] if me else ""})
            return
        item = q.get("id", "")
        if not ITEM_RE.match(item):
            self.send_json({"ok": 0, "err": "id"}, 400)
            return
        if what in ("review", "review_del"):
            if admin.is_banned(self.client_address[0], me[1] if me else "", q.get("user", "")):
                self.send_json({"ok": 0, "err": "blocked"}, 403)
                return
            if not me:
                self.send_json({"ok": 0, "err": "user"}, 400)
                return
            with lock:
                data = read_json(REVIEWS, {})
                mine = data.setdefault(item, {})
                if what == "review_del":
                    mine.pop(me[0], None)
                    say("[reviews] %s deleted their review for %s" % (me[2], item))
                else:
                    try:
                        stars = int(q.get("stars", "0"))
                    except ValueError:
                        stars = 0
                    if not 1 <= stars <= 5:
                        self.send_json({"ok": 0, "err": "stars"}, 400)
                        return
                    mine[me[0]] = {
                        "pid": me[1], "name": me[2], "stars": stars,
                        "who": q.get("who") if q.get("who") in WHO else "",
                        "style": q.get("style") if q.get("style") in STYLE else "",
                        "text": clean_text(q.get("text", "")),
                        "time": int(time.time()),
                    }
                    say("[reviews] %s rated %s with %d stars" % (me[2], item, stars))
                if not mine:
                    data.pop(item, None)
                write_json(REVIEWS, data)
        self.send_json({"ok": 1, "me": {"pid": me[1], "name": me[2]} if me else None, "reviews": review_list(item, me)})

    def serve_remote(self, host, path):
        import urllib.request
        try:
            with urllib.request.urlopen("http://%s%s" % (host, path), timeout=15) as r:
                body = r.read()
                ctype = r.headers.get("Content-Type", "application/octet-stream")
        except Exception as e:
            self.send_error(502, "global: %s" % e)
            return
        self.send_response(200)
        self.send_header("Content-Type", ctype)
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def serve_hbas(self, rel):
        import urllib.request
        try:
            with urllib.request.urlopen("http://%s/%s" % (HBAS_HOST, rel), timeout=15) as r:
                body = r.read()
                ctype = r.headers.get("Content-Type", "application/octet-stream")
        except Exception as e:
            self.send_error(502, "App Store: %s" % e)
            return
        self.send_response(200)
        self.send_header("Content-Type", ctype)
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def serve_kanzashi(self, filename):
        """Proxy official CDN artwork for browsers that reject Nintendo's certificate chain."""
        import urllib.request
        try:
            global _nintendo_tls_context
            if _nintendo_tls_context is None:
                _nintendo_tls_context = (ssl.create_default_context(cafile=NINTENDO_CA_FILE)
                                         if os.path.isfile(NINTENDO_CA_FILE) else ssl.create_default_context())
                if hasattr(ssl, "VERIFY_X509_STRICT"):
                    # Keep hostname and chain verification while accepting Nintendo's legacy root CA.
                    _nintendo_tls_context.verify_flags &= ~ssl.VERIFY_X509_STRICT
            request = urllib.request.Request(
                "https://kanzashi-wup.cdn.nintendo.net/i/" + filename,
                headers={"User-Agent": "eShop-U artwork proxy"})
            with urllib.request.urlopen(request, timeout=12, context=_nintendo_tls_context) as response:
                body = response.read((8 << 20) + 1)
                content_type = response.headers.get("Content-Type", "image/jpeg")
            if len(body) > 8 << 20:
                raise ValueError("image is too large")
        except Exception as e:
            say("[art] Nintendo CDN request failed for %s: %s" % (filename, e))
            self.send_error(502, "Nintendo artwork is temporarily unavailable")
            return
        self.send_response(200)
        self.send_header("Content-Type", content_type)
        self.send_header("Content-Length", str(len(body)))
        self.send_header("Cache-Control", "public, max-age=86400")
        self.end_headers()
        self.wfile.write(body)

    def save_bgm(self, bgm):
        if bgm not in BGM_ALLOWED:
            self.send_error(400, "unknown track")
            return
        with lock:
            write_text(BGM_PENDING, bgm)
        say("[bgm] selected %s: it will be saved to the console when it returns to the Wii U Menu" % bgm)
        wake.set()
        self.send_response(204)
        self.end_headers()

    def serve_mii(self, pid):
        path = os.path.join(MII_CACHE, pid + ".png")
        if not os.path.exists(path):
            say("[mii] no copy of Mii %s yet: it will be copied when FTPiiU responds (Wii U Menu)" % pid)
            self.send_error(404, "Mii not copied yet")
            return
        with open(path, "rb") as f:
            body = f.read()
        self.send_response(200)
        self.send_header("Content-Type", "image/png")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def end_headers(self):
        # Keep static art reusable as pages are redrawn; API and HTML responses stay fresh.
        parsed = urlsplit(self.path)
        path = parsed.path.lower()
        if (path.startswith(("/ninja/img/", "/img/", "/__kanzashi__/i/")) or
                (path.startswith("/__hbas__/packages/") and ("/icon.png" in path or "/screen" in path))) and \
                path.endswith((".png", ".svg", ".jpg", ".jpeg", ".gif", ".webp", ".ico")):
            self.send_header("Cache-Control", "public, max-age=86400")
        elif path == "/archived-videos.json":
            self.send_header("Cache-Control", "public, max-age=3600")
        elif path.startswith("/ninja/") and path.endswith((".js", ".css")) and parse_qs(parsed.query).get("v"):
            # The page versions these URLs so an updated applet skips an old asset cache.
            self.send_header("Cache-Control", "public, max-age=86400")
        else:
            self.send_header("Cache-Control", "no-store, max-age=0")
        super().end_headers()

    def log_message(self, fmt, *args):
        line = "[%s] %s %s | UA: %s" % (
            datetime.now().strftime("%H:%M:%S"),
            self.client_address[0],
            fmt % args,
            self.headers.get("User-Agent", "-") if hasattr(self, "headers") and self.headers else "-",
        )
        print(line, flush=True)
        try:
            with open(LOG, "a", encoding="utf-8") as f:
                f.write(line + "\n")
        except OSError:
            pass


def main():
    port = int(sys.argv[1]) if len(sys.argv) > 1 else 80
    if len(sys.argv) > 2:
        write_text(CONSOLE_FILE, sys.argv[2])
    os.makedirs(MII_CACHE, exist_ok=True)
    httpd = ThreadingHTTPServer(("0.0.0.0", port), ShopHandler)
    print("=" * 60)
    print("eShop-U shop server")
    print("Serving: %s" % ROOT)
    print("Listening on port %d  (Ctrl+C to stop)" % port)
    print("Test from the PC: http://localhost:%d/ninja/wood_index.html" % port)
    print("Console: %s" % (read_text(CONSOLE_FILE) or "se detecta al abrir la eShop"))
    print("=" * 60, flush=True)
    threading.Thread(target=sync_loop, daemon=True).start()
    try:
        httpd.serve_forever()
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    main()
