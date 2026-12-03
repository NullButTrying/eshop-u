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
// Bumped by the Wii U Menu each time an applet closes: everything the eShop started before
// (threads, sockets) belongs to a dead process from then on.
extern volatile uint32_t g_es_instance;

// Proxy mode: open 127.0.0.1:80 now (before the eShop URL is rewritten). The page is then
// served by the plugin, which fetches every file from the configured store server, so the
// page and the plugin share one origin (the eShop browser blocks any other host).
// Plugin endpoints are under /__plugin__/ in that mode.
// Returns the port it listens on (80 normally, 8080+ only if 80 cannot be opened), 0 if off/failed.
int local_server_open_proxy(bool enable);
void local_server_start();
// True if workers of this eShop instance are running.
bool local_server_alive();
// Port of the last server (80 if none yet).
int local_server_port();
// The browser connects to our port and no server runs: start one now (eShop process).
void local_server_heal(int port);
// The eShop shuts its sockets down (socket_lib_finish) / initialises them again.
void local_server_closing();
void local_server_reopened();
// Wii U Menu: an applet just closed (ON_ACQUIRED_FOREGROUND).
void local_server_on_applet_closed();
// Exit hooks of normal apps: nothing to do (kept for the hooks).
void local_server_stop(const char *why);
// True on the plugin's own server/download threads.
bool local_server_own_thread();
// Wii U Menu only (plugin context): copy the current user's Mii for the eShop page.
int local_server_cache_mii();
// Wii U Menu only: save the installed games (names + icons) to the SD in the background.
void local_server_cache_titles();
extern volatile int g_cache_result;
