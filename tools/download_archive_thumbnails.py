#!/usr/bin/env python3
"""Download the archived video catalog's public cover JPEGs for same-origin serving."""
import concurrent.futures
import json
import os
import re
import ssl
import sys
import threading
import time
import urllib.error
import urllib.request

ROOT = os.path.normpath(os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
CATALOG = os.path.join(ROOT, "shop", "archived-videos.json")
OUT = os.path.join(ROOT, "shop", "archive-thumbs")
CDN = "https://kanzashi-wup.cdn.nintendo.net/i/"
URL_RE = re.compile(r"^https://kanzashi-wup\.cdn\.nintendo\.net/i/([0-9a-f]{64}\.jpg)$", re.I)
MAX_IMAGE_SIZE = 8 << 20
THREADS = 8
_tls = threading.local()


def tls_context():
    if not hasattr(_tls, "context"):
        # This legacy Nintendo CDN serves an incomplete CA chain. The requested path
        # is constrained to the fixed Nintendo host and SHA-256-named JPEGs, and the
        # response is checked for the JPEG signature before it is written.
        _tls.context = ssl._create_unverified_context()
    return _tls.context


def image_names():
    with open(CATALOG, encoding="utf-8") as f:
        catalog = json.load(f)
    names = set()
    for video in catalog.get("videos", []):
        for key in ("icon", "banner"):
            match = URL_RE.fullmatch(video.get(key, ""))
            if match:
                names.add(match.group(1).lower())
    return sorted(names)


def valid_jpeg(path):
    try:
        if os.path.getsize(path) < 4 or os.path.getsize(path) > MAX_IMAGE_SIZE:
            return False
        with open(path, "rb") as f:
            return f.read(3) == b"\xff\xd8\xff"
    except OSError:
        return False


def download(name):
    os.makedirs(OUT, exist_ok=True)
    path = os.path.join(OUT, name)
    if valid_jpeg(path):
        return name, "cached"

    request = urllib.request.Request(CDN + name, headers={
        "User-Agent": "eShop-U archived video thumbnail catalog",
        "Accept": "image/jpeg",
        "Accept-Encoding": "identity",
    })
    last_error = None
    for attempt in range(6):
        try:
            with urllib.request.urlopen(request, timeout=30, context=tls_context()) as response:
                if response.status != 200 or response.headers.get_content_type() != "image/jpeg":
                    raise ValueError("unexpected CDN response %s %s" %
                                     (response.status, response.headers.get_content_type()))
                data = response.read(MAX_IMAGE_SIZE + 1)
            if len(data) < 4 or len(data) > MAX_IMAGE_SIZE or data[:3] != b"\xff\xd8\xff":
                raise ValueError("response is not a valid JPEG")
            temp = path + ".part"
            with open(temp, "wb") as f:
                f.write(data)
            os.replace(temp, path)
            return name, "downloaded"
        except (OSError, urllib.error.URLError, TimeoutError, ValueError) as error:
            last_error = error
            if attempt < 5:
                time.sleep((0.5, 1, 2, 4, 8)[attempt])
    return name, "failed: %s" % last_error


def main():
    names = image_names()
    counts = {"cached": 0, "downloaded": 0, "failed": 0}
    failures = []
    with concurrent.futures.ThreadPoolExecutor(max_workers=THREADS) as pool:
        futures = [pool.submit(download, name) for name in names]
        for index, future in enumerate(concurrent.futures.as_completed(futures), 1):
            name, status = future.result()
            if status.startswith("failed:"):
                counts["failed"] += 1
                failures.append((name, status))
            else:
                counts[status] += 1
            if index % 200 == 0 or index == len(futures):
                print("%d/%d covers: %d downloaded, %d cached, %d failed" %
                      (index, len(futures), counts["downloaded"], counts["cached"], counts["failed"]),
                      flush=True)

    if failures:
        for name, error in failures[:25]:
            print(name, error, file=sys.stderr)
    print("Output: %s (%d unique JPEGs)" % (OUT, counts["downloaded"] + counts["cached"]))
    return 1 if failures else 0


if __name__ == "__main__":
    raise SystemExit(main())
