#!/usr/bin/env python3
"""Static contract checks for the pinned, patched NUSspli headless extraction.

This is deliberately not a compiler or runtime test. It guards the exact
upstream seams the eShop-U adapter is being built around.
"""
from pathlib import Path
import re
import sys

ROOT = Path(__file__).resolve().parents[1]
NUS = ROOT / "third_party" / "NUSspli"

def read(path: str) -> str:
    p = NUS / path
    if not p.is_file():
        raise SystemExit(f"FAIL: missing upstream source: {path}")
    return p.read_text(encoding="utf-8", errors="replace")

def require(condition: bool, message: str) -> None:
    if not condition:
        raise SystemExit(f"FAIL: {message}")
    print(f"PASS: {message}")

titles_h = read("include/titles.h")
titles_c = read("src/titles.c")
pd = read("src/menu/predownloadMenu.c")
queue_h = read("include/queue.h")
queue_c = read("src/queue.c")
downloader = read("src/downloader.c")
installer = read("src/installer.c")
utils_h = read("include/utils.h")
utils_c = read("src/utils.c")
boot = read("src/menu/bootScreen.c")
local_server = (ROOT / "src" / "local_server.cpp").read_text(encoding="utf-8", errors="replace")

require("getTitleEntryByTid(uint64_t tid)" in titles_h and
        "const TitleEntry *getTitleEntryByTid(uint64_t tid)" in titles_c,
        "native title database lookup is exposed")
require("static bool pdFetchTmd()" in pd and
        "verifyTmd(pdTmd, pdRambuf->size) != TMD_STATE_GOOD" in pd,
        "online metadata path verifies the downloaded TMD")
require("pdTmd->tid != pdEntry->tid" in pd,
        "metadata title ID must match the requested title ID")
require("titleInfo->tmd = (TMD *)rambuf->buf;" in pd and
        "titleInfo->rambuf = rambuf;" in pd and
        "ret = addToQueue(titleInfo);" in pd,
        "queue item retains the TMD buffer owner")
require(re.search(r"if\s*\(ret\s*==\s*1\)\s*return true;", pd) is not None and
        "ret == 2 || ret == 3" in pd,
        "queue insertion and duplicate return codes have distinct ownership paths")
require("typedef struct" in queue_h and "int addToQueue(TitleData *data);" in queue_h,
        "native queue API accepts TitleData")
host_enqueue = read("src/host_enqueue.c")
require("bool nusspli_enqueue_host(" in host_enqueue and
        "downloadFile(url, tmdFile" in host_enqueue and
        "verifyTmd(tmd, rambuf->size)" in host_enqueue and
        "tmd->tid != entry->tid" in host_enqueue and
        "item->hostQueueId = hostQueueId;" in host_enqueue and
        "result == 1" in host_enqueue and "result == 2 || result == 3" in host_enqueue and
        "toUSB != ((installDevice & NUSDEV_USB) != 0)" in host_enqueue and
        "installDevice != getUSB()" in host_enqueue,
        "UI-independent storefront adapter verifies TMD, validates the selected install device, and preserves native queue ownership");
require("bool proccessQueue()" in queue_c and "downloadTitle(" in queue_c,
        "native queue worker uses the real downloader")
require("generateTik(" not in downloader and "generateTik(" not in installer,
        "synthetic ticket generation is absent from download/install sources")
require("setMcpHostCallbacks" in utils_h and "setMcpHostQueueId" in utils_h,
        "MCP installer exposes host progress/cancellation callback ABI")
require("setMcpHostCallbacks(hostProgress, hostCancelRequested, queueIsHeadless())" in queue_c and
        "setQueueProgressCallback" in queue_h and "setQueueCancelCallback" in queue_h,
        "queue progress/cancel registration is forwarded into the MCP installer")
require("mcpHostProgress(mcpHostQueueId, progress.sizeProgress, progress.sizeTotal)" in utils_c and
        "mcpHostCancel(mcpHostQueueId)" in utils_c and
        "MCP_InstallTitleAbort(mcpHandle)" in utils_c and
        "if(!mcpHostMode)" in utils_c and "setMcpHostQueueId(title->hostQueueId)" in queue_c and
        "setMcpHostQueueId(0)" in queue_c and "queueShowErrorFrame(" in installer and
        "if(!queueIsHeadless())" in installer and
        all("if(!queueIsHeadless())" in line for line in installer.splitlines() if "addToScreenLog(" in line),
        "MCP installer publishes real progress, polls cancellation, and suppresses standalone UI")
require("queueShouldContinue()" in queue_c and "queueShouldContinue()" in downloader,
        "host lifecycle cancellation hooks are present")
require("enableApd(" not in queue_c and queue_c.count("queueSetBusy(false)") >= 2,
        "native queue releases the host busy state on success and failure")
require("hostQueueId" in queue_h and "titleDownloaded" in queue_h and "titleTotal" in queue_h,
        "native queue carries storefront IDs and per-title byte totals")
require("setQueueProgressCallback" in queue_h and "queuePublishProgress" in queue_c,
        "native queue exposes a host-owned progress callback")
