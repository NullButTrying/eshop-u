"""
eShop-U - admin portal for the shop server (http://<PC>:<port>/admin).

- Users: everyone who opens the store (console IP, account, Mii name, visits). Block / unblock.
- Apps: add, edit and delete this store's own programs, with file and image upload.
- News: publish, edit and delete.
- Reviews: read and delete.
- Store: name and a notice shown when the store opens (e.g. maintenance).

Data:
  shop/catalog.json        apps, news, store name and notice (what the consoles read)
  shop_cache/users.json    users seen and blocked
  shop_cache/stats.json    downloads per file
  shop_cache/admin.json    admin password (PBKDF2 hash), never the password itself

The first time, the password can only be set from this PC (http://localhost:<port>/admin).
Requests to the API carry the session token in the X-Admin header (not a cookie), so another
page in the browser cannot act as the admin.
"""

import hashlib
import hmac
import json
import os
import re
import secrets
import threading
import time

BASE = os.path.normpath(os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
SHOP = os.path.join(BASE, "shop")
CATALOG = os.path.join(SHOP, "catalog.json")
CACHE = os.path.join(BASE, "shop_cache")
USERS = os.path.join(CACHE, "users.json")
STATS = os.path.join(CACHE, "stats.json")
ADMIN = os.path.join(CACHE, "admin.json")
REVIEWS = os.path.join(CACHE, "reviews.json")
ACCOUNTS = os.path.join(CACHE, "mii", "accounts.json")
PAGE = os.path.join(os.path.dirname(os.path.abspath(__file__)), "admin.html")

LOCAL = ("127.0.0.1", "::1")
MODE = "server"        # "server": a store's own portal; "global": the owner's global eShop-U site
SITE = ""              # global mode: the published address
ID_RE = re.compile(r"^[a-z0-9][a-z0-9-]{0,39}$")
FILE_RE = re.compile(r"^[A-Za-z0-9][A-Za-z0-9._-]{0,63}$")
DEST_EXT = {"apps": (".wuhb", ".rpx"), "plugins": (".wps",)}
IMG_EXT = (".png", ".jpg", ".jpeg", ".gif")
MAX_UPLOAD = 512 * 1024 * 1024
SESSION_TTL = 12 * 3600

lock = threading.RLock()
sessions = {}          # token -> expiry
fails = {}             # ip -> [count, first failure time]


# --------------------------------------------------------------------------- files
def read_json(path, default):
    try:
        with open(path, encoding="utf-8") as f:
            return json.load(f)
    except (OSError, ValueError):
        return default


def write_json(path, obj):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    tmp = path + ".tmp"
    with open(tmp, "w", encoding="utf-8") as f:
        json.dump(obj, f, ensure_ascii=False, indent=1)
    os.replace(tmp, path)


def catalog():
    c = read_json(CATALOG, {})
    c.setdefault("title", "eShop-U")
    c.setdefault("items", [])
    c.setdefault("news", [])
    c.setdefault("sections", [])
    return c


# --------------------------------------------------------------------------- users (called by the shop server)
def user_key(pid, user, ip):
    if pid:
        return "p:" + pid
    if user:
        return "u:" + user
    return "ip:" + ip


def seen(ip, pid, user, lang, ver):
    """A console opened the store. Returns the user's record (with 'banned')."""
    accounts = read_json(ACCOUNTS, {})
    name = ""
    if pid and pid in accounts:
        name = accounts[pid].get("mii") or accounts[pid].get("account") or ""
        user = user or accounts[pid].get("account", "")
    now = int(time.time())
    with lock:
        users = read_json(USERS, {})
        k = user_key(pid, user, ip)
        u = users.setdefault(k, {"first": now, "visits": 0, "banned": False})
        u.update({"pid": pid, "user": user, "ip": ip, "last": now, "lang": lang, "ver": ver})
        if name:
            u["name"] = name
        if now - u.get("last_visit", 0) > 600:      # one visit per 10 minutes
            u["visits"] = u.get("visits", 0) + 1
            u["last_visit"] = now
        # an address blocked by the admin blocks every account behind it
        if any(v.get("banned") and v.get("ban_ip") and v.get("ip") == ip for v in users.values()):
            u["banned"] = True
        write_json(USERS, users)
        return dict(u)


def is_banned(ip, pid="", user=""):
    users = read_json(USERS, {})
    for k in (user_key(pid, user, ip) if (pid or user) else None, "ip:" + ip):
        if k and users.get(k, {}).get("banned"):
            return True
    return any(v.get("banned") and v.get("ban_ip") and v.get("ip") == ip for v in users.values())


def count_download(path, ip):
    name = path.rsplit("/", 1)[-1].split("?", 1)[0]
    with lock:
        st = read_json(STATS, {})
        d = st.setdefault("downloads", {})
        d[name] = d.get(name, 0) + 1
        st.setdefault("log", []).insert(0, {"t": int(time.time()), "file": name, "ip": ip})
        st["log"] = st["log"][:200]
        write_json(STATS, st)


def store_notice():
    c = read_json(CATALOG, {})
    return c.get("notice", "")


# --------------------------------------------------------------------------- auth
def _hash(pw, salt):
    return hashlib.pbkdf2_hmac("sha256", pw.encode("utf-8"), bytes.fromhex(salt), 200000).hex()


def has_password():
    return bool(read_json(ADMIN, {}).get("hash"))


def set_password(pw):
    salt = secrets.token_hex(16)
    write_json(ADMIN, {"salt": salt, "hash": _hash(pw, salt)})
    sessions.clear()


def check_password(pw):
    a = read_json(ADMIN, {})
    if not a.get("hash"):
        return False
    return hmac.compare_digest(_hash(pw, a["salt"]), a["hash"])


def new_session():
    t = secrets.token_hex(24)
    sessions[t] = time.time() + SESSION_TTL
    return t


def valid(token):
    exp = sessions.get(token or "")
    if not exp or exp < time.time():
        sessions.pop(token or "", None)
        return False
    return True


# --------------------------------------------------------------------------- HTTP glue
def handle(h, method):
    """Called by the shop server for /admin and /admin/api/*. h is the request handler."""
    path = h.path.split("?", 1)[0]
    ip = h.client_address[0]
    if path in ("/admin", "/admin/"):
        with open(PAGE, "rb") as f:
            body = f.read()
        h.send_response(200)
        h.send_header("Content-Type", "text/html; charset=utf-8")
        h.send_header("Content-Length", str(len(body)))
        h.send_header("X-Frame-Options", "DENY")
        h.end_headers()
        h.wfile.write(body)
        return
    if not path.startswith("/admin/api/"):
        return send(h, {"ok": 0, "err": "not found"}, 404)
    what = path[len("/admin/api/"):]
    try:
        if what == "state":
            return send(h, {"ok": 1, "setup": not has_password(), "local": ip in LOCAL,
                            "logged": valid(h.headers.get("X-Admin")), "mode": MODE, "site": SITE})
        if method != "POST":
            return send(h, {"ok": 0, "err": "POST"}, 405)
        if what == "upload":
            if not valid(h.headers.get("X-Admin")):
                return send(h, {"ok": 0, "err": "login"}, 401)
            return upload(h)
        n = int(h.headers.get("Content-Length") or 0)
        if n > 1024 * 1024:
            return send(h, {"ok": 0, "err": "too big"}, 413)
        try:
            q = json.loads(h.rfile.read(n) or b"{}")
        except ValueError:
            return send(h, {"ok": 0, "err": "json"}, 400)
        if what == "setup":
            if has_password() or ip not in LOCAL:
                return send(h, {"ok": 0, "err": "The password can only be created from this PC (localhost)."}, 403)
            pw = str(q.get("password", ""))
            if len(pw) < 8:
                return send(h, {"ok": 0, "err": "At least 8 characters."}, 400)
            set_password(pw)
            return send(h, {"ok": 1, "token": new_session()})
        if what == "login":
            f = fails.get(ip, [0, time.time()])
            if f[0] >= 5 and time.time() - f[1] < 300:
                return send(h, {"ok": 0, "err": "Too many attempts. Wait 5 minutes."}, 429)
            if not check_password(str(q.get("password", ""))):
                fails[ip] = [f[0] + 1 if time.time() - f[1] < 300 else 1, f[1] if time.time() - f[1] < 300 else time.time()]
                return send(h, {"ok": 0, "err": "Incorrect password."}, 403)
            fails.pop(ip, None)
            return send(h, {"ok": 1, "token": new_session()})
        if not valid(h.headers.get("X-Admin")):
            return send(h, {"ok": 0, "err": "login"}, 401)
        fn = API.get(what)
        if not fn:
            return send(h, {"ok": 0, "err": "unknown"}, 404)
        with lock:
            return send(h, fn(q) or {"ok": 1})
    except ValueError as e:
        return send(h, {"ok": 0, "err": str(e)}, 400)


def send(h, obj, code=200):
    body = json.dumps(obj, ensure_ascii=False).encode("utf-8")
    h.send_response(code)
    h.send_header("Content-Type", "application/json; charset=utf-8")
    h.send_header("Content-Length", str(len(body)))
    h.end_headers()
    h.wfile.write(body)


def upload(h):
    """Raw body upload: /admin/api/upload?id=<item>&kind=file|icon|banner|shot&name=<file name>."""
    from urllib.parse import parse_qs, urlsplit
    q = {k: v[0] for k, v in parse_qs(urlsplit(h.path).query).items()}
    item, kind, name = q.get("id", ""), q.get("kind", ""), os.path.basename(q.get("name", ""))
    n = int(h.headers.get("Content-Length") or 0)
    if not ID_RE.match(item) or kind not in ("file", "icon", "banner", "shot") or not FILE_RE.match(name):
        return send(h, {"ok": 0, "err": "Invalid file name (use only letters, numbers, . _ -)."}, 400)
    if n <= 0 or n > MAX_UPLOAD:
        return send(h, {"ok": 0, "err": "Invalid file size."}, 413)
    ext = os.path.splitext(name)[1].lower()
    if kind == "file":
        if ext not in DEST_EXT["apps"] + DEST_EXT["plugins"]:
            return send(h, {"ok": 0, "err": "Only .wuhb, .rpx, or .wps files are allowed."}, 400)
        folder, url = os.path.join(SHOP, "files"), "/files/" + name
    else:
        if ext not in IMG_EXT:
            return send(h, {"ok": 0, "err": "Image must be PNG, JPG, or GIF."}, 400)
        folder, url = os.path.join(SHOP, "img", item), "/img/%s/%s" % (item, name)
    os.makedirs(folder, exist_ok=True)
    target = os.path.join(folder, name)
    sha, left = hashlib.sha256(), n
    with open(target + ".part", "wb") as f:
        while left > 0:
            chunk = h.rfile.read(min(65536, left))
            if not chunk:
                break
            f.write(chunk)
            sha.update(chunk)
            left -= len(chunk)
    if left:
        os.remove(target + ".part")
        return send(h, {"ok": 0, "err": "Upload incomplete."}, 400)
    os.replace(target + ".part", target)
    out = {"ok": 1, "url": url, "size": n}
    if kind == "file":
        out.update({"file": name, "sha256": sha.hexdigest(), "dest": "plugins" if ext == ".wps" else "apps"})
    return send(h, out)


# --------------------------------------------------------------------------- API
def api_overview(q):
    users = read_json(USERS, {})
    now = time.time()
    st = read_json(STATS, {})
    revs = read_json(REVIEWS, {})
    c = catalog()
    return {"ok": 1, "users": len(users), "today": sum(1 for u in users.values() if now - u.get("last", 0) < 86400),
            "banned": sum(1 for u in users.values() if u.get("banned")),
            "downloads": sum(st.get("downloads", {}).values()), "reviews": sum(len(v) for v in revs.values()),
            "apps": len(c["items"]), "news": len(c["news"]), "title": c["title"], "notice": c.get("notice", ""),
            "notice_color": c.get("notice_color", "#e05a00"),
            "notice_logo_scroll": bool(c.get("notice_logo_scroll", False)),
            "maintenance": bool(c.get("maintenance", False)),
            "maintenance_until": c.get("maintenance_until", 0),
            "log": st.get("log", [])[:30]}


def api_users(q):
    users = read_json(USERS, {})
    revs = read_json(REVIEWS, {})
    out = []
    for k, u in users.items():
        u = dict(u, key=k)
        u["reviews"] = sum(1 for r in revs.values() for rk in r if rk == k)
        out.append(u)
    out.sort(key=lambda u: u.get("last", 0), reverse=True)
    return {"ok": 1, "users": out}


def api_ban(q):
    users = read_json(USERS, {})
    u = users.get(str(q.get("key", "")))
    if not u:
        raise ValueError("User not found.")
    u["banned"] = bool(q.get("banned"))
    u["ban_ip"] = bool(q.get("banned") and q.get("ban_ip"))
    u["ban_reason"] = str(q.get("reason", ""))[:200] if u["banned"] else ""
    write_json(USERS, users)


def api_user_del(q):
    users = read_json(USERS, {})
    users.pop(str(q.get("key", "")), None)
    write_json(USERS, users)


def clean_item(q, old):
    it = dict(old)
    for k, lim in (("name", 80), ("publisher", 60), ("description", 4000), ("genre", 40), ("category", 40),
                   ("color", 9), ("price", 12), ("release", 20), ("version", 20), ("license", 80), ("url", 240)):
        if k in q:
            v = str(q[k]).strip()[:lim]
            if v:
                it[k] = v
            else:
                it.pop(k, None)
    if it.get("price") and not re.match(r"^\$?\d{1,4}(\.\d{2})?$", it["price"]):
        raise ValueError("Enter a price such as 2.99 or $2.99 (leave blank for free).")
    if it.get("price") and not it["price"].startswith("$"):
        it["price"] = "$" + it["price"]
    if it.get("color") and not re.match(r"^#[0-9a-fA-F]{6}$", it["color"]):
        raise ValueError("Enter a color such as #3a7bd5.")
    if it.get("url") and not re.match(r"^https?://", it["url"], re.I):
        raise ValueError("Website must start with http:// or https://.")
    if "icon_shape" in q:
        shape = str(q["icon_shape"])
        if shape not in ("square", "wide"):
            raise ValueError("Icon shape must be square or wide.")
        it["icon_shape"] = shape
    for k in ("icon", "banner"):
        if k in q:
            v = str(q[k])
            if v and not v.startswith("/img/"):
                raise ValueError("Upload images through the admin portal.")
            if v:
                it[k] = v
            else:
                it.pop(k, None)
    if "screens" in q:
        it["screens"] = [s for s in q["screens"] if isinstance(s, str) and s.startswith("/img/")][:8]
    d = q.get("download")
    if isinstance(d, dict) and d.get("file"):
        if not FILE_RE.match(d["file"]) or not os.path.exists(os.path.join(SHOP, "files", d["file"])):
            raise ValueError("Upload the app file first.")
        ext = os.path.splitext(d["file"])[1].lower()
        dest = "plugins" if ext == ".wps" else "apps"
        size = os.path.getsize(os.path.join(SHOP, "files", d["file"]))
        nd = {"url": "/files/" + d["file"], "file": d["file"], "dest": dest, "size": size,
              "sha256": str(d.get("sha256") or (old.get("download") or {}).get("sha256", ""))}
        if not re.match(r"^[0-9a-f]{64}$", nd["sha256"]):
            nd["sha256"] = hashlib.sha256(open(os.path.join(SHOP, "files", d["file"]), "rb").read()).hexdigest()
        if d.get("ver"):
            nd["ver"] = str(d["ver"])[:20]
        it["download"] = nd
        it["size"] = "%.1f MB" % (size / 1048576.0)
    return it


def api_items(q):
    c = catalog()
    return {"ok": 1, "items": c["items"], "stats": read_json(STATS, {}).get("downloads", {}),
            "categories": c.get("categories", []), "featured": c.get("featured", [])}


def api_item_save(q):
    c = catalog()
    iid = str(q.get("id", ""))
    if not ID_RE.match(iid):
        raise ValueError("ID must use lowercase letters, numbers, and hyphens (e.g. my-app).")
    old = next((i for i in c["items"] if i.get("id") == iid), None)
    if q.get("new") and old:
        raise ValueError("An app with that ID already exists.")
    it = clean_item(q, old or {"id": iid})
    if not it.get("name"):
        raise ValueError("Name is required.")
    if old:
        c["items"][c["items"].index(old)] = it
    else:
        import datetime
        it.setdefault("release", datetime.date.today().strftime("%d/%m/%Y"))
        c["items"].insert(0, it)
        sec = next((s for s in c["sections"] if s.get("title") == "Novedades"), None)
        if not sec:
            sec = {"title": "Novedades", "items": []}
            c["sections"].insert(0, sec)
        sec.setdefault("items", []).insert(0, iid)
    if "featured" in q:
        f = [x for x in c.get("featured", []) if x != iid]
        if q["featured"]:
            f.insert(0, iid)
        c["featured"] = f
    write_json(CATALOG, c)
    return {"ok": 1, "item": it}


def api_item_del(q):
    c = catalog()
    iid = str(q.get("id", ""))
    c["items"] = [i for i in c["items"] if i.get("id") != iid]
    for s in c["sections"]:
        s["items"] = [x for x in s.get("items", []) if x != iid]
    c["featured"] = [x for x in c.get("featured", []) if x != iid]
    write_json(CATALOG, c)


def api_news(q):
    return {"ok": 1, "news": catalog()["news"]}


def api_news_save(q):
    c = catalog()
    import datetime
    n = {"date": str(q.get("date") or datetime.date.today().strftime("%d/%m/%Y"))[:20],
         "title": str(q.get("title", "")).strip()[:120], "body": str(q.get("body", "")).strip()[:4000]}
    if not n["title"]:
        raise ValueError("Title is required.")
    i = q.get("index")
    if isinstance(i, int) and 0 <= i < len(c["news"]):
        old = c["news"][i]
        if old.get("title") == n["title"] and old.get("body") == n["body"] and old.get("i18n"):
            n["i18n"] = old["i18n"]   # unchanged text keeps its translations
        c["news"][i] = n
    else:
        c["news"].insert(0, n)
    write_json(CATALOG, c)


def api_news_del(q):
    c = catalog()
    i = q.get("index")
    if isinstance(i, int) and 0 <= i < len(c["news"]):
        c["news"].pop(i)
        write_json(CATALOG, c)


def api_reviews(q):
    revs = read_json(REVIEWS, {})
    names = {i.get("id"): i.get("name") for i in catalog()["items"]}
    out = []
    for item, rs in revs.items():
        for k, r in rs.items():
            out.append(dict(r, item=item, item_name=names.get(item, item), key=k))
    out.sort(key=lambda r: r.get("time", 0), reverse=True)
    return {"ok": 1, "reviews": out}


def api_review_del(q):
    revs = read_json(REVIEWS, {})
    item, key = str(q.get("item", "")), str(q.get("key", ""))
    if item in revs:
        revs[item].pop(key, None)
        if not revs[item]:
            revs.pop(item)
        write_json(REVIEWS, revs)


def api_store(q):
    c = catalog()
    if "title" in q:
        t = str(q["title"]).strip()[:40]
        if t:
            c["title"] = t
    if "notice" in q:
        t = str(q["notice"]).strip()[:500]
        if t:
            c["notice"] = t
        else:
            c.pop("notice", None)
    if MODE == "global":
        if "notice_color" in q:
            color = str(q["notice_color"]).strip()
            if not re.fullmatch(r"#[0-9a-fA-F]{6}", color):
                raise ValueError("Notice color must be a six-digit hex color.")
            c["notice_color"] = color.lower()
        if "notice_logo_scroll" in q:
            c["notice_logo_scroll"] = bool(q["notice_logo_scroll"])
        if "maintenance" in q:
            c["maintenance"] = bool(q["maintenance"])
        if "maintenance_until" in q:
            try:
                until = float(q["maintenance_until"] or 0)
            except (TypeError, ValueError):
                raise ValueError("Return time must be a valid date and time.")
            if until < 0 or until > 4102444800:
                raise ValueError("Return time is outside the supported range.")
            if until:
                c["maintenance_until"] = int(until)
            else:
                c.pop("maintenance_until", None)
    write_json(CATALOG, c)


def api_password(q):
    if not check_password(str(q.get("old", ""))):
        raise ValueError("Current password is incorrect.")
    if len(str(q.get("new", ""))) < 8:
        raise ValueError("At least 8 characters.")
    set_password(str(q["new"]))
    return {"ok": 1, "token": new_session()}


API = {"overview": api_overview, "users": api_users, "ban": api_ban, "user_del": api_user_del,
       "items": api_items, "item_save": api_item_save, "item_del": api_item_del,
       "news": api_news, "news_save": api_news_save, "news_del": api_news_del,
       "reviews": api_reviews, "review_del": api_review_del, "store": api_store, "password": api_password}
