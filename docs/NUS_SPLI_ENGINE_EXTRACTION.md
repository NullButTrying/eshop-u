# NUSspli engine extraction — eShop-U host adaptation

Status: storefront HTTP/UI bridge committed; native engine extraction is still in progress. The engine is not yet compiled or linked into eShop-U.

## Product decision

The existing eShop-U/uShop browser storefront is the only UI. NUSspli supplies
the Wii U-native title metadata, queue, download, content validation and
installation engine behind it. Do not launch NUSspli's SDL/menu application or
add a separate NUSspli section.

## Pinned upstream source

The eShop-U submodule `third_party/NUSspli` is pinned to
`80be5b85983d52655b6e2a1a67beb39fa38f5229` (NUSspli v1.159). Local adaptation
patches live in `patches/nusspli` and target that exact revision. When the
upstream submodule is advanced, rebase and verify each patch before applying it.

## Extraction phases

1. **Headless I/O boundary** — patch 0001 removes direct I/O-thread UI calls (draft; not applied or built).
2. **Host lifecycle** — patch 0002 adds queue continuation/busy callbacks (draft; not applied or built).
3. **Ticket policy** — patch 0003 makes missing real tickets a hard failure and removes the legacy synthetic-ticket repair path.
4. **Download/installer extraction** — still required: route downloader progress/errors/cancellation through the host and isolate MCP installation progress from the standalone UI.
5. **Runtime ownership** — still required: reconcile NUSspli's socket-pool lifecycle with eShop-U's already-running local HTTP server, and initialise FSA/MCP/network resources without launching SDL or the NUSspli menu.
6. **Build integration** — still required: select and compile the engine source/dependency set, link libcurl/nghttp2/jansson as needed, and avoid NUSspli's standalone main/menu/SDL sources.
7. **Build and device verification** — compile with devkitPro and test queue, SD/USB, cancellation, retry, missing ticket, corrupt content, install failure and applet close/reopen on Wii U.

## Current patch

`patches/nusspli/0001-ioqueue-headless.patch` removes the I/O queue's direct
dependency on `ui.h`, `uiPostError`, overlays and frame presentation. The
queue now sleeps while flushing and exposes `getIOQueueError()` so a host
adapter can map FSA failures into its status/error channel. Config persistence
is intentionally removed from this low-level worker shutdown; the host
lifecycle must own persistence.

These patches are source adaptations only. They have not yet been applied to the
submodule in a build, and the NUSspli engine is not linked.

`0002` is not a complete host conversion: downloader and installer still call
standalone UI functions, and the NUSspli downloader's socket-pool setup/teardown
must be reconciled with eShop-U's live server sockets before enabling it.

## Safety and correctness invariants

- Preserve NUSspli's GPL-3.0 notices on modified/copied upstream files and
  provide corresponding source.
- Do not report a title installed until the native installer confirms success.
- Keep ticket and entitlement validation intact. Do not add fake-ticket
  generation, entitlement bypass, or acquisition/installation of content the
  user is not authorised to obtain.
- Validate title IDs, versions, queue IDs, paths and request sizes at the
  host boundary.

## Ticket policy patch

`patches/nusspli/0003-require-real-ticket.patch` removes both automatic
synthetic-ticket paths from the download/install flow. If the CDN does not
return a real ticket, the operation fails. The installer no longer rewrites
legacy synthetic tickets. CI verifies the patch applies and checks that
`generateTik()` is absent from the download/install functions.

## Current integration status

The eShop-U server exposes `/nus/enqueue`, `/nus/status`, `/nus/cancel` and
`/nus/retry`; the storefront has a NUS-specific queue/progress path activated
by catalog entries with a `download.nus_title_id` field. These routes currently
return `engine_unavailable` because no engine implementation is linked. The
current catalog does not yet include NUS title IDs, so no existing catalogue
entry starts a NUSspli download.
