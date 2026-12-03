#pragma once
#include <coreinit/time.h>
/**
 * Small HTTP server that runs INSIDE the eShop process (started when the eShop opens).
 * The store page (local PC or public web host) calls it at http://127.0.0.1:8571 for what
 * only the console can do:
 *   /ping                 status + list of the user's music files
 *   /mii.bmp              the user's Mii portrait
 *   /bgm?id=...           choose the background music (saved in eshop-u.ini)
 *   /dl?url&dest&file&sha&size   download a homebrew file to the SD card
 *   /status               download progress
 *   /installed?dest&file  is it on the SD card?
 *   /remove?dest&file     delete it
 */
#include <cstdint>

extern volatile int g_srv_state; // 0 not started, 1 listening, <0 error
extern volatile OSTime g_srv_down_at; // when the server saw the eShop close (0 = not since the last launch)

// Proxy mode: open 127.0.0.1:80 now (before the eShop URL is rewritten). The page is then
// served by the plugin, which fetches every file from the configured store server, so the
// page and the plugin share one origin (the eShop browser blocks any other host).
// Plugin endpoints are under /__plugin__/ in that mode.
// Returns the port it listens on (80 normally, 8080+ if 80 is still taken), 0 if off/failed.
int local_server_open_proxy(bool enable);
// Exit hooks: close the proxy socket if called from the eShop process that opened it.
void local_server_stop(const char *why);
// When the eShop last started closing (exit hooks), 0 = not closing.
#include <coreinit/time.h>
extern volatile OSTime g_exit_at;
void local_server_start();
// True if the server of this launch really answers (a request to itself, ~0.4 s at most).
bool local_server_probe();
// True on the plugin's own server/download threads.
bool local_server_own_thread();
// Wii U Menu only (plugin context): copy the current user's Mii for the eShop page.
int local_server_cache_mii();
// Wii U Menu only: save the installed games (names + icons) to the SD in the background.
void local_server_cache_titles();
extern volatile int g_cache_result;
