# NUSspli downloader host adapter — next extraction

Target upstream revision: `80be5b85983d52655b6e2a1a67beb39fa38f5229`.

## Current verified state

Patches 0001–0003 apply to the pinned source in the patch-validation workflow.
A fourth downloader patch was prototyped, but GitHub Actions found context
mismatches against the source after patches 0001–0003. That unverified patch
is not part of the maintained patch series and must not be treated as applied.

## Intended host boundary

The downloader's transfer sampler already calculates aggregate bytes,
total bytes and throughput. Publish those values through an eShop-owned
callback, with no browser/UI calls from the transfer worker:

```c
typedef void (*NUSspliProgressFn)(
    uint64_t current,
    uint64_t total,
    uint32_t bytesPerSecond
);
```

The host callback must only update a thread-safe status snapshot. The existing
local HTTP server can expose that snapshot to the storefront's existing queue
view. It must not render UI or block the downloader thread.

## Cancellation

The lifecycle patch already replaces downloader polling of the standalone
application state with `queueShouldContinue()`. The libcurl progress callback
uses that function to abort a transfer. Remove the VPAD confirmation overlay
from the downloader loop only after the host cancellation path is connected
to the eShop queue's cancel endpoint. Keep cancellation distinct from network
errors and from the downloader's internal ramp/benchmark abort.

## Remaining UI dependencies

Removing the progress overlay alone does not make the downloader headless.
Error handling still calls NUSspli dialogs such as `showNetworkError()` and
`showErrorDialog()`; network recovery also presents status overlays and
depends on the standalone network lifecycle. These require a separate host
retry/error policy callback and coordinated socket ownership.

## Safe implementation order

1. Reconstruct the exact post-0003 source in CI and generate the patch against
   that tree, rather than hand-estimating line offsets.
2. Add the progress callback and a thread-safe host status snapshot.
3. Replace VPAD cancellation with the host's queue cancellation signal.
4. Replace error/retry dialogs with a host policy result (retry or abort),
   preserving all existing TLS, certificate, resume and content-integrity
   behaviour.
5. Keep socket-pool teardown disabled until the host owns socket init/finish
   and has coordinated shutdown with eShop-U's local HTTP server.
6. Apply-check all patches, then compile the headless source set with
   devkitPro before enabling catalogue download actions.

The engine remains unlinked. eShop-U must continue returning
`engine_unavailable` instead of simulating a completed download.
