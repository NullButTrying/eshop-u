#!/usr/bin/env python3
"""Remove the last queue-core dependency on NUSspli's standalone menu helpers."""
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
QUEUE = ROOT / "third_party" / "NUSspli" / "src" / "queue.c"

source = QUEUE.read_text(encoding="utf-8")
stdio_include = "#include <stdio.h>\n"
string_include = "#include <string.h>\n"
if source.count(string_include) != 1:
    raise SystemExit("FAIL: expected exactly one string.h include in queue.c")
source = source.replace(string_include, string_include + stdio_include, 1)

old_include = "#include <menu/utils.h>\n"
if source.count(old_include) != 1:
    raise SystemExit("FAIL: expected exactly one standalone menu-utils include in queue.c")
source = source.replace(old_include, "", 1)

anchor = """void queueSetBusy(bool busy)
{
    if(hostSetBusy != NULL)
        hostSetBusy(busy);
}
"""
helper = anchor + """
/* Keep the path label helper in the queue core; do not link the menu UI. */
static const char *queuePrettyDir(const char *dir)
{
    static char ret[FS_MAX_PATH];
    size_t prefix;

    if(strncmp(NUSDIR_USB1, dir, sizeof(NUSDIR_USB1) - 1) == 0)
        prefix = sizeof(NUSDIR_USB1) - 1;
    else if(strncmp(NUSDIR_USB2, dir, sizeof(NUSDIR_USB2) - 1) == 0)
        prefix = sizeof(NUSDIR_USB2) - 1;
    else if(strncmp(NUSDIR_SD, dir, sizeof(NUSDIR_SD) - 1) == 0)
        prefix = sizeof(NUSDIR_SD) - 1;
    else if(strncmp(NUSDIR_MLC, dir, sizeof(NUSDIR_MLC) - 1) == 0)
        prefix = sizeof(NUSDIR_MLC) - 1;
    else
        return dir;

    const char *device = prefix == sizeof(NUSDIR_USB1) - 1 ||
                         prefix == sizeof(NUSDIR_USB2) - 1 ? "USB:/" :
                         prefix == sizeof(NUSDIR_SD) - 1 ? "SD:/" : "NAND:/";
    snprintf(ret, sizeof(ret), "%s%s", device, dir + prefix);
    return ret;
}
"""
if source.count(anchor) != 1:
    raise SystemExit("FAIL: expected exactly one queue host callback helper anchor")
source = source.replace(anchor, helper, 1)
old_call = "prettyDir(title->folderName)"
if source.count(old_call) != 1:
    raise SystemExit("FAIL: expected exactly one prettyDir call in queue.c")
source = source.replace(old_call, "queuePrettyDir(title->folderName)", 1)
QUEUE.write_text(source, encoding="utf-8")
print("Applied headless queue path helper; queue.c no longer includes menu/utils.h.")
