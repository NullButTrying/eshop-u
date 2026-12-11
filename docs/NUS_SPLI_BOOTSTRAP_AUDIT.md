# NUSspli bootstrap and shared-resource audit

Target upstream revision: `80be5b85983d52655b6e2a1a67beb39fa38f5229`.

This audit records the startup and shutdown prerequisites that must be
resolved before the eShop-U host can link the NUSspli downloader. It is not
a claim that the engine is integrated.

## Required native startup order

The standalone boot table in `src/menu/bootScreen.c` currently runs:

1. `initCrypto()`
2. Open MCP with `MCP_Open()`
3. Sanity check the console environment
4. `initNotifications()`
5. `initDownloader()` (certificate bundle, NetConf proxy, curl, socket-pool donation and parallel-stream setup)
6. `initIOThread()` (FSA-backed asynchronous writer)
7. `initConfig()`
8. `SWKBD_Init()`
9. `initQueue()`

The headless host must not blindly copy this boot table. Some steps are
standalone-UI-specific, some are already owned by eShop-U, and MCP/FSA/crypto
resources may be shared. The adapter needs an explicit ownership matrix and
partial-initialization unwind before any of these functions are called from
the plugin.

## Two blockers found in the real source

### Queue execution is not yet a headless worker

`src/queue.c:proccessQueue()` walks the global linked list, checks free space,
calls `downloadTitle()` or `install()`, then frees queue entries. It also
calls standalone UI helpers and assumes a single caller. `addToQueue()`,
`removeFromQueue()`, `clearQueue()`, and `proccessQueue()` have no shared
queue lock. Calling `addToQueue()` from the HTTP server while a worker is
processing the list would race iteration and free operations.

The safe next step is a single NUSspli-owned command/worker thread. HTTP
handlers enqueue small commands into a separate host mailbox; only the worker
may mutate the upstream title list or process it. Status must be copied into
host-owned snapshots. Do not expose `getTitleQueue()` to the HTTP thread.

### Downloader shutdown resets the global socket library

`src/downloader.c:releaseSocketPool()` wraps
`socket_lib_finish()` / `socket_lib_init()` to release and reacquire its
CafeOS socket-pool donation. That is a process-wide network reset, not a
private NUSspli socket operation. eShop-U's local HTTP server also uses this
socket library. A NUSspli reconnect or shutdown can therefore kill the
storefront's own listener unless both layers coordinate the reset.

Before linking the downloader, introduce explicit host callbacks around this
reset and validate both proxy and direct-server modes. The callbacks must stop
and restart the local listener/workers without reinitializing live mutexes or
leaving a donated buffer in use. Simply calling `local_server_closing()`
and `local_server_reopened()` is insufficient: the latter only clears the
closing flag and does not recreate the listener.

## Integration gates

- Keep the existing storefront as the only UI; do not link NUSspli's SDL/menu
  application entry points.
- Implement a serialized command worker before calling upstream queue APIs.
- Refactor downloader and installer progress/cancel/error presentation into
  host callbacks; their current code still contains standalone UI dependencies.
- Define explicit ownership for FSA, MCP, crypto, curl, socket library, and
  socket-pool donation.
- Compile/link a curated source set with devkitPro/WUT before enabling
  `/nus/*`.
- Preserve TLS certificate checks, TMD/content verification, real-ticket
  requirements, and final MCP install results.

Until these conditions pass, the endpoint must continue returning
`engine_unavailable`.
