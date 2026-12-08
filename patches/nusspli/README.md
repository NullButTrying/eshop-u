# Maintained NUSspli patches

Target upstream revision: `80be5b85983d52655b6e2a1a67beb39fa38f5229`.

Patches are applied in numeric order by `.github/workflows/nusspli-patches.yml`.
They are source adaptations, not a compiled or tested Wii U engine.

- `0001-ioqueue-headless.patch`: remove standalone UI dependencies from the async I/O worker.
- `0002-queue-downloader-host-lifecycle.patch`: provide host lifecycle callbacks for queue/downloader continuation and busy state.
- `0003-require-real-ticket.patch`: remove synthetic ticket fallback and legacy ticket repair.
- `0004-require-requested-title-id.patch`: reject a correctly signed TMD if its embedded title ID does not match the title requested by the caller.

Do not enable the storefront download endpoints until a serialized engine worker,
headless progress/cancellation callbacks, shared socket ownership, and a devkitPro
compile/link test are complete.
