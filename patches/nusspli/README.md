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
- `scripts/apply_nusspli_queue_progress.py`: carry storefront queue IDs into the native queue worker and publish per-title byte progress from the downloader sampler.

These are source adaptations, not a compiled or tested Wii U engine. Do not
enable storefront download endpoints until a serialized engine worker,
headless progress/cancellation callbacks, shared socket ownership, and a
devkitPro compile/link test are complete.
