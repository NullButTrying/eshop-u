#!/bin/bash
# Build the eShop-U plugin with the devkitPro toolchain installed in WSL.
# Usage (from PowerShell):  wsl -d Ubuntu -- bash /mnt/e/Documentos/eshop-u/scripts/build-wsl.sh
set -e
source /etc/profile.d/devkitpro.sh
cd "$(dirname "$0")/.."
make clean >/dev/null
make
python3 scripts/update_plugin_update_static.py
ls -l eshop-u.wps
