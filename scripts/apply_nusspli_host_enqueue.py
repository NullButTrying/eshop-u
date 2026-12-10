#!/usr/bin/env python3
"""Add a UI-independent storefront enqueue adapter to pinned NUSspli."""
# Build dependencies: the Wii U curl portlib is installed by the builder image.
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1] / "third_party" / "NUSspli"

header = r'''#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <file.h>
#include <titles.h>

#ifdef __cplusplus
extern "C"
{
#endif

/*
 * Called only by the single host engine worker. The caller must keep entry
 * and entry->name alive until the native queue has completed the job.
 */
bool nusspli_enqueue_host(const TitleEntry *entry, const char *titleVer,
                          const char *folderName, bool install,
                          NUSDEV downloadDevice, NUSDEV installDevice,
                          bool toUSB, bool keepFiles, uint32_t hostQueueId);

#ifdef __cplusplus
}
#endif
'''

source = r'''#include <host_enqueue.h>

#include <stdio.h>
#include <string.h>

#include <queue.h>
#include <utils.h>

#define NUSSPLI_DOWNLOAD_URL "http://ccs.cdn.wup.shop.nintendo.net/ccs/download/"

extern RAMBUF *allocRamBuf(void);
extern void freeRamBuf(RAMBUF *rambuf);
extern int downloadFile(const char *url, char *file, void *data, FileType type, bool resume, void *queueData, RAMBUF *rambuf);

#pragma GCC diagnostic ignored "-Wundef"
#include <coreinit/memdefaultheap.h>
#pragma GCC diagnostic pop

static bool validDevice(NUSDEV dev, bool forInstall)
{
    if(dev == NUSDEV_USB01 || dev == NUSDEV_USB02)
        return true;
    if(dev == NUSDEV_MLC)
        return true;
    return !forInstall && dev == NUSDEV_SD;
}

static bool validFolder(const char *folder)
{
    if(folder == NULL)
        return true;

    for(const unsigned char *p = (const unsigned char *)folder; *p; ++p)
        if(*p < 0x20 || *p > 0x7e || *p == '/' || *p == '\\' || *p == ':')
            return false;
    return true;
}

bool nusspli_enqueue_host(const TitleEntry *entry, const char *titleVer,
                          const char *folderName, bool install,
                          NUSDEV downloadDevice, NUSDEV installDevice,
                          bool toUSB, bool keepFiles, uint32_t hostQueueId)
{
    if(!queueIsHeadless() || entry == NULL || entry->name == NULL ||
       entry->tid == 0 || hostQueueId == 0 || !validDevice(downloadDevice, false) ||
       (install && (!validDevice(installDevice, true) ||
        toUSB != ((installDevice & NUSDEV_USB) != 0) ||
        (toUSB && installDevice != getUSB()))) || !validFolder(folderName))
        return false;

    size_t nameLen = strlen(entry->name);
    size_t versionLen = titleVer == NULL ? 0 : strlen(titleVer);
    size_t folderLen = folderName == NULL ? 0 : strlen(folderName);
    if(nameLen == 0 || nameLen >= 128 || versionLen > 5 ||
       folderLen >= sizeof(((TitleData *)0)->folderName))
        return false;

    for(size_t i = 0; i < versionLen; ++i)
        if(titleVer[i] < '0' || titleVer[i] > '9')
            return false;

    RAMBUF *rambuf = allocRamBuf();
    if(rambuf == NULL)
        return false;

    char tid[17];
    char url[256];
    char tmdFile[] = "title.tmd";
    hex(entry->tid, 16, tid);
    int written = snprintf(url, sizeof(url), "%s%s/tmd%s%s",
                           NUSSPLI_DOWNLOAD_URL, tid,
                           versionLen ? "." : "",
                           versionLen ? titleVer : "");
    if(written < 0 || (size_t)written >= sizeof(url))
    {
        freeRamBuf(rambuf);
        return false;
    }

    if(downloadFile(url, tmdFile, NULL,
                    (FileType)(FILE_TYPE_TMD | FILE_TYPE_TORAM),
                    false, NULL, rambuf) != 0)
    {
        freeRamBuf(rambuf);
        queueReportError("NUSspli could not retrieve the title metadata.");
        return false;
    }

    TMD *tmd = (TMD *)rambuf->buf;
    if(tmd == NULL || verifyTmd(tmd, rambuf->size) != TMD_STATE_GOOD ||
       tmd->tid != entry->tid)
    {
        freeRamBuf(rambuf);
        queueReportError("NUSspli rejected invalid or mismatched title metadata.");
        return false;
    }

    TitleData *item = (TitleData *)MEMAllocFromDefaultHeap(sizeof(TitleData));
    if(item == NULL)
    {
        freeRamBuf(rambuf);
        return false;
    }
    memset(item, 0, sizeof(*item));
    item->tmd = tmd;
    item->tmdSize = rambuf->size;
    item->rambuf = rambuf;
    item->operation = install ? OPERATION_DOWNLOAD_INSTALL : OPERATION_DOWNLOAD;
    item->entry = entry;
    if(versionLen)
        memcpy(item->titleVer, titleVer, versionLen);
    if(folderLen)
        memcpy(item->folderName, folderName, folderLen);
    item->dlDev = downloadDevice;
    item->toUSB = toUSB;
    item->keepFiles = keepFiles;
    item->hostQueueId = hostQueueId;

    int result = addToQueue(item);
    if(result == 1)
        return true; /* Native queue now owns item and rambuf. */

    MEMFreeToDefaultHeap(item);
    freeRamBuf(rambuf);
    if(result == 2 || result == 3)
        queueReportError("This title is already present in the NUSspli queue.");
    else
        queueReportError("NUSspli refused the title queue item.");
    return false;
}
'''

for path, content in (("include/host_enqueue.h", header), ("src/host_enqueue.c", source)):
    target = ROOT / path
    target.write_text(content, encoding="utf-8")
    print(f"PASS: wrote {path}")

# queue.h queue counters are fixed-width integers; Curl is only needed by downloader.c.
queue_header = ROOT / "include" / "queue.h"
qh = queue_header.read_text(encoding="utf-8")
if qh.count("#include <curl/curl.h>") != 1:
    raise SystemExit("FAIL: expected one curl include in queue.h")
qh = qh.replace("#include <curl/curl.h>", "#include <stdint.h>")
if qh.count("curl_off_t") != 4:
    raise SystemExit("FAIL: expected four Curl counter fields in queue.h")
qh = qh.replace("curl_off_t", "int64_t")
queue_header.write_text(qh, encoding="utf-8")
print("PASS: queue ABI no longer imports Curl headers")
print("UI-independent NUSspli storefront enqueue adapter installed.")
