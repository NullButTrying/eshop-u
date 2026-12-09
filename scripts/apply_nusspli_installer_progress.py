#!/usr/bin/env python3
"""Apply a fail-closed MCP installer progress/cancellation seam."""
from pathlib import Path
ROOT = Path(__file__).resolve().parents[1] / "third_party" / "NUSspli"

def replace_once(path, old, new, label):
    p = ROOT / path
    s = p.read_text(encoding="utf-8")
    n = s.count(old)
    if n != 1:
        raise SystemExit(f"FAIL: {label}: expected one anchor, found {n}")
    p.write_text(s.replace(old, new, 1), encoding="utf-8")
    print(f"PASS: {label}")

def replace_count(path, old, new, expected, label):
    p = ROOT / path
    s = p.read_text(encoding="utf-8")
    n = s.count(old)
    if n != expected:
        raise SystemExit(f"FAIL: {label}: expected {expected} anchors, found {n}")
    p.write_text(s.replace(old, new), encoding="utf-8")
    print(f"PASS: {label} ({n})")

replace_once("include/utils.h",
"""    } McpData;

    extern int mcpHandle;""",
"""    } McpData;
    typedef void (*NUSspliMcpProgressFn)(uint32_t queueId, uint64_t bytesDone, uint64_t bytesTotal);
    typedef bool (*NUSspliMcpCancelFn)(uint32_t queueId);
    void setMcpHostCallbacks(NUSspliMcpProgressFn progress, NUSspliMcpCancelFn cancel, bool headless);
    void setMcpHostQueueId(uint32_t queueId);

    extern int mcpHandle;""",
"MCP host callback ABI")
replace_once("src/utils.c",
"""static void mcpCallback(MCPError err, void *rawData)
{""",
"""static NUSspliMcpProgressFn mcpHostProgress;
static NUSspliMcpCancelFn mcpHostCancel;
static uint32_t mcpHostQueueId;
static bool mcpHostMode;

void setMcpHostCallbacks(NUSspliMcpProgressFn progress, NUSspliMcpCancelFn cancel, bool headless)
{
    mcpHostProgress = progress;
    mcpHostCancel = cancel;
    mcpHostMode = headless;
}

void setMcpHostQueueId(uint32_t queueId)
{
    mcpHostQueueId = queueId;
}

static void mcpCallback(MCPError err, void *rawData)
{""",
"MCP host callback implementation")
replace_once("src/utils.c",
"""    while(data->processing)
    {
        err = MCP_InstallGetProgress(mcpHandle, &progress);""",
"""    while(data->processing)
    {
        if(mcpHostMode && mcpHostQueueId != 0 && mcpHostCancel != NULL &&
           mcpHostCancel(mcpHostQueueId) && data->err != CUSTOM_MCP_ERROR_CANCELLED)
        {
            MCP_InstallTitleAbort(mcpHandle);
            data->err = CUSTOM_MCP_ERROR_CANCELLED;
        }

        err = MCP_InstallGetProgress(mcpHandle, &progress);
        if(mcpHostProgress != NULL && mcpHostQueueId != 0 &&
           progress.inProgress == 1 && progress.sizeTotal != 0)
            mcpHostProgress(mcpHostQueueId, progress.sizeProgress, progress.sizeTotal);""",
"MCP polling loop reports native progress and polls host cancellation")
replace_count("src/utils.c",
"""                uiPump(drawMcpProgressFrame, &view);""",
"""                if(!mcpHostMode)
                    uiPump(drawMcpProgressFrame, &view);""",
1, "MCP progress frame is skipped in host mode")
replace_count("src/utils.c",
"""                uiPump(NULL, NULL);""",
"""                if(!mcpHostMode)
                    uiPump(NULL, NULL);""",
1, "MCP idle frames are skipped in host mode")
replace_once("src/utils.c",
"""        if(inst)
        {""",
"""        if(inst && !mcpHostMode)
        {""",
"standalone MCP cancel overlay is disabled in host mode")
replace_once("src/installer.c",
"""#include <installer.h>""",
"""#include <installer.h>
#include <queue.h>""",
"installer routes host errors through the headless queue logger")
replace_once("src/installer.c",
"""    showStatusFrame(toScreen, localise("Preparing. This might take some time. Please be patient."), true, 2);""",
"""    if(!queueIsHeadless())
        showStatusFrame(toScreen, localise("Preparing. This might take some time. Please be patient."), true, 2);""",
"installer preparation screen is skipped in host mode")
replace_count("src/installer.c",
"""showErrorFrame(""",
"""queueShowErrorFrame(""",
5, "installer errors are routed to host logging")
lines = (ROOT / "src/installer.c").read_text(encoding="utf-8").splitlines()
count = 0
for i, line in enumerate(lines):
    stripped = line.lstrip()
    if stripped.startswith("addToScreenLog("):
        indent = line[:len(line) - len(stripped)]
        lines[i] = indent + "if(!queueIsHeadless()) " + stripped
        count += 1
if count != 6:
    raise SystemExit(f"FAIL: installer screen-log guard: expected 6 calls, found {count}")
(ROOT / "src/installer.c").write_text("\n".join(lines) + "\n", encoding="utf-8")
print("PASS: installer screen logging is skipped in host mode")
replace_once("src/queue.c",
"""#include <queue.h>""",
"""#include <queue.h>
#include <utils.h>""",
"queue worker imports MCP host context")
replace_once("src/queue.c",
"""            bool hasDeps = title->tmd != NULL && (isDLC(title->tmd->tid) || isUpdate(title->tmd->tid));
            if(!install(title->entry == NULL ? prettyDir(title->folderName) : title->entry->name, hasDeps, title->dlDev, title->folderName, title->toUSB, title->keepFiles, title->tmd))
                goto exitApd;""",
"""            bool hasDeps = title->tmd != NULL && (isDLC(title->tmd->tid) || isUpdate(title->tmd->tid));
            setMcpHostQueueId(title->hostQueueId);
            bool installed = install(title->entry == NULL ? prettyDir(title->folderName) : title->entry->name, hasDeps, title->dlDev, title->folderName, title->toUSB, title->keepFiles, title->tmd);
            setMcpHostQueueId(0);
            if(!installed)
                goto exitApd;""",
"queue worker scopes MCP callbacks to the active storefront job")
print("NUSspli MCP installer progress/cancellation seam applied (source transformation only; no Wii U build).")
