#!/usr/bin/env python3
"""Build the separate archived-video catalog from a LarpShop source ZIP.

Only metadata and Wayback capture references are written; movie files are streamed
on demand by the local shop server and are never copied into this repository.
"""
import argparse
import json
import re
import zipfile

CDN = "https://kanzashi-movie-wup.cdn.nintendo.net/m/"
HASH_RE = re.compile(r"^[0-9a-f]{64}\.mp4$")


def read_json(zf, name):
    return json.loads(zf.read(name).decode("utf-8"))


def build(archive):
    prefix = "LarpShop-main/"
    with zipfile.ZipFile(archive) as zf:
        names = set(zf.namelist())
        index = read_json(zf, prefix + "site/data/US/en/index.json")
        genres_doc = read_json(zf, prefix + "site/data/US/en/genres.json")
        genres = {str(g["id"]): g["name"] for g in genres_doc["genres"]["genre"]}
        titles = {str(t["id"]): t for t in index.get("titles", [])}

        captures = {}
        for name in names:
            if not name.startswith(prefix + "data/wayback-videos/") or not name.endswith(".json"):
                continue
            for row in read_json(zf, name):
                if len(row) < 5 or row[3] != "200" or not row[0].startswith(CDN):
                    continue
                filename = row[0][len(CDN):]
                if HASH_RE.match(filename):
                    current = captures.get(filename)
                    if current is None or row[1] > current["timestamp"]:
                        captures[filename] = {"timestamp": row[1], "size": int(row[4])}

        movies = []
        movie_dir = prefix + "site/data/US/en/movies/"
        for name in names:
            if not name.startswith(movie_dir) or not name.endswith(".json"):
                continue
            movie_doc = read_json(zf, name)
            if not isinstance(movie_doc, dict):
                continue
            doc = movie_doc.get("movie") or {}
            files = doc.get("files", {}).get("file", [])
            streams = {}
            for file in files:
                if file.get("format") != "mp4":
                    continue
                path = str(file.get("movie_url", "")).rsplit("/", 1)[-1]
                if HASH_RE.match(path) and path in captures:
                    quality = "hq" if str(file.get("quality", "")).upper() == "HQ" else "lq"
                    streams[quality] = path
            if not streams:
                continue
            linked = titles.get(str((doc.get("title") or {}).get("id")), {})
            genre_ids = linked.get("genre_ids", [])
            movie_genres = [genres[str(g)] for g in genre_ids if str(g) in genres]
            for quality in ("hq", "lq"):
                if quality not in streams:
                    streams[quality] = streams.get("hq") or streams.get("lq")
            movies.append({
                "id": str(doc.get("id", "")),
                "name": doc.get("name") or "Archived video",
                "title": (doc.get("title") or {}).get("name") or linked.get("name") or "",
                "publisher": (linked.get("publisher") or {}).get("name", ""),
                "genres": movie_genres or ["Other"],
                "duration": max([int(f.get("play_time_sec") or 0) for f in files], default=0),
                "icon": doc.get("icon_url", ""),
                "banner": doc.get("banner_url", ""),
                "streams": streams,
            })
    movies.sort(key=lambda m: (m["genres"][0].lower(), m["name"].lower(), m["id"]))
    hashes = sorted({h for m in movies for h in m["streams"].values() if h})
    published_captures = {h: captures[h] for h in hashes}
    return ({"version": 1, "genres": sorted({g for m in movies for g in m["genres"]}, key=str.lower),
             "videos": movies, "captures": published_captures}, published_captures)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source_zip", help="Path to LarpShop-main.zip")
    parser.add_argument("--output", default="shop/archived-videos.json")
    parser.add_argument("--capture-output", default="server/archived_video_captures.json")
    args = parser.parse_args()
    result, captures = build(args.source_zip)
    with open(args.output, "w", encoding="utf-8", newline="\n") as f:
        json.dump(result, f, ensure_ascii=False, separators=(",", ":"))
        f.write("\n")
    with open(args.capture_output, "w", encoding="utf-8", newline="\n") as f:
        json.dump(captures, f, separators=(",", ":"))
        f.write("\n")
    print("Wrote %d video records and %d MP4 captures to %s" %
          (len(result["videos"]), len(captures), args.output))


if __name__ == "__main__":
    main()
