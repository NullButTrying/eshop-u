#pragma once
/**
 * Original eShop look on every console, with no PC: the first time the console is online, the
 * Wii U Menu downloads the store's images (personal use, from a public archive of the original
 * eShop front-end, each file checked against its SHA-256) and reads the background from the eShop
 * applet already installed. They are saved to sd:/wiiu/eshop-u/img/ and kept in plugin memory,
 * so the eShop serves them without touching the SD card.
 */
#include <cstdint>

// Wii U Menu only. Starts the background work (load from the SD, or download / extract first).
void assets_start();
void assets_stop();
void assets_pause(bool paused); // an applet has the screen: no SD or network work

// eShop: the image for a page path ("/ninja/img/geisha/top.png"), or nullptr.
const uint8_t *assets_find(const char *path, uint32_t *len);
// How many images are loaded (for /ping and the log).
int assets_count();
