# NUSspli headless adapter design

Target: NUSspli `80be5b85983d52655b6e2a1a67beb39fa38f5229` (v1.159).

This is the next implementation design for making the NUSspli pipeline a
backend to eShop-U's existing storefront. It is not an implementation and
must not be treated as evidence that downloads work.

## Downloader boundary

The current downloader has three distinct host-facing concerns:

- **Transfer telemetry:** the libcurl progress callback already receives
  current and total byte counts. Publish a compact snapshot (phase, current
  bytes, total bytes, file index/count, last error) under a lock; do not call
  browser/UI code from the transfer thread.
- **Cancellation:** replace standalone `AppRunning()` and VPAD-overlay
  decisions with a host cancellation callback. The callback must be safe from
  downloader worker threads and must not block on the HTTP server thread.
- **Retry and network recovery:** replace `showNetworkError()` and
  `showErrorDialog()` decisions with a host policy callback returning an
  explicit action (retry, skip only where upstream semantics allow it, or
  abort). The host can expose retry through the existing storefront queue API.

Do not remove the existing resume, content-integrity, TLS or certificate
checks while moving these decisions.

## Installer boundary

The installer already obtains MCP progress in a polling loop. Refactor that
loop to publish MCP progress snapshots to the host and read cancellation from
the same host-owned cancellation channel. Preserve MCP callback completion,
error codes, target selection, dependency checks, no-intro cleanup and
cancelled-install cleanup. A completed progress bar is not proof of success:
only the final MCP result may transition the queue item to DONE.

## Network and resource ownership

The downloader's socket-pool donation and network reset path are global
CafeOS resources. eShop-U's local HTTP server also depends on the socket
library. Do not let a NUSspli worker independently finish/reinitialise the
socket library. The adapter needs a single owner for socket init/finish and a
documented shutdown order:

1. Stop accepting new NUS jobs.
2. Request cancellation and wait for active transfer/installer workers.
3. Close NUSspli curl handles and release only resources owned by the NUS layer.
4. Stop the local HTTP server.
5. Finish shared socket/network resources once, from the host owner.

The exact order may need adjustment to the WUT APIs and must be validated on
hardware. Never free a donated buffer while the network stack still holds it.

## Host API shape

Extend the eShop-owned `EShopNusHost` contract with callbacks for:

- progress snapshot publication;
- structured error reporting;
- retry policy decisions;
- cancellation polling;
- phase changes (metadata, transfer, verify, install);
- host logging.

Callbacks must be thread-safe, bounded, and independent of browser rendering.
The storefront continues to poll the local HTTP status endpoint; it must never
be called directly from a native worker.

## Build and verification gate

Before enabling any catalogue download action:

- apply all maintained patches to the exact pinned submodule;
- compile only the required headless source set, excluding standalone app/menu
  and SDL entry points;
- resolve curl, mbedTLS, JSON and WUT dependencies explicitly;
- run the patch CI and a devkitPro compile/link;
- test missing real ticket, invalid title ID, corrupt content, transfer retry,
  cancellation in each phase, MCP failure, SD/USB targets and applet shutdown;
- verify the local HTTP server remains responsive throughout NUS queue activity.

Until these gates pass, `/nus/*` must continue to report
`engine_unavailable` rather than simulate a successful download.

## Verified upstream enqueue path (v1.159)

The exact source path has now been checked against the pinned upstream commit:

1. `src/menu/downloadMenu.c` parses the 16-character title ID, converts it to the native 64-bit TID, and calls `getTitleEntryByTid()`. It refuses unknown IDs.
2. `src/menu/predownloadMenu.c:pdFetchTmd()` allocates a `RAMBUF`, builds `DOWNLOAD_URL + titleId + "/tmd"` (plus an optional version suffix), downloads the TMD with `downloadFile(... FILE_TYPE_TMD | FILE_TYPE_TORAM ...)`, and requires `verifyTmd(...) == TMD_STATE_GOOD`.
3. The same function computes the expected content size from every TMD content and includes H3 data for hashed contents.
4. `addToOpQueue()` creates `TitleData` with the verified TMD, its owning `RAMBUF`, title database entry, version, folder name, operation, download device, install target and keep-files setting. `addToQueue()` takes ownership only when it returns 1; duplicate results 2/3 have their own buffer cleanup path.
5. `src/queue.c:proccessQueue()` is the actual queue consumer. It checks free space, calls `downloadTitle()` for downloads, and then performs installation through the native installer path.

### Consequences for the adapter

- The metadata fetch/verify/size calculation is a clean extraction candidate, but it must additionally verify that the TMD's embedded `tid` equals the requested TID before queue ownership is transferred.
- The adapter must preserve the `RAMBUF` lifetime rules and the distinct `addToQueue()` return codes. A shallow copy of `TitleData` or freeing the buffer after successful insertion would be incorrect.
- The title database lookup is `getTitleEntryByTid(uint64_t)` in `src/titles.c`; it is not a generic catalogue search. The initial headless API should therefore reject unknown title IDs just as NUSspli's own title-ID screen does.
- The queue is a linked list with no host-facing synchronization in upstream `queue.c`. The storefront HTTP thread must not call `addToQueue()` concurrently with `proccessQueue()` or queue cleanup. Queue mutation needs a single owner or a lock that covers iteration, insertion, removal and shutdown.
- The standalone boot sequence in `src/menu/bootScreen.c` initializes crypto, MCP, notification support, downloader, I/O worker, config, SW keyboard and finally the queue. The host adapter cannot simply call `initQueue()` and `downloadTitle()`: crypto, MCP, filesystem/FSA, downloader/curl, I/O and title database prerequisites must be initialized in a controlled order, without taking ownership of eShop-U's shared socket library.
- `proccessQueue()` currently processes the list synchronously and exposes no per-item lifecycle snapshots. The headless worker must own the queue and publish item state/progress to eShop-U; the browser must remain a polling client and never run native work itself.

### Immediate implementation gate

Do not wire the storefront's enqueue endpoint to a partial adapter. Before enabling it, the next native patch must provide a serialized host command queue, a verified-TMD enqueue routine, and an owned worker lifecycle. The following patch then replaces downloader and installer UI progress/cancel calls with host callbacks. The current patch workflow only proves that maintained source patches apply; a separate devkitPro/WUT compile-and-link job is still required.