require("setQueueCancelCallback" in queue_h and "queueCancelRequested" in downloader and
        "if(!queueIsHeadless())" in downloader and "queueIsHeadless()" in queue_c and
        "queueShowErrorDialog" in downloader and "queueShowErrorFrame" in downloader and
        "static bool resetNetwork()" in downloader and "queueReportError(toScreen)" in downloader and
        "OSSleepTicks(OSMillisecondsToTicks(1000 / FRAMERATE))" in downloader and
        "setQueueLogCallback" in queue_h and "queueReportError" in queue_c and
        all("if(!queueIsHeadless())" in line for line in downloader.splitlines() if "addToScreenLog(" in line) and
        re.search(r"(?<!queue)showErrorDialog\(", downloader) is None and
        re.search(r"(?<!queue)showErrorFrame\(", downloader) is None,
        "headless downloader routes transfer cancellation and non-network errors away from standalone UI")
require("queueData.hostQueueId = title->hostQueueId" in queue_c and
        "queueData.titleTotal" in queue_c,
        "queue worker propagates ID and computes per-title transfer size")
require("queuePublishProgress(queueData->hostQueueId" in downloader and
        "queueData->titleDownloaded += dld" in downloader,
        "native downloader sampler publishes monotonic per-title byte progress")
require("engine_unavailable" in local_server and "#pragma weak eshop_nus_init" in local_server,
        "storefront download routes fail closed while the native engine is absent")
require("const char *title_name" in (ROOT / "src" / "eshop_nusspli.h").read_text(encoding="utf-8") and
        'qparam(q, "name", titleName, sizeof(titleName))' in local_server and
        "valid_title_name(titleName)" in local_server and
        "'&name=' + encodeURIComponent(it.name || '')" in (ROOT / "shop" / "ninja" / "js" / "eshop.js").read_text(encoding="utf-8"),
        "storefront passes a validated catalogue title name through the native enqueue ABI")
require("static bool parse_nus_queue_id(const char *text, uint32_t *out)" in local_server and
        local_server.count("!parse_nus_queue_id(value, &id)") == 2 and
        "if (value > (UINT32_MAX - digit) / 10) return false;" in local_server and
        "if (value == 0) return false;" in local_server,
        "NUSspli status, cancel, and retry reject malformed, zero, and overflowing queue IDs")
require("addToQueue(" not in local_server and "getTitleQueue(" not in local_server,
        "HTTP server never mutates or reads the upstream queue directly")
require("host.status_changed = nus_host_status;" in local_server and
        "host.progress_changed = nus_host_progress;" in local_server and
        "if (bounded > st->bytes_done) st->bytes_done = bounded;" in local_server and
        "st->state = ESHOP_NUS_DOWNLOADING;" in local_server and
        "nus_host_status_get(id, &st)" in local_server and "eshop_nus_get_status" not in local_server,
        "HTTP status reads mutex-protected host snapshots, not the native queue/worker")
require("nus_status_is_terminal" in local_server and
        "never evict a job that is still in progress" in local_server and
        "status snapshot full; preserving active jobs" in local_server,
        "status snapshot eviction preserves active jobs and recycles terminal history only")
require("s_nusReady = false;" in local_server and
        "__atomic_store_n(&s_nusInstance, 0, __ATOMIC_SEQ_CST);" in local_server and
        "memset(s_nusStatusUsed, 0, sizeof(s_nusStatusUsed));" in local_server and
        "s_nusStatusNextTerminal = 0;" in local_server,
        "applet close invalidates stale NUSspli instance and clears host snapshots")

boot_table_start = boot.find("static const BootStep bootSteps[]")
boot_table_end = boot.find("#define NUM_BOOT_STEPS", boot_table_start)
boot_table = boot[boot_table_start:boot_table_end]
steps = ["initCrypto", "runMcp", "sanityCheck", "initNotifications", "initDownloader", "initIOThread", "runConfig", "SWKBD_Init", "initQueue"]
positions = [boot_table.find(step) for step in steps]
require(boot_table_start >= 0 and boot_table_end > boot_table_start and
        all(pos >= 0 for pos in positions) and positions == sorted(positions),
        "standalone bootstrap dependency order is known and unchanged")
release = downloader[downloader.find("static void releaseSocketPool"):downloader.find("void deinitDownloader")]
require("socket_lib_finish()" in release and "socket_lib_init()" in release,
        "downloader owns a global socket-library reset that the host must coordinate")
reset_start = downloader.find("static bool resetNetwork()")
reset_deinit = downloader.find("deinitDownloader();", reset_start)
reset_guard = downloader.find("if(queueIsHeadless())", reset_start)
require(reset_start >= 0 and reset_guard >= 0 and reset_deinit > reset_guard and
        "return false;" in downloader[reset_guard:reset_deinit],
        "headless network recovery refuses process-wide socket reset until host coordination exists")

require("#include <menu/utils.h>" not in queue_c and "queuePrettyDir(title->folderName)" in queue_c and
        "static const char *queuePrettyDir(const char *dir)" in queue_c and
        "#include <stdio.h>" in queue_c,
        "queue core formats install paths without linking standalone menu helpers")

print("NUSspli source contract checks passed (static checks only; no build or device test).")
