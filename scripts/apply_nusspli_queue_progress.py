#!/usr/bin/env python3
"""Apply a fail-closed host queue progress seam to pinned NUSspli sources."""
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
replace_once("include/queue.h",
"""        bool keepFiles;
    } TitleData;""",
"""        bool keepFiles;
        uint32_t hostQueueId;
    } TitleData;""", "TitleData carries storefront queue ID")
replace_once("include/queue.h",
"""        uint32_t eta;
    } QUEUE_DATA;""",
"""        uint32_t eta;
        uint32_t hostQueueId;
        curl_off_t titleDownloaded;
        curl_off_t titleTotal;
    } QUEUE_DATA;
    typedef void (*NUSspliProgressFn)(uint32_t queueId, uint64_t bytesDone, uint64_t bytesTotal);
    void setQueueProgressCallback(NUSspliProgressFn callback);
    void queuePublishProgress(uint32_t queueId, uint64_t bytesDone, uint64_t bytesTotal);""",
"queue progress callback ABI")
replace_once("src/queue.c",
"""static LIST *titleQueue;
static NUSspliShouldContinueFn hostShouldContinue;""",
"""static LIST *titleQueue;
static NUSspliProgressFn hostProgress;
static NUSspliShouldContinueFn hostShouldContinue;""",
"queue worker owns progress callback")
replace_once("src/queue.c",
"""void setQueueHostCallbacks(NUSspliShouldContinueFn shouldContinue, NUSspliSetBusyFn setBusy)
{""",
"""void setQueueProgressCallback(NUSspliProgressFn callback)
{
    hostProgress = callback;
    setMcpHostCallbacks(hostProgress, hostCancelRequested, queueIsHeadless());
}
void queuePublishProgress(uint32_t queueId, uint64_t bytesDone, uint64_t bytesTotal)
{
    if(hostProgress != NULL && queueId != 0)
        hostProgress(queueId, bytesDone, bytesTotal);
}
void setQueueHostCallbacks(NUSspliShouldContinueFn shouldContinue, NUSspliSetBusyFn setBusy)
{""",
"host progress callback implementation")
replace_once("src/queue.c",
"""        if(title->operation & OPERATION_DOWNLOAD)
        {
            queueData.current++;

            if(!downloadTitle""",
"""        if(title->operation & OPERATION_DOWNLOAD)
        {
            queueData.current++;
            queueData.hostQueueId = title->hostQueueId;
            queueData.titleDownloaded = 0;
            queueData.titleTotal = 0;
            for(uint16_t i = 0; i < title->tmd->num_contents; ++i)
            {
                queueData.titleTotal += title->tmd->contents[i].size;
                if(title->tmd->contents[i].type & TMD_CONTENT_TYPE_HASHED)
                    queueData.titleTotal += getH3size(title->tmd->contents[i].size);
            }
            if(!downloadTitle""",
"queue worker propagates ID and per-title totals")
replace_once("src/downloader.c",
"""            view.dlnow += fileSize;

            // A phase that took over starts its raw count at zero""",
"""            view.dlnow += fileSize;
            if(queueData != NULL)
                queuePublishProgress(queueData->hostQueueId,
                                     (uint64_t)(queueData->titleDownloaded + view.dlnow),
                                     (uint64_t)queueData->titleTotal);

            // A phase that took over starts its raw count at zero""",
"native transfer sampler publishes per-title progress")
replace_once("src/downloader.c",
"""        data->dlnow += dld;
        if(queueData != NULL)
            queueData->downloaded += dld;""",
"""        data->dlnow += dld;
        if(queueData != NULL)
        {
            queueData->downloaded += dld;
            queueData->titleDownloaded += dld;
        }""",
"completed files advance per-title progress baseline")

