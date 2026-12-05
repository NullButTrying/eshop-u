#!/usr/bin/env python3
"""Package the runnable PC storefront/server for the current plugin release."""

import re
import subprocess
import zipfile
from pathlib import Path


ROOT = Path(__file__).resolve().parent.parent
VERSION_SOURCE = ROOT / "src" / "main.cpp"
OUTPUT_DIR = ROOT / "dist"


def plugin_version():
    source = VERSION_SOURCE.read_text(encoding="utf-8")
    match = re.search(r'WUPS_PLUGIN_VERSION\("v?([0-9]+(?:\.[0-9]+){1,3})"\)', source)
    if not match:
        raise SystemExit("Could not read the plugin version from src/main.cpp")
    return match.group(1)


def package_paths():
    result = subprocess.run(
        ["git", "ls-files", "-co", "--exclude-standard"],
        cwd=ROOT,
        check=True,
        capture_output=True,
        text=True,
    )
    for line in result.stdout.splitlines():
        rel = Path(line.replace("\\", "/"))
        parts = rel.parts
        if not parts or parts[0] not in {"README.md", "CHANGELOG.md", "LICENSE", "docs", "server", "shop", "tools"}:
            continue
        if rel.as_posix() in {"server/global_admin.py", "docs/GLOBAL_ADMIN.md"}:
            continue
        if ".surge" in parts or "__pycache__" in parts or "shop_cache" in parts:
            continue
        if rel.suffix.lower() in {".pem", ".key", ".csr", ".srl", ".log", ".bak", ".tmp", ".part"}:
            continue
        if parts[:2] in (("shop", "files"), ("shop", "img")) and rel.name != ".gitkeep":
            continue
        path = ROOT / rel
        if path.is_file():
            yield rel, path


def main():
    version = plugin_version()
    OUTPUT_DIR.mkdir(exist_ok=True)
    output = OUTPUT_DIR / ("eshop-u-server-v" + version + ".zip")
    files = sorted(package_paths(), key=lambda item: item[0].as_posix().lower())
    root_name = "eshop-u-server-v" + version
    with zipfile.ZipFile(output, "w", compression=zipfile.ZIP_DEFLATED, compresslevel=6) as archive:
        for rel, path in files:
            archive.write(path, (Path(root_name) / rel).as_posix())
    print("Created %s (%d files, %d bytes)" % (output.relative_to(ROOT), len(files), output.stat().st_size))


if __name__ == "__main__":
    main()
