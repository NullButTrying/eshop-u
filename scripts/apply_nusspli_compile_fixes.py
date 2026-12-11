#!/usr/bin/env python3
"""Compile fixes for the adapted NUSspli sources (found by the first CI report).

Strict, single-match transformations: each pattern must occur exactly once or
the script fails, so an upstream change cannot be silently mis-patched.
Run after the other apply_nusspli_*.py scripts.
"""
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1] / "third_party" / "NUSspli"


def edit(rel, pairs):
    path = ROOT / rel
    text = path.read_text(encoding="utf-8")
    for old, new, label in pairs:
        if text.count(old) != 1:
            raise SystemExit(f"FAIL: {rel}: expected exactly one match for {label}, found {text.count(old)}")
        text = text.replace(old, new)
        print(f"PASS: {rel}: {label}")
    path.write_text(text, encoding="utf-8")


edit("src/downloader.c", [
    # resetNetwork() returns bool; these two early exits returned void.
    ("                if(!queueShouldContinue())\n                    return;\n\n                ovl = uiShowOverlay",
     "                if(!queueShouldContinue())\n                    return false;\n\n                ovl = uiShowOverlay",
     "resetNetwork close-retry exit returns false"),
    ("        if(!queueShouldContinue())\n            return;\n\n        ovl = uiShowOverlay",
     "        if(!queueShouldContinue())\n            return false;\n\n        ovl = uiShowOverlay",
     "resetNetwork connect-retry exit returns false"),
    # exitToHome() is used on the standalone path only; declare it.
    ("#include <queue.h>\n", "#include <queue.h>\n#include <state.h>\n", "declare exitToHome via state.h"),
])

edit("src/queue.c", [
    # The standalone branches still call these; menu/utils.h was dropped from
    # this file, so declare them. The host build satisfies them with shims.
    ("#include <utils.h>\n",
     "#include <utils.h>\n\nint showErrorDialog(const char *text, int option);\nvoid showErrorFrame(const char *text);\n",
     "declare standalone error helpers"),
])
print("NUSspli compile fixes applied.")
