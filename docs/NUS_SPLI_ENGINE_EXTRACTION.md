# NUSspli UI replacement and engine extraction

Status: host boundary added; NUSspli engine is not yet extracted or linked.

## Product decision

The eShop-U/uShop browser storefront replaces NUSspli's standalone UI. Do not
embed, launch, or expose NUSspli's SDL/menu interface, and do not add a separate
NUSspli navigation section. The user should remain in the existing eShop-style
catalogue and use its existing title detail, download, queue, progress, and
history surfaces.

NUSspli remains the Wii U-native title engine underneath that UI. Its metadata,
content download, validation, ticket/entitlement checks, and installation code
must be extracted from its standalone application lifecycle and called through
the eShop-U host boundary in `src/eshop_nusspli.h`.

WiiUDownloader is an architectural reference only (queue state, retry/resume,
per-file progress, and validation). It is a desktop Go program and is not a
Wii U runtime dependency.

## Host boundary

`src/eshop_nusspli.h` defines the eShop-U-owned C ABI and status snapshot used
by the future engine adapter. It intentionally has no SDL, renderer, menu,
localisation, or NUSspli UI dependencies. The existing browser page should read
status through the local server; it must never call engine functions directly.

The interface is a contract only. No implementation is linked yet, and no
route may claim a download or install succeeded until the native engine reports
the corresponding terminal state.

## Required extraction work

1. Refactor NUSspli downloader, installer, queue, and I/O queue to use host
   callbacks for logging, cancellation, applet lifetime, and status reporting.
2. Remove standalone menu/UI dependencies from those engine modules while
   preserving NUSspli's network setup, certificate handling, content integrity,
   storage handling, and installer checks.
3. Add a native adapter implementation for the ABI in
   `src/eshop_nusspli.h`; keep all shared status protected by a lock or
   atomics.
4. Add local-server endpoints for enqueue, status, cancel, and retry. Validate
   title IDs, arguments, queue IDs, and request sizes before dispatch.
5. Connect the existing storefront queue and product-detail download action to
   those endpoints. Show metadata, download, verify, install, downloaded-only,
   failed, and cancelled states in the existing UI.
6. Build with devkitPro and test on Wii U, including SD/USB selection, cancel,
   retry/resume, validation failure, install failure, and applet-close cleanup.

## Existing constraints

- The current WUPS plugin serves the browser storefront and owns the local
  HTTP server. Its existing `/dl`, `/status`, and `/cancel` routes still use
  the old custom single-file/ZIP worker.
- The NUSspli submodule is pinned at
  `80be5b85983d52655b6e2a1a67beb39fa38f5229` (v1.159). Updating the submodule
  alone does not remove its UI dependencies.
- WiiUDownloader cannot be linked into the Wii U plugin.
- Only content the user is legally entitled to download/install may be handled.
  Do not add fake-ticket generation, entitlement bypass, or paid-title
  acquisition without authorization.

## Verification truth

This commit adds the host interface and records the UI replacement boundary.
It does not implement the adapter, alter the current download worker, or
complete a Wii U build. The engine extraction and hardware verification remain
outstanding.
