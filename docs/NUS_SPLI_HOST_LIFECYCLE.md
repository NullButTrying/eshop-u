# NUSspli host lifecycle extraction

Target upstream revision: 80be5b85983d52655b6e2a1a67beb39fa38f5229 (v1.159).

## Patch 0002

The patch introduces lifecycle hooks on the queue boundary:

- `NUSspliShouldContinueFn`: the host decides whether queue/download work
  should continue. Downloader progress callbacks and transfer loops use this
  instead of querying the standalone app's `AppRunning()` state.
- `NUSspliSetBusyFn`: the host is notified when queue processing starts and
  ends. The queue no longer directly calls standalone APD inhibition functions;
  the host can map this to the appropriate WUPS/WUT lifecycle API.

Register callbacks before queue work starts. A missing continuation callback
defaults to true; a missing busy callback is a no-op. Callback registration
must not change while work is active.

This is a lifecycle extraction step, not a complete UI extraction. Network
retry dialogs, progress rendering, screen logging, and installer dialogs are
still coupled to NUSspli's standalone UI. The patch has not yet been applied
or compiled against the submodule.

## Invariants

- Preserve upstream GPL-3.0-or-later notices.
- Keep TLS/certificate verification and content integrity checks intact.
- Keep ticket and entitlement validation intact; do not add fake-ticket
  generation or entitlement bypass.
- Do not claim engine integration until the patched submodule is in the build
  graph and a devkitPro build succeeds.