replace_once("include/queue.h",
"""    void queuePublishProgress(uint32_t queueId, uint64_t bytesDone, uint64_t bytesTotal);""",
"""    void queuePublishProgress(uint32_t queueId, uint64_t bytesDone, uint64_t bytesTotal);
    typedef bool (*NUSspliCancelRequestedFn)(uint32_t queueId);
    void setQueueCancelCallback(NUSspliCancelRequestedFn callback);
    bool queueCancelRequested(uint32_t queueId);
    bool queueIsHeadless();""",
"host cancellation and headless mode ABI")
replace_once("src/queue.c",
"""static NUSspliProgressFn hostProgress;
static NUSspliShouldContinueFn hostShouldContinue;""",
"""static NUSspliProgressFn hostProgress;
static NUSspliCancelRequestedFn hostCancelRequested;
static NUSspliShouldContinueFn hostShouldContinue;""",
"queue worker owns cancellation callback")
replace_once("src/queue.c",
"""void queuePublishProgress(uint32_t queueId, uint64_t bytesDone, uint64_t bytesTotal)
{
    if(hostProgress != NULL && queueId != 0)
        hostProgress(queueId, bytesDone, bytesTotal);
}""",
"""void queuePublishProgress(uint32_t queueId, uint64_t bytesDone, uint64_t bytesTotal)
{
    if(hostProgress != NULL && queueId != 0)
        hostProgress(queueId, bytesDone, bytesTotal);
}
void setQueueCancelCallback(NUSspliCancelRequestedFn callback)
{
    hostCancelRequested = callback;
    setMcpHostCallbacks(hostProgress, hostCancelRequested, queueIsHeadless());
}
bool queueCancelRequested(uint32_t queueId)
{
    return queueId != 0 && hostCancelRequested != NULL && hostCancelRequested(queueId);
}
bool queueIsHeadless()
{
    return hostShouldContinue != NULL;
}""",
"native queue exposes host cancellation and headless mode")
replace_once("src/queue.c",
"""    hostShouldContinue = shouldContinue;
    hostSetBusy = setBusy;
}""",
"""    hostShouldContinue = shouldContinue;
    hostSetBusy = setBusy;
    setMcpHostCallbacks(hostProgress, hostCancelRequested, queueIsHeadless());
}""",
"queue lifecycle setup configures MCP headless callbacks")
replace_once("src/downloader.c",
"""        uiPump(drawDownloadProgressFrame, &view);

        if(cancelOverlay == NULL)
        {""",
"""        if(queueCancelRequested(queueData != NULL ? queueData->hostQueueId : 0))
        {
            userCancelled = true;
            cdata.error = CURLE_ABORTED_BY_CALLBACK;
            break;
        }

        if(!queueIsHeadless())
        {
            uiPump(drawDownloadProgressFrame, &view);

            if(cancelOverlay == NULL)
            {""",
"headless downloader polls host cancellation instead of rendering")
replace_once("src/downloader.c",
"""            if(vpad.trigger & VPAD_BUTTON_B)
                closeCancelOverlay();
        }
    }

    stopThread(dlThread, (int *)&ret);""",
"""            if(vpad.trigger & VPAD_BUTTON_B)
                closeCancelOverlay();
            }
        }
    }

    stopThread(dlThread, (int *)&ret);""",
"standalone cancel overlay remains scoped to standalone mode")
replace_once("src/downloader.c",
"""    if(cancelOverlay != NULL)
        closeCancelOverlay();

    debugPrintf("curl_easy_perform() returned: %d", ret);""",
"""    if(cancelOverlay != NULL && !queueIsHeadless())
        closeCancelOverlay();

    debugPrintf("curl_easy_perform() returned: %d", ret);""",
"headless downloader does not touch standalone overlays")

print("NUSspli progress, cancellation, headless error, and network recovery seams applied (source transformation only; no Wii U build).")

replace_once("include/queue.h",
"""    bool queueIsHeadless();""",
"""    bool queueIsHeadless();
    typedef void (*NUSspliLogFn)(int level, const char *message);
    void setQueueLogCallback(NUSspliLogFn callback);
    void queueReportError(const char *message);
    int queueShowErrorDialog(const char *message, int options);
    void queueShowErrorFrame(const char *message);""",
"headless error reporting ABI")
replace_once("src/queue.c",
"""static NUSspliCancelRequestedFn hostCancelRequested;
static NUSspliShouldContinueFn hostShouldContinue;""",
"""static NUSspliCancelRequestedFn hostCancelRequested;
static NUSspliLogFn hostLog;
static NUSspliShouldContinueFn hostShouldContinue;""",
"queue worker owns host log callback")
replace_once("src/queue.c",
"""bool queueIsHeadless()
{
    return hostShouldContinue != NULL;
}""",
"""bool queueIsHeadless()
{
    return hostShouldContinue != NULL;
}
void setQueueLogCallback(NUSspliLogFn callback)
{
    hostLog = callback;
}
void queueReportError(const char *message)
{
    if(hostLog != NULL && message != NULL)
        hostLog(3, message);
}
int queueShowErrorDialog(const char *message, int options)
{
    if(queueIsHeadless())
    {
        queueReportError(message);
        return 0;
    }
    return showErrorDialog(message, options);
}
void queueShowErrorFrame(const char *message)
{
    if(queueIsHeadless())
        queueReportError(message);
    else
        showErrorFrame(message);
}""",
"headless error UI is redirected to host logging")

lines = (ROOT / "src/downloader.c").read_text(encoding="utf-8").splitlines()
count = 0
for i, line in enumerate(lines):
    stripped = line.lstrip()
    if stripped.startswith("addToScreenLog("):
        indent = line[:len(line) - len(stripped)]
        lines[i] = indent + "if(!queueIsHeadless()) " + stripped
        count += 1
if count < 8:
    raise SystemExit(f"expected multiple addToScreenLog calls, got {count}")
(ROOT / "src/downloader.c").write_text("\n".join(lines) + "\n", encoding="utf-8")

