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
print("NUSspli progress seam applied (source transformation only; no Wii U build).")
