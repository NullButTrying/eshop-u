# NUSspli engine extraction for eShop-U

Status: engineering boundary defined; engine extraction is not yet complete.

This document records the source-level integration boundary discovered while inspecting the pinned NUSspli revision
`80be5b85983d52655b6e2a1a67beb39fa38f5229`. It is deliberately explicit about what is and is not wired so that
the storefront cannot report a successful install when only a transfer has happened.

## Target architecture

- Keep the existing eShop-U storefront, catalogue, product details, queue screen, and history UI.
- Use the NUSspli title pipeline for Wii U title metadata, content downloads, content validation, and installation.
- Use the WiiUDownloader project only as a reference for queue UX (retry, resumable transfer, per-title progress and validation); it is a desktop Go application and is not a Wii U runtime dependency.
- Do not expose a second NUSspli app, launch NUSspli as a separate application, or add a NUSspli navigation section.

## Existing eShop-U boundary

The current native local server in `src/local_server.cpp` owns a single transfer worker and exposes:

- `/dl` — starts the existing HTTP/SD transfer worker.
- `/status` — returns the worker state and byte counters.
- `/cancel` — requests cancellation while connecting or receiving.
- `/installed` and `/remove` — inspect/remove supported homebrew payloads.

The storefront JavaScript in `shop/ninja/js/eshop.js` owns `QUEUE`, `CUR`, and `HIST`. Its `begin()`,
`monitor()`, `finished()`, and `next()` functions already provide the UI surface that should remain in place.
The WUP flow is currently a separate multi-file download path and must not be silently treated as a successful NUSspli install.

## NUSspli source findings

Pinned headers expose these actual entry points:

- `initDownloader()` / `deinitDownloader()`
- `downloadFile(...)`
- `downloadTitle(...)`
- `initQueue()`, `addToQueue(...)`, `proccessQueue()`
- `install(...)`

These are not a drop-in library API. The implementations are coupled to NUSspli's own process and UI:

- `src/downloader.c` depends on `AppRunning`, SDL/UI frame functions, overlays, screen logging, localisation, ROMFS certificates, NUSspli state, and its own network lifecycle.
- `src/installer.c` depends on NUSspli UI/error frames, state, localisation, deinstallation, ticket and no-intro helpers.
- `src/queue.c` depends on NUSspli application state, APD controls, and menu utilities.
- `src/ioQueue.c` depends on NUSspli's error/event and configuration plumbing.

Consequently, linking those files into the WUPS plugin without extracting their host dependencies would either fail to link or call UI/lifecycle code that does not belong to eShop-U.

## Required native adapter contract

The extraction should produce a small C ABI owned by eShop-U, with no SDL, renderer, menu, or applet-frame calls:

```c
typedef enum {
    ES_NUS_IDLE,
    ES_NUS_QUEUED,
    ES_NUS_FETCHING_METADATA,
    ES_NUS_DOWNLOADING,
    ES_NUS_VERIFYING,
    ES_NUS_INSTALLING,
    ES_NUS_DONE,
    ES_NUS_FAILED,
    ES_NUS_CANCELLED
} EsNusState;

typedef struct {
    EsNusState state;
    uint64_t bytes_done;
    uint64_t bytes_total;
    uint32_t files_done;
    uint32_t files_total;
    uint32_t queue_position;
    char title_id[17];
    char title[128];
    char error[128];
} EsNusStatus;

bool es_nus_init(void);
void es_nus_shutdown(void);
bool es_nus_enqueue(const char *title_id, const char *version,
                    bool install_after_download, bool use_usb);
bool es_nus_get_status(EsNusStatus *out);
bool es_nus_cancel(void);
bool es_nus_retry(void);
```

The implementation must publish status from the worker using a lock or atomics; the HTTP server must only read a snapshot.
The storefront should call the adapter through the existing local-server origin, not link browser code to NUSspli.

## Extraction sequence

1. **Host callbacks:** replace NUSspli UI/lifecycle calls in the engine path with a host callback table (progress, log, error,
   cancellation, and application-running checks). Keep the original NUSspli application callbacks as one host implementation.
2. **Core split:** isolate network transfer, TMD/content parsing, ticket handling, content verification, and installer logic from
   SDL/menu/renderer code. Keep the NUSspli GPL-3.0 notices on copied/modified files.
3. **Wii U plugin build:** compile the extracted core as WUPS-compatible C/C++ sources using eShop-U's devkitPro toolchain.
   Do not add NUSspli's `main.c`, SDL renderer, menu sources, or standalone application lifecycle to the plugin.
4. **Native bridge:** implement `/nusspli/enqueue`, `/nusspli/status`, `/nusspli/cancel`, and `/nusspli/retry`; retain
   legacy `/dl` only for non-title homebrew assets until the storefront migration is complete.
5. **Storefront connection:** make the existing queue UI display native title states and progress. A title is successful only after
   the installer reports success; a downloaded-but-not-installed title is a distinct state.
6. **Verification:** build with devkitPro; test queueing, cancellation, retry, resume, content verification failure, SD/USB selection,
   install failure, and applet-close cleanup on hardware. No success state should be emitted on a failed or partial operation.

## Safety and scope

The catalogue must contain only titles the user is legally entitled to download/install (for example, homebrew and freely
redistributable titles). Do not add fake-ticket generation, entitlement bypass, or a mechanism for obtaining paid titles without
authorization. Keep any install operation gated on valid, user-authorized title metadata and tickets.

## Current truth

At this revision, eShop-U still uses its existing custom single-file/ZIP transfer worker. The NUSspli submodule is present as a
pinned source reference, but its engine is **not yet linked to the storefront**. This document is an implementation contract,
not a claim that integration or a Wii U build has succeeded.
