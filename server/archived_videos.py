"""Retrying, memory-only Range streaming for archived eShop MP4s."""
import collections
import json
import os
import re
import threading
import time
import urllib.error
import urllib.request

ROOT = os.path.normpath(os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
CAPTURE_INDEX = os.path.join(ROOT, "server", "archived_video_captures.json")
NAME_RE = re.compile(r"^([0-9a-f]{64})\.mp4$")
CONTENT_RANGE_RE = re.compile(r"^bytes (\d+)-(\d+)/(\d+|\*)$")
CDN = "https://kanzashi-movie-wup.cdn.nintendo.net/m/"
CHUNK_SIZE = 1 << 20
CACHE_LIMIT = 32 << 20
_capture_cache = None
_chunk_cache = collections.OrderedDict()
_chunk_cache_size = 0
_cache_lock = threading.Lock()


def captures():
    global _capture_cache
    if _capture_cache is None:
        with open(CAPTURE_INDEX, encoding="utf-8") as f:
            _capture_cache = json.load(f)
    return _capture_cache


def _range(value, size):
    if not value:
        end = min(size - 1, CHUNK_SIZE - 1)
        return 0, end, end < size - 1
    m = re.match(r"^bytes=(\d*)-(\d*)$", value.strip())
    if not m:
        return None
    first, last = m.groups()
    if not first:
        length = int(last or 0)
        if length <= 0:
            return None
        start = max(0, size - min(length, CHUNK_SIZE))
        return start, size - 1, True
    start = int(first)
    if start >= size:
        return None
    requested_end = min(int(last), size - 1) if last else size - 1
    if requested_end < start:
        return None
    # Keep each response small; media clients will ask for the next range as needed.
    end = min(requested_end, start + CHUNK_SIZE - 1)
    return start, end, True


def _cached_chunk(filename, start):
    key = (filename, start)
    with _cache_lock:
        data = _chunk_cache.get(key)
        if data is not None:
            _chunk_cache.move_to_end(key)
        return data


def _store_chunk(filename, start, data):
    global _chunk_cache_size
    key = (filename, start)
    with _cache_lock:
        old = _chunk_cache.pop(key, None)
        if old is not None:
            _chunk_cache_size -= len(old)
        _chunk_cache[key] = data
        _chunk_cache_size += len(data)
        while _chunk_cache_size > CACHE_LIMIT and _chunk_cache:
            unused, removed = _chunk_cache.popitem(last=False)
            _chunk_cache_size -= len(removed)


def _fetch_chunk(filename, capture, start, size):
    cached = _cached_chunk(filename, start)
    if cached is not None:
        return cached
    end = min(size - 1, start + CHUNK_SIZE - 1)
    wanted = end - start + 1
    url = "https://web.archive.org/web/%sid_/%s%s" % (capture["timestamp"], CDN, filename)
    request = urllib.request.Request(url, headers={
        "Range": "bytes=%d-%d" % (start, end),
        "User-Agent": "eShop-U archived video player",
        "Accept-Encoding": "identity",
    })
    last_error = None
    for attempt in range(4):
        try:
            with urllib.request.urlopen(request, timeout=45) as response:
                status = getattr(response, "status", response.getcode())
                data = response.read(wanted + 1)
                if status == 200 and start != 0:
                    raise IOError("Wayback did not honor the seek range")
                if status not in (200, 206):
                    raise IOError("Wayback returned HTTP %s" % status)
                if status == 206:
                    header = response.headers.get("Content-Range", "")
                    parsed = CONTENT_RANGE_RE.match(header)
                    if parsed and (int(parsed.group(1)) != start or int(parsed.group(2)) < start):
                        raise IOError("Wayback returned a mismatched byte range")
                if len(data) < wanted:
                    raise IOError("Wayback closed the video range early")
                data = data[:wanted]
                _store_chunk(filename, start, data)
                return data
        except urllib.error.HTTPError as error:
            last_error = error
            if error.code not in (408, 425, 429, 500, 502, 503, 504):
                break
        except (OSError, urllib.error.URLError, TimeoutError) as error:
            last_error = error
        if attempt < 3:
            time.sleep((0.35, 0.8, 1.6)[attempt])
    raise IOError("archived video range failed after retries: %s" % last_error)


def serve(handler, name):
    """Serve a listed capture with byte-range support. Unknown hashes are rejected."""
    match = NAME_RE.fullmatch(name)
    if not match:
        return False
    filename = match.group(0)
    capture = captures().get(filename)
    if not capture:
        return False
    size = int(capture.get("size") or 0)
    if size <= 0:
        return False
    selected = _range(handler.headers.get("Range"), size)
    if selected is None:
        handler.send_response(416)
        handler.send_header("Content-Range", "bytes */%d" % size)
        handler.send_header("Accept-Ranges", "bytes")
        handler.end_headers()
        return True

    start, end, partial = selected
    if handler.command == "HEAD":
        handler.send_response(206 if partial else 200)
        handler.send_header("Content-Type", "video/mp4")
        handler.send_header("Accept-Ranges", "bytes")
        handler.send_header("Content-Length", str(end - start + 1))
        if partial:
            handler.send_header("Content-Range", "bytes %d-%d/%d" % (start, end, size))
        handler.end_headers()
        return True

    if not partial:
        # A non-Range client can still start playback from the first cached block.
        partial = True
    chunk_start = (start // CHUNK_SIZE) * CHUNK_SIZE
    chunk_end = min(size - 1, chunk_start + CHUNK_SIZE - 1)
    if end > chunk_end:
        end = chunk_end
    try:
        chunk = _fetch_chunk(filename, capture, chunk_start, size)
    except Exception as error:
        print("[video] %s bytes %d-%d: %s" % (filename, start, end, error), flush=True)
        handler.send_error(502, "Archived video range is temporarily unavailable; retry playback")
        return True

    offset = start - chunk_start
    body = chunk[offset:offset + end - start + 1]
    if len(body) != end - start + 1:
        handler.send_error(502, "Archived video range was incomplete; retry playback")
        return True
    handler.send_response(206)
    handler.send_header("Content-Type", "video/mp4")
    handler.send_header("Accept-Ranges", "bytes")
    handler.send_header("Content-Length", str(len(body)))
    handler.send_header("Content-Range", "bytes %d-%d/%d" % (start, end, size))
    handler.end_headers()
    try:
        handler.wfile.write(body)
    except (BrokenPipeError, ConnectionResetError, ConnectionAbortedError):
        pass
    return True
