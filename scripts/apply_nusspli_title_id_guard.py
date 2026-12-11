#!/usr/bin/env python3
"""Apply the requested-title-ID guard to the pinned NUSspli TMD fetch path."""
from pathlib import Path

path = Path("third_party/NUSspli/src/menu/predownloadMenu.c")
source = path.read_text(encoding="utf-8")
old = (
    "    pdTmd = (TMD *)pdRambuf->buf;\n"
    "    if(verifyTmd(pdTmd, pdRambuf->size) != TMD_STATE_GOOD)\n"
)
new = (
    "    pdTmd = (TMD *)pdRambuf->buf;\n"
    "    if(verifyTmd(pdTmd, pdRambuf->size) != TMD_STATE_GOOD ||\n"
    "       pdTmd->tid != pdEntry->tid)\n"
)
if source.count(old) != 1:
    raise SystemExit("FAIL: expected exactly one pinned TMD verification block")
path.write_text(source.replace(old, new), encoding="utf-8")
print("PASS: TMD must match the requested title ID")
