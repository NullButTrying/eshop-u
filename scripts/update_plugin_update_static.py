#!/usr/bin/env python3
"""Mirror the current plugin into the static default-store updater endpoint."""

import hashlib
import json
import re
from pathlib import Path


ROOT = Path(__file__).resolve().parent.parent
PLUGIN = ROOT / "eshop-u.wps"
SOURCE = ROOT / "src" / "main.cpp"
UPDATE_DIR = ROOT / "shop" / "__eshopu__" / "plugin-update"
MANIFEST = UPDATE_DIR / "index.html"
ASSET = UPDATE_DIR / "file"
ASSET_URL = "/__eshopu__/plugin-update/file"


def main():
    source = SOURCE.read_text(encoding="utf-8")
    version = re.search(r'WUPS_PLUGIN_VERSION\("(v?[0-9]+(?:\.[0-9]+){1,3})"\)', source)
    if not version:
        raise SystemExit("Could not read the plugin version from src/main.cpp")
    if not PLUGIN.is_file():
        raise SystemExit("Build the plugin first; eshop-u.wps is missing")

    binary = PLUGIN.read_bytes()
    digest = hashlib.sha256(binary).hexdigest()
    UPDATE_DIR.mkdir(parents=True, exist_ok=True)
    ASSET.write_bytes(binary)
    data = {
        "ok": 1,
        "version": version.group(1),
        "size": len(binary),
        "sha256": digest,
        "url": ASSET_URL,
    }
    MANIFEST.write_text(json.dumps(data, separators=(",", ":")) + "\n", encoding="utf-8")
    print("Static updater: %s (%d bytes, sha256 %s)" % (data["version"], len(binary), digest))


if __name__ == "__main__":
    main()
