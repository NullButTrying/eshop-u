# Wii U downloader comparison for eShop-U

Date: 2026-12-08

## Decision

Keep NUSspli v1.159 as the primary engine candidate. Use WUPDownloader as a
source-level reference for its simpler libcurl transfer/progress pattern, not
as a drop-in engine. Do not use WiiUDownloader as a Wii U runtime dependency:
it is a desktop Go application and is useful only for product/queue design
ideas.

## Repositories inspected

- NUSspli: https://github.com/V10lator/NUSspli
  - eShop-U submodule pin: `80be5b85983d52655b6e2a1a67beb39fa38f5229`
- WUPDownloader: https://github.com/Pokes303/WUPDownloader
  - inspected tree at `9a89d90d77539539b9da35134793c1c817a897de`
- WiiUDownloader: https://github.com/Xpl0itU/WiiUDownloader

## WUPDownloader findings

The repository is a native Wii U C++/WUT application. Its download path is
implemented primarily in `src/main.cpp`, using libcurl and a curl progress
callback. The callback publishes downloaded and total byte counts, while the
application's own UI thread renders status on the TV/GamePad.

It is not a clean library today:

- `main.cpp` owns the download flow and global state.
- It directly uses VPAD input, screen rendering, software keyboard, ProcUI,
  and app-specific lifecycle handling.
- Its Makefile builds the application from its own `src` directory and links
  only `-lwut`; it is not packaged as a reusable engine.
- Its README describes a fake-ticket creation flow when NUS does not supply a
  ticket, plus ticket repair for downloaded titles. eShop-U must not import or
  enable those paths.

Useful ideas to reimplement/adapt safely: a small progress snapshot (bytes
received / total, current file, speed), clear separation between transfer and
presentation, and a simple file-by-file transfer loop. Do not copy its ticket
creation or repair logic.

## NUSspli findings

NUSspli has a more developed transfer pipeline, including its I/O queue,
content metadata, verification and installer. Its downloader is also tightly
coupled to standalone UI and lifecycle functions. In particular:

- Transfer progress currently calls standalone app-running checks.
- Cancellation and network-error/retry paths still reference UI overlays,
  frames and dialogs.
- The downloader owns socket-pool donation/lifecycle logic. Its comments
  describe a long-lived socket-pool donation that is released by network-stack
  shutdown. This must be reconciled with eShop-U's local HTTP server before
  enabling the engine; casually calling socket shutdown/reinitialisation from
  a download worker could disrupt the storefront server.
- The installer renders status/error frames and calls its standalone MCP
  progress UI. These need host callbacks or a non-UI result interface.

The existing eShop-U patches are groundwork, not proof of a working engine.
The patch CI validates patch application and the real-ticket policy checks;
it does not compile, link or execute the downloader/installer.

## Recommended integration architecture

1. Keep the existing eShop-U storefront and its `/nus/*` local HTTP API as the
   only user interface.
2. Keep NUSspli's metadata, transfer, content verification, I/O queue and MCP
   installation logic as the primary engine.
3. Add a host-owned status snapshot with state, queue ID, title ID, current
   file, files complete/total, bytes complete/total, speed, error code and
   bounded error text.
4. Replace remaining UI calls with host callbacks for progress, cancellation,
   retry decisions and logging. Worker callbacks must not render UI or call
   JavaScript directly.
5. Define explicit network ownership: NUSspli must borrow eShop-U's already
   initialised network stack/socket pool, or the host must coordinate a
   quiescent network restart. No worker may independently call
   `socket_lib_finish()` while the local HTTP server is active.
6. Compile the extracted source set with devkitPro/WUT, excluding standalone
   `main`, menu, SDL and screen-rendering code. Confirm required curl, TLS,
   JSON and system libraries from the actual link graph rather than guessing.
7. Test on hardware with authorised test content: download, resume/retry,
   cancellation, bad metadata/content, missing real ticket, SD/USB targets,
   installer errors, applet close/reopen and coexistence with the local server.

## Non-negotiable correctness rules

- A missing real ticket or failed entitlement check is a hard failure.
- Never generate, synthesize, repair or bypass tickets.
- Keep TLS certificate validation and content hash checks enabled.
- Do not report downloaded or installed until the corresponding engine stage
  has actually succeeded.
- Preserve upstream GPL-3.0-or-later notices and source availability for
  modified/copied NUSspli code.
- Keep all work on `dev/nusspli-test`; do not modify `main`.

## Current status

This is a source review and integration decision record. No WUPDownloader code
has been copied into eShop-U, no native engine has been linked, and no Wii U
build or hardware test has been completed.
