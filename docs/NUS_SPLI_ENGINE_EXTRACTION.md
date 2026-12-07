# NUSspli engine extraction — eShop-U host adaptation

Status: host ABI exists; first headless extraction patch prepared. The engine is
not yet compiled or linked into eShop-U.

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

1. **Headless I/O boundary** — remove UI rendering and UI error-dialog calls
   from NUSspli's asynchronous I/O queue. Publish the native FSA error for the
   host to report. This is patch 0001.
2. **Host lifecycle** — replace standalone app-state, config persistence,
   shutdown and applet handling dependencies with callbacks supplied by
   eShop-U.
3. **Download engine** — retain NUSspli's networking, certificate handling,
   content transfer and integrity verification; route progress and cancellation
   to the host.
4. **Installer and queue** — retain native installation checks and queue
   semantics; expose stable queue IDs and status snapshots to eShop-U.
5. **Local HTTP bridge** — add validated enqueue/status/cancel/retry endpoints
   to the plugin's existing local server.
6. **Storefront integration** — connect existing product actions and queue
   surfaces to those endpoints; no new NUSspli navigation section.
7. **Build and device verification** — compile with devkitPro and test queue,
   SD/USB, cancellation, retry, corrupt content, install failure and applet
   close/reopen on Wii U.

## Current patch

`patches/nusspli/0001-ioqueue-headless.patch` removes the I/O queue's direct
dependency on `ui.h`, `uiPostError`, overlays and frame presentation. The
queue now sleeps while flushing and exposes `getIOQueueError()` so a host
adapter can map FSA failures into its status/error channel. Config persistence
is intentionally removed from this low-level worker shutdown; the host
lifecycle must own persistence.

The patch is a source adaptation only. It has not yet been applied to the
submodule in a build, and the NUSspli engine is not linked.

## Safety and correctness invariants

- Preserve NUSspli's GPL-3.0 notices on modified/copied upstream files and
  provide corresponding source.
- Do not report a title installed until the native installer confirms success.
- Keep ticket and entitlement validation intact. Do not add fake-ticket
  generation, entitlement bypass, or acquisition/installation of content the
  user is not authorised to obtain.
- Validate title IDs, versions, queue IDs, paths and request sizes at the
  host boundary.