replace_once("src/downloader.c",
"""                if(!rambuf)
                    checkForQueueErrors();""",
"""                if(!rambuf && !queueIsHeadless())
                    checkForQueueErrors();""",
"standalone queue error overlay is skipped in headless mode")

def replace_all(path, old, new, expected, label):
    p = ROOT / path
    s = p.read_text(encoding="utf-8")
    n = s.count(old)
    if n != expected:
        raise SystemExit(f"FAIL: {label}: expected {expected} anchors, found {n}")
    p.write_text(s.replace(old, new), encoding="utf-8")
    print(f"PASS: {label} ({n})")

replace_all("src/downloader.c",
"""if(showErrorDialog(toScreen, B_RETURN | Y_RETRY) & Y_RETRY)""",
"""if(queueShowErrorDialog(toScreen, B_RETURN | Y_RETRY) & Y_RETRY)""",
2, "HTTP error dialogs are host-reported in headless mode")
replace_all("src/downloader.c",
"""showErrorFrame(translateFSErr(err));""",
"""queueShowErrorFrame(translateFSErr(err));""",
2, "filesystem error frames are host-reported in headless mode")
replace_once("src/downloader.c",
"""showErrorFrame("Can't save title.tmd file!");""",
"""queueShowErrorFrame("Can't save title.tmd file!");""",
"TMD write error is host-reported in headless mode")
replace_once("src/downloader.c",
"""showErrorFrame("Can't save title.tik file!");""",
"""queueShowErrorFrame("Can't save title.tik file!");""",
"ticket write error is host-reported in headless mode")

replace_once("src/downloader.c",
"""static void resetNetwork()""",
"""static bool resetNetwork()""",
"network reset reports success to the queue worker")
replace_once("src/downloader.c",
"""    void *ovl = uiShowOverlay(localise("Preparing. This might take some time. Please be patient."));""",
"""    if(queueIsHeadless())
    {
        queueReportError("Automatic network recovery is disabled until the host can safely coordinate the shared socket library.");
        return false;
    }

    void *ovl = uiShowOverlay(localise("Preparing. This might take some time. Please be patient."));""",
"headless network recovery fails closed until shared socket ownership is coordinated")
replace_once("src/downloader.c",
"""    void *ovl = uiShowOverlay(localise("Preparing. This might take some time. Please be patient."));""",
"""    void *ovl = queueIsHeadless() ? NULL : uiShowOverlay(localise("Preparing. This might take some time. Please be patient."));""",
"network recovery overlay is optional in host mode")
replace_all("src/downloader.c",
"""            uiPresentFrame();""",
"""            if(queueIsHeadless())
                OSSleepTicks(OSMillisecondsToTicks(1000 / FRAMERATE));
            else
                uiPresentFrame();""",
2, "network recovery waits without standalone UI in host mode")
replace_once("src/downloader.c",
"""        if(!closed && queueShouldContinue())
        {
            if(ovl)""",
"""        if(!closed && queueShouldContinue())
        {
            if(queueIsHeadless())
            {
                queueReportError("NUSspli could not close the network connection during recovery.");
                return false;
            }
            if(ovl)""",
"headless network-close failure is reported without UI")
replace_once("src/downloader.c",
"""                    if(ovl)
                        uiHideOverlay(ovl);

                    return;""",
"""                    if(ovl)
                        uiHideOverlay(ovl);

                    return true;""",
"network recovery returns success after reconnect")
replace_once("src/downloader.c",
"""    if(showNetworkError(localise("Error connecting to network!")))""",
"""    if(queueIsHeadless())
    {
        queueReportError("NUSspli could not reconnect to the network.");
        return false;
    }

    if(showNetworkError(localise("Error connecting to network!")))""",
"headless network-connect failure is reported without UI")
replace_once("src/downloader.c",
"""exitApp:
    if(queueShouldContinue())
        exitToHome(false);
}""",
"""exitApp:
    if(queueShouldContinue())
    {
        if(queueIsHeadless())
            queueReportError("NUSspli network recovery was interrupted.");
        else
            exitToHome(false);
    }
    return false;
}""",
"headless network recovery never exits the host applet")
replace_once("src/downloader.c",
"""        if(showNetworkError(toScreen))
        {
            resetNetwork();
            flushIOQueue(); // We flush here so the last file is completely on disc and closed before we retry.
            goto retry;
        }

        resetNetwork();
        return 1;""",
"""        if(queueIsHeadless())
        {
            queueReportError(toScreen);
            if(resetNetwork())
            {
                flushIOQueue();
                goto retry;
            }
            return 1;
        }

        if(showNetworkError(toScreen))
        {
            if(resetNetwork())
            {
                flushIOQueue(); // We flush here so the last file is completely on disc and closed before we retry.
                goto retry;
            }
            return 1;
        }

        resetNetwork();
        return 1;""",
"headless transfer errors use bounded host network recovery instead of UI prompts")
