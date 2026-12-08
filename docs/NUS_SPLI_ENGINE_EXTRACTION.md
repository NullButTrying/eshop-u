# NUSspli engine extraction — eShop-U host adaptation

Status: source adaptation patches are committed and their patch-validation workflow passes. The native engine is still not compiled or linked into eShop-U; real Wii U downloads are not available yet.

## Product decision

The existing eShop-U/uShop browser storefront is the only UI. NUSspli supplies the Wii U-native title metadata, queue, download, content validation and installation engine behind it. Do not launch NUSspli's SDL/menu application or add a separate NUSspli section.

## Pinned upstream source

The eShop-U submodule `third_party/NUSspli` is pinned to
`80be5b85983d52655b6e2a1a67beb39fa38f5229` (NUSspli v1.159). Local adaptation
patches live in `patches/nusspli` and target that exact revision. When the
upstream submodule is advanced, rebase and verify each patch before applying it.

## Completed source adaptations

1. **Headless I/O boundary** — patch 0001 removes direct I/O-thread UI calls, exposes the FSA error, and moves config persistence out of the low-level worker shutdown.
2. **Host lifecycle hooks** — patch 0002 adds host callbacks for queue continuation and busy state, replacing direct standalone-app lifecycle checks in the queue/download paths.
3. **Real-ticket policy** — patch 0003 removes automatic synthetic-ticket creation when no ticket is returned and removes the legacy synthetic-ticket repair path.
4. **Patch CI** — `.github/workflows/nusspli-patches.yml` checks out the pinned submodule, verifies its exact revision, applies all three patches in order, and checks that synthetic-ticket generation is absent from the download/install source paths.

The patch-validation workflow passed (run `48012234986`). This verifies patch applicability and the stated source-policy checks only. It is not a compiler, linker, emulator, or hardware test.

## Remaining extraction phases

5. **Downloader UI boundary** — still required. Transfer progress, retry decisions, cancellation prompts, network-reset prompts and error dialogs call NUSspli's standalone UI. Replace these with host callbacks and a thread-safe status snapshot.
6. **Installer UI boundary** — still required. MCP progress and cancellation currently use the standalone UI and VPAD input. Move progress reporting and cancellation requests to the host while retaining MCP result handling and cleanup.
7. **Runtime ownership** — still required. NUSspli's downloader owns a socket-pool donation and can call `socket_lib_finish()` / `socket_lib_init()`. This must be coordinated with eShop-U's already-running local HTTP server; downloader teardown must not invalidate host sockets.
8. **Build integration** — still required. Select and compile the engine source/dependency set, link the required libraries, and exclude NUSspli's standalone main/menu/SDL sources.
9. **Build and device verification** — compile with devkitPro and test queue, SD/USB, cancellation, retry, missing ticket, corrupt content, install failure and applet close/reopen on Wii U.

## Current integration status

The eShop-U server exposes `/nus/enqueue`, `/nus/status`, `/nus/cancel` and `/nus/retry`; the storefront has a NUS-specific queue/progress path activated by catalog entries with a `download.nus_title_id` field. These routes currently return `engine_unavailable` because no engine implementation is linked. The current catalog does not yet include NUS title IDs, so no existing catalogue entry starts a NUSspli download.

## Safety and correctness invariants

- Preserve NUSspli's GPL-3.0 notices on modified/copied upstream files and provide corresponding source.
- Do not report a title installed until the native installer confirms success.
- Keep ticket and entitlement validation intact. Do not add fake-ticket generation, entitlement bypass, or acquisition/installation of content the user is not authorised to obtain.
- Preserve TLS/certificate verification and content integrity checks.
- Validate title IDs, versions, queue IDs, paths and request sizes at the host boundary.
