# NUSspli engine worker (`engine/eshop_nus_engine.c`)

Implements the `eshop_nusspli.h` ABI that `src/local_server.cpp` already calls
(`/nus/enqueue`, `/nus/status`, `/nus/cancel`, `/nus/retry`).

**Status: source only. Not compiled against the real Wii U toolchain, not linked, not run on hardware.** It was only syntax-checked against stub headers. It lives in `engine/`, outside the Makefile's `src` glob, so it does not affect the current plugin build.

## Design
- One worker thread owns all NUSspli queue calls. HTTP-thread functions validate, copy into a 32-slot job table, post the queue id to a 16-entry FIFO, and return.
- Per job: `METADATA` -> `nusspli_enqueue_host()` (TMD fetch, title-ID match, real ticket required) -> `DOWNLOADING` -> `proccessQueue()` -> `DONE` / `DOWNLOADED` / `FAILED` / `CANCELLED`. `DONE` is only published when `proccessQueue()` returns true for an install job.
- Progress, cancel and log go through the NUSspli host callbacks to `EShopNusHost`. Cancel while queued is immediate; while running it is polled via the host cancel set.
- Shutdown order: stop accepting, join worker, release NUS state, leave sockets to the host owner.
- Retry reuses the queue id for FAILED/CANCELLED jobs.

## Fail-closed gate
`eshop_nus_init()` returns false unless `ESHOP_NUS_SOCKETS_COORDINATED` is defined, so routes keep returning `engine_unavailable`. Do not define it until the downloader's `socket_lib_finish()/init()` reset is coordinated with the local HTTP server and tested on hardware.

## Still open
1. Init of crypto, MCP, downloader and I/O thread (see the bootstrap audit); only `initQueue()` is called today.
2. Add `engine/*.c` plus the curated NUSspli source set, curl and TLS bundle to the Makefile.
3. `VERIFYING` / `INSTALLING` states are not emitted; only byte progress is available from callbacks.
4. Real compile, then hardware tests (missing ticket, corrupt content, cancel in each phase, USB/MLC, applet close).
