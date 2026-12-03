#pragma once
/**
 * SD card access from inside the eShop process, with our own FS client.
 * (The wut devoptab "fs:/" only works in the process that initialised it, so it is not used here.)
 * Paths are relative to the SD root, e.g. "wiiu/eshop-u.ini".
 */
#include <coreinit/filesystem.h>
#include <cstdint>

struct SdSession {
    FSClient cli __attribute__((aligned(0x40)));
    FSCmdBlock blk __attribute__((aligned(0x40)));
    char mount[128];
    bool open;
    uint8_t buf[0x2000] __attribute__((aligned(0x40))); // per-session buffer (FS needs aligned buffers)
};

// Diagnostics shown by /ping.
extern volatile int g_sd_mount_status;  // last FSMount status (0 = ok)
extern volatile int g_sd_mocha_status;  // Mocha unlock result (-1 = not needed / not tried)

bool sd_begin(SdSession &s);
void sd_end(SdSession &s);
void sd_path(SdSession &s, const char *rel, char *out, int outSize);

// Whole small files (ini). Returns bytes read, or -1.
int sd_read_small(SdSession &s, const char *rel, char *buf, int max);
bool sd_write_small(SdSession &s, const char *rel, const char *data, int len);

bool sd_exists(SdSession &s, const char *rel, uint32_t *size);
bool sd_remove(SdSession &s, const char *rel);
bool sd_rename(SdSession &s, const char *relFrom, const char *relTo);
void sd_mkdirs(SdSession &s, const char *relDir);

// Streaming write (downloads).
bool sd_open_write(SdSession &s, const char *rel, FSFileHandle *h);
bool sd_write_chunk(SdSession &s, FSFileHandle h, const void *alignedBuf, uint32_t len);
void sd_close(SdSession &s, FSFileHandle h);

// Random-access reads (zip packages).
bool sd_open_read(SdSession &s, const char *rel, FSFileHandle *h, uint32_t *size);
int sd_read_at(SdSession &s, FSFileHandle h, uint32_t off, void *out, int len);

// Lists "<dir>/*.<ext>" names (without extension) into out (comma separated, JSON-quoted). Returns count.
int sd_list_json(SdSession &s, const char *relDir, const char *ext, char *out, int outSize);

// Appends the files under relDir (and, if depth > 0, inside its sub-folders) as JSON strings
// "relDir/name" to out, comma separated. Folders are listed as "relDir/name/" when listDirs is set.
int sd_scan_json(SdSession &s, const char *relDir, int depth, bool listDirs, char *out, int *used, int outSize, int count);

// Give this client full access (Mocha), e.g. to read /vol/storage_mlc01 or /vol/storage_usb01.
bool sd_unlock(SdSession &s);
// Read up to max bytes of an absolute path into an 0x40-aligned buffer. Returns bytes read, or -1.
int sd_read_abs(SdSession &s, const char *absPath, void *alignedBuf, int max);

// Diagnostics written from inside the eShop to wiiu/eshop-u-diag.txt (rewritten each eShop launch).
void diag_reset();
void diag(const char *fmt, ...);
// Once the eShop starts closing, diag() keeps lines in memory only: an SD write from the
// closing applet froze the next launch on the Wii U loading screen. diag_reset() clears it.
extern volatile bool g_diag_quiet;

// Mount the SD card on a client that is not ours (the applet's), so it can open SD paths.
bool sd_mount_on(FSClient *client, char *mountOut, int mountOutSize);
