#!/usr/bin/env python3
"""Expose a headless, verified-TMD enqueue entry point inside NUSspli's own predownload module."""
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1] / "third_party" / "NUSspli"

def once(path, old, new, label):
    p = ROOT / path
    s = p.read_text(encoding="utf-8")
    n = s.count(old)
    if n != 1:
        raise SystemExit(f"FAIL: {label}: expected one anchor, found {n}")
    p.write_text(s.replace(old, new, 1), encoding="utf-8")
    print(f"PASS: {label}")

def count(path, old, new, expected, label):
    p = ROOT / path
    s = p.read_text(encoding="utf-8")
    n = s.count(old)
    if n != expected:
        raise SystemExit(f"FAIL: {label}: expected {expected} anchors, found {n}")
    p.write_text(s.replace(old, new), encoding="utf-8")
    print(f"PASS: {label} ({n})")

once("src/menu/predownloadMenu.c",
     "static void *pdOverlay;",
     "static void *pdOverlay;\nstatic uint32_t pdHostQueueId;",
     "host queue ID is scoped to the predownload worker")
once("src/menu/predownloadMenu.c",
     "        titleInfo->entry = entry;\n",
     "        titleInfo->entry = entry;\n        titleInfo->hostQueueId = pdHostQueueId;\n",
     "native TitleData receives the storefront queue ID")
once("src/menu/predownloadMenu.c",
     """            addToScreenLog("\\"%s\\" is already queued", entry->name);""",
     """            if(!queueIsHeadless())
                addToScreenLog("\\"%s\\" is already queued", entry->name);""",
     "duplicate queue notices do not call standalone UI in host mode")
pd_path = ROOT / "src" / "menu" / "predownloadMenu.c"
pd_source = pd_path.read_text(encoding="utf-8")
fetch_start = pd_source.find("static bool pdFetchTmd()")
fetch_end = pd_source.find("// The pre-selection questions", fetch_start)
if fetch_start < 0 or fetch_end <= fetch_start:
    raise SystemExit("FAIL: could not isolate pdFetchTmd()")
fetch_body = pd_source[fetch_start:fetch_end]
if fetch_body.count("        saveConfig(false);") != 2:
    raise SystemExit("FAIL: expected two saveConfig calls inside pdFetchTmd()")
fetch_body = fetch_body.replace("        saveConfig(false);",
                                "        if(!queueIsHeadless()) saveConfig(false);")
pd_path.write_text(pd_source[:fetch_start] + fetch_body + pd_source[fetch_end:],
                   encoding="utf-8")
print("PASS: TMD failure path does not write standalone config in host mode (2)")
once("src/menu/predownloadMenu.c",
     """        showErrorFrame(localise("Invalid title.tmd file!"));""",
     """        if(queueIsHeadless())
            queueReportError("Invalid title.tmd file!");
        else
            showErrorFrame(localise("Invalid title.tmd file!"));""",
     "invalid TMD is reported without invoking standalone UI")

anchor = """    return true;
}

// The pre-selection questions stay overlays"""
host = """    return true;
}

/*
 * Called only by the single NUSspli engine worker. The caller owns the
 * TitleEntry and its name for the lifetime of the queued TitleData item.
 * This deliberately reuses pdFetchTmd(), including signature and title-ID
 * verification, before handing ownership to NUSspli's native queue.
 */
bool nusspli_enqueue_host(const TitleEntry *entry, const char *titleVer,
                          const char *folderName, bool install,
                          NUSDEV downloadDevice, NUSDEV installDevice,
                          bool toUSB, bool keepDownloadedFiles,
                          uint32_t hostQueueId)
{
    if(!queueIsHeadless() || entry == NULL || entry->name == NULL ||
       entry->tid == 0 || hostQueueId == 0 || pdRambuf != NULL)
        return false;

    size_t nameLen = strlen(entry->name);
    if(nameLen == 0 || nameLen >= 128)
        return false;

    if(downloadDevice != NUSDEV_USB01 && downloadDevice != NUSDEV_USB02 &&
       downloadDevice != NUSDEV_SD && downloadDevice != NUSDEV_MLC)
        return false;

    if(install && installDevice != NUSDEV_USB01 &&
       installDevice != NUSDEV_USB02 && installDevice != NUSDEV_MLC)
        return false;

    if(titleVer == NULL)
        titleVer = "";
    size_t versionLen = strlen(titleVer);
    if(versionLen > 5)
        return false;
    for(size_t i = 0; i < versionLen; ++i)
        if(titleVer[i] < '0' || titleVer[i] > '9')
            return false;

    if(folderName == NULL)
        folderName = "";
    size_t folderLen = strlen(folderName);
    if(folderLen >= sizeof(pdFolderName))
        return false;
    for(size_t i = 0; i < folderLen; ++i)
    {
        unsigned char ch = (unsigned char)folderName[i];
        if(ch < 0x20 || ch > 0x7e || ch == '/' || ch == '\\\\' || ch == ':')
            return false;
    }

    pdEntry = entry;
    memcpy(pdTitleVer, titleVer, versionLen + 1);
    memcpy(pdFolderName, folderName, folderLen + 1);
    pdRambuf = NULL;
    pdTmd = NULL;
    pdDls = 0;
    dlDev = downloadDevice;
    instDev = install ? installDevice : NUSDEV_NONE;
    operation = install ? OPERATION_DOWNLOAD_INSTALL : OPERATION_DOWNLOAD;
    keepFiles = keepDownloadedFiles;
    pdHostQueueId = hostQueueId;
    pdAutoAddToQueue = true;
    pdToQueue = true;
    pdMenuActive = false;
    pdInstalled = false;

    if(!pdFetchTmd())
    {
        pdHostQueueId = 0;
        return false;
    }

    if(!addToOpQueue(pdRambuf, pdEntry, pdTitleVer, pdFolderName))
    {
        freeRamBuf(pdRambuf);
        pdRambuf = NULL;
        pdHostQueueId = 0;
        return false;
    }

    /* addToOpQueue transfers or frees the RAM buffer on every success path. */
    pdRambuf = NULL;
    pdHostQueueId = 0;
    return true;
}

// The pre-selection questions stay overlays"""
once("src/menu/predownloadMenu.c", anchor, host,
     "headless storefront enqueue reuses verified native TMD and queue ownership")

once("include/menu/predownload.h",
     "    bool predownloadMenu(const TitleEntry *entry, NUSDEV forcedInstDev);",
     """    bool predownloadMenu(const TitleEntry *entry, NUSDEV forcedInstDev);
    bool nusspli_enqueue_host(const TitleEntry *entry, const char *titleVer,
                              const char *folderName, bool install,
                              NUSDEV downloadDevice, NUSDEV installDevice,
                              bool toUSB, bool keepDownloadedFiles,
                              uint32_t hostQueueId);""",
     "public host enqueue declaration")
print("NUSspli host enqueue adapter applied (source transformation only; engine still requires compilation and host bootstrap).")
