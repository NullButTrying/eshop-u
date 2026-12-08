# NUSspli host lifecycle extraction

Target upstream revision: `80be5b85983d52655b6e2a1a67beb39fa38f5229` (v1.159).

## Patch 0002 — implemented source adaptation

The patch introduces lifecycle hooks on the queue boundary:

- `NUSspliShouldContinueFn`: the host decides whether queue/download work
  should continue. Queue and downloader paths use this instead of querying the
  standalone app's `AppRunning()` state where patched.
- `NUSspliSetBusyFn`: the host is notified when queue processing starts and
  ends. The queue no longer directly calls standalone APD inhibition functions;
  the host can map this to the appropriate WUPS/WUT lifecycle API.

Register callbacks before queue work starts. A missing continuation callback
defaults to true; a missing busy callback is a no-op. Callback registration
must not change while work is active.

The patch is committed as
`patches/nusspli/0002-queue-downloader-host-lifecycle.patch`. The patch CI
workflow applies it against the pinned upstream revision. This does not mean
the full downloader has been made headless: network retry dialogs, progress
rendering, screen logging, and installer dialogs still depend on NUSspli's
standalone UI.

## Critical socket ownership constraint

The upstream downloader creates a dedicated socket-pool donation thread. Its
network reset path brackets `socket_lib_finish()` and `socket_lib_init()`
around that thread. Since eShop-U's local HTTP server also owns sockets, the
host adapter must not invoke this teardown while the server is active. The
integration needs a single explicit network lifecycle owner or a safe
coordinated pause/restart protocol before the downloader can be enabled.

## Invariants

- Preserve upstream GPL-3.0-or-later notices.
- Keep TLS/certificate verification and content integrity checks intact.
- Keep real ticket and entitlement validation intact; no synthetic-ticket
  generation or entitlement bypass.
- Do not claim engine integration until the patched submodule is in the build
  graph and a devkitPro build succeeds.
