# Maintained NUSspli patches

Target upstream revision: `80be5b85983d52655b6e2a1a67beb39fa38f5229`.

The workflow applies patches 0001–0003 in numeric order, then applies the
requested-title-ID guard with a strict, single-match source transformation.
This avoids fragile unified-diff offsets while still failing closed if the
pinned upstream source changes.

- `0001-ioqueue-headless.patch`: remove standalone UI dependencies from the async I/O worker.
- `0002-queue-downloader-host-lifecycle.patch`: provide host lifecycle callbacks for queue/downloader continuation and busy state.
- `0003-require-real-ticket.patch`: remove synthetic ticket fallback and legacy ticket repair.
- `scripts/apply_nusspli_title_id_guard.py`: reject a correctly signed TMD if its embedded title ID does not match the title requested by the caller.
- `scripts/apply_nusspli_queue_progress.py`: carry storefront queue IDs into the native queue worker, publish per-title byte progress, and add a host cancellation seam. In host mode, the transfer sampler skips NUSspli's frame/input UI and polls the host cancellation callback; standalone mode retains its original progress and cancel UI.
- `scripts/apply_nusspli_installer_progress.py`: expose MCP install byte progress and cancellation, bind the active storefront queue ID around the native install call, and suppress MCP's standalone progress/cancel UI in host mode.

Remaining blockers: wire the adapter's `cancel_requested` and `progress_changed` callbacks to `setQueueCancelCallback` / `setQueueProgressCallback`; remove the remaining downloader UI calls in network-recovery and error paths; register the engine adapter's queue progress/cancel callbacks (the queue now forwards them to MCP); serialize native queue ownership; coordinate global socket resets (headless recovery is now fail-closed until this is implemented); and complete a devkitPro compile/link plus device test. These are source adaptations, not a compiled or tested Wii U engine. Keep storefront download endpoints fail-closed until those blockers are resolved.


### Queue-core UI isolation

The maintained source adaptations also replace the queue's final `menu/utils.h`
path-formatting dependency with a small queue-local formatter. This keeps the
native queue processor independent of the standalone menu helper library. It
does not by itself provide the host worker or make storefront downloads active.
