/*
 * eShop-U NUSspli host boundary
 *
 * This is an eShop-U-owned interface for extracting NUSspli's Wii U title
 * pipeline from its standalone SDL/menu application. It deliberately contains
 * no NUSspli UI types and is not an implementation of the engine.
 *
 * The implementation must preserve NUSspli's GPL-3.0 notices on any copied or
 * modified upstream source files. Do not report a title as installed until
 * NUSspli's installer has confirmed success.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    ESHOP_NUS_IDLE = 0,
    ESHOP_NUS_QUEUED,
    ESHOP_NUS_METADATA,
    ESHOP_NUS_DOWNLOADING,
    ESHOP_NUS_VERIFYING,
    ESHOP_NUS_INSTALLING,
    ESHOP_NUS_DOWNLOADED,
    ESHOP_NUS_DONE,
    ESHOP_NUS_FAILED,
    ESHOP_NUS_CANCELLED
} EShopNusState;

typedef struct {
    EShopNusState state;
    uint32_t queue_id;
    uint32_t queue_position;
    uint32_t files_done;
    uint32_t files_total;
    uint64_t bytes_done;
    uint64_t bytes_total;
    uint32_t eta_seconds;
    char title_id[17];
    char title[128];
    char error[192];
} EShopNusStatus;

/*
 * Callbacks are supplied by eShop-U, never by the storefront JavaScript.
 * They must be safe from NUSspli worker threads. UI rendering stays in the
 * existing eShop browser page and reads snapshots through the local HTTP API.
 */
typedef struct {
    void *user;
    void (*log)(void *user, int level, const char *message);
    bool (*cancel_requested)(void *user, uint32_t queue_id);
    bool (*applet_running)(void *user);
    /* Called by the engine worker whenever a queue item's public status changes.
       The callback must not block on network I/O or call back into the engine. */
    void (*status_changed)(void *user, const EShopNusStatus *status);
    /* Lightweight byte-progress callback; may run on the native download worker. */
    void (*progress_changed)(void *user, uint32_t queue_id,
                             uint64_t bytes_done, uint64_t bytes_total);
} EShopNusHost;

/*
 * Engine entry points are command-mailbox operations: enqueue/cancel/retry must
 * validate and copy arguments, then return without fetching metadata, downloading,
 * installing, or touching NUSspli's global TitleData list on the HTTP thread.
 * The single engine worker owns all native queue operations. Status is published
 * through host.status_changed into eShop-U-owned snapshots.
 *
 * These functions are the target adapter ABI. They must not be called until
 * the NUSspli engine extraction is implemented and linked.
 *
 * title_id is exactly 16 hexadecimal characters; title_name is the catalogue display name\n * (1–127 UTF-8 bytes, without control characters). The engine remains
 * responsible for metadata, entitlement/ticket validation, content integrity,
 * and install completion. install_after_download=false must leave a clearly
 * reported downloaded-only result.
 */
bool eshop_nus_init(const EShopNusHost *host);
void eshop_nus_shutdown(void);
int eshop_nus_enqueue(const char *title_id, const char *title_name, const char *version,
                      bool install_after_download, bool use_usb);
bool eshop_nus_cancel(uint32_t queue_id);
bool eshop_nus_retry(uint32_t queue_id);

#ifdef __cplusplus
}
#endif
