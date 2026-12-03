#include "sdfs.h"

#include <coreinit/cache.h>
#include <coreinit/time.h>
#include <mocha/mocha.h>

#include <coreinit/mutex.h>
#include <coreinit/thread.h>

#include <cstdarg>
#include <cstdio>
#include <cstring>

volatile int g_sd_mount_status = 1;
volatile int g_sd_mocha_status = -1;

static bool mount_sd(FSClient *cli, FSCmdBlock *blk, char *mountOut, int mountOutSize) {
    FSMountSource src __attribute__((aligned(0x40)));
    FSStatus st = FSGetMountSource(cli, blk, FS_MOUNT_SOURCE_SD, &src, FS_ERROR_FLAG_ALL);
    if (st == FS_STATUS_OK) {
        st = FSMount(cli, blk, &src, mountOut, mountOutSize, FS_ERROR_FLAG_ALL);
        if (st == FS_STATUS_EXISTS) st = FS_STATUS_OK; // already mounted
    }
    g_sd_mount_status = st;
    if (st == FS_STATUS_OK && mountOut[0] == '\0') snprintf(mountOut, mountOutSize, "/vol/external01");
    return st == FS_STATUS_OK;
}

static bool unlock_and_mount(FSClient *cli, FSCmdBlock *blk, char *mountOut, int mountOutSize) {
    if (mount_sd(cli, blk, mountOut, mountOutSize)) return true;
    // This process may lack SD permission: let Mocha (part of Aroma) unlock this client.
    if (Mocha_InitLibrary() == MOCHA_RESULT_SUCCESS) {
        g_sd_mocha_status = Mocha_UnlockFSClient(cli);
        Mocha_DeInitLibrary();
    } else {
        g_sd_mocha_status = 1000;
    }
    if (mount_sd(cli, blk, mountOut, mountOutSize)) return true;
    // Mounted elsewhere in this process already? The usual path still works then.
    snprintf(mountOut, mountOutSize, "/vol/external01");
    FSStat st;
    return FSGetStat(cli, blk, "/vol/external01/wiiu", &st, FS_ERROR_FLAG_ALL) == FS_STATUS_OK;
}

bool sd_begin(SdSession &s) {
    memset(&s, 0, sizeof(s));
    if (FSAddClient(&s.cli, FS_ERROR_FLAG_ALL) != FS_STATUS_OK) return false;
    FSInitCmdBlock(&s.blk);
    s.open = true;
    if (!unlock_and_mount(&s.cli, &s.blk, s.mount, sizeof(s.mount))) {
        sd_end(s);
        return false;
    }
    return true;
}

void sd_end(SdSession &s) {
    if (!s.open) return;
    FSDelClient(&s.cli, FS_ERROR_FLAG_ALL);
    s.open = false;
}

void sd_path(SdSession &s, const char *rel, char *out, int outSize) {
    snprintf(out, outSize, "%s/%s", s.mount, rel);
}

int sd_read_small(SdSession &s, const char *rel, char *buf, int max) {
    char p[256];
    sd_path(s, rel, p, sizeof(p));
    FSFileHandle h;
    if (FSOpenFile(&s.cli, &s.blk, p, "r", &h, FS_ERROR_FLAG_ALL) != FS_STATUS_OK) return -1;
    int want = max - 1 < (int) sizeof(s.buf) ? max - 1 : (int) sizeof(s.buf);
    FSStatus n = FSReadFile(&s.cli, &s.blk, s.buf, 1, want, h, 0, FS_ERROR_FLAG_ALL);
    FSCloseFile(&s.cli, &s.blk, h, FS_ERROR_FLAG_ALL);
    if (n < 0) return -1;
    memcpy(buf, s.buf, n);
    buf[n] = '\0';
    return n;
}

bool sd_write_small(SdSession &s, const char *rel, const char *data, int len) {
    if (len > (int) sizeof(s.buf)) return false;
    char p[256];
    sd_path(s, rel, p, sizeof(p));
    FSFileHandle h;
    if (FSOpenFile(&s.cli, &s.blk, p, "w", &h, FS_ERROR_FLAG_ALL) != FS_STATUS_OK) return false;
    memcpy(s.buf, data, len);
    FSStatus n = FSWriteFile(&s.cli, &s.blk, s.buf, 1, len, h, 0, FS_ERROR_FLAG_ALL);
    FSCloseFile(&s.cli, &s.blk, h, FS_ERROR_FLAG_ALL);
    return n == len;
}

bool sd_exists(SdSession &s, const char *rel, uint32_t *size) {
    char p[256];
    sd_path(s, rel, p, sizeof(p));
    FSStat st;
    if (FSGetStat(&s.cli, &s.blk, p, &st, FS_ERROR_FLAG_ALL) != FS_STATUS_OK) return false;
    if (size) *size = st.size;
    return true;
}

bool sd_remove(SdSession &s, const char *rel) {
    char p[256];
    sd_path(s, rel, p, sizeof(p));
    return FSRemove(&s.cli, &s.blk, p, FS_ERROR_FLAG_ALL) == FS_STATUS_OK;
}

bool sd_rename(SdSession &s, const char *relFrom, const char *relTo) {
    char a[256], b[256];
    sd_path(s, relFrom, a, sizeof(a));
    sd_path(s, relTo, b, sizeof(b));
    FSRemove(&s.cli, &s.blk, b, FS_ERROR_FLAG_ALL); // replace an older copy
    return FSRename(&s.cli, &s.blk, a, b, FS_ERROR_FLAG_ALL) == FS_STATUS_OK;
}

void sd_mkdirs(SdSession &s, const char *relDir) {
    char p[256];
    sd_path(s, relDir, p, sizeof(p));
    size_t base = strlen(s.mount) + 1;
    for (size_t i = base; ; i++) {
        if (p[i] == '/' || p[i] == '\0') {
            char c = p[i];
            p[i]   = '\0';
            FSMakeDir(&s.cli, &s.blk, p, FS_ERROR_FLAG_ALL); // "exists" is fine
            p[i] = c;
            if (c == '\0') break;
        }
    }
}

bool sd_open_write(SdSession &s, const char *rel, FSFileHandle *h) {
    char p[256];
    sd_path(s, rel, p, sizeof(p));
    return FSOpenFile(&s.cli, &s.blk, p, "w", h, FS_ERROR_FLAG_ALL) == FS_STATUS_OK;
}

bool sd_write_chunk(SdSession &s, FSFileHandle h, const void *alignedBuf, uint32_t len) {
    return FSWriteFile(&s.cli, &s.blk, (uint8_t *) alignedBuf, 1, len, h, 0, FS_ERROR_FLAG_ALL) == (FSStatus) len;
}

void sd_close(SdSession &s, FSFileHandle h) {
    FSCloseFile(&s.cli, &s.blk, h, FS_ERROR_FLAG_ALL);
}

bool sd_open_read(SdSession &s, const char *rel, FSFileHandle *h, uint32_t *size) {
    char p[256];
    sd_path(s, rel, p, sizeof(p));
    if (FSOpenFile(&s.cli, &s.blk, p, "r", h, FS_ERROR_FLAG_ALL) != FS_STATUS_OK) return false;
    if (size) {
        FSStat st;
        *size = FSGetStatFile(&s.cli, &s.blk, *h, &st, FS_ERROR_FLAG_ALL) == FS_STATUS_OK ? st.size : 0;
    }
    return true;
}

int sd_read_at(SdSession &s, FSFileHandle h, uint32_t off, void *out, int len) {
    // Small reads through the session buffer (big direct reads hung inside the eShop).
    int total = 0;
    while (total < len) {
        int want = len - total < (int) sizeof(s.buf) ? len - total : (int) sizeof(s.buf);
        FSStatus n = FSReadFileWithPos(&s.cli, &s.blk, s.buf, 1, want, off + total, h, 0, FS_ERROR_FLAG_ALL);
        if (n <= 0) break;
        memcpy((uint8_t *) out + total, s.buf, n);
        total += n;
        if (n < want) break;
    }
    return total;
}

int sd_list_json(SdSession &s, const char *relDir, const char *ext, char *out, int outSize) {
    char p[256];
    sd_path(s, relDir, p, sizeof(p));
    int used = 0, count = 0;
    out[0]   = '\0';
    FSDirectoryHandle d;
    if (FSOpenDir(&s.cli, &s.blk, p, &d, FS_ERROR_FLAG_ALL) != FS_STATUS_OK) return 0;
    FSDirectoryEntry e;
    size_t el = strlen(ext);
    while (FSReadDir(&s.cli, &s.blk, d, &e, FS_ERROR_FLAG_ALL) == FS_STATUS_OK) {
        size_t nl = strlen(e.name);
        if (nl <= el + 1 || strcmp(e.name + nl - el, ext) != 0 || e.name[nl - el - 1] != '.') continue;
        bool safe = true;
        for (size_t i = 0; i < nl; i++) {
            char c = e.name[i];
            if (c == '"' || c == '\\' || (unsigned char) c < 0x20) safe = false;
        }
        if (!safe) continue;
        int n = snprintf(out + used, outSize - used, "%s\"%.*s\"", count ? "," : "", (int) (nl - el - 1), e.name);
        if (n <= 0 || used + n >= outSize) break;
        used += n;
        count++;
    }
    FSCloseDir(&s.cli, &s.blk, d, FS_ERROR_FLAG_ALL);
    return count;
}

int sd_scan_json(SdSession &s, const char *relDir, int depth, bool listDirs, char *out, int *used, int outSize, int count) {
    char p[256];
    sd_path(s, relDir, p, sizeof(p));
    FSDirectoryHandle d;
    if (FSOpenDir(&s.cli, &s.blk, p, &d, FS_ERROR_FLAG_ALL) != FS_STATUS_OK) return count;
    static FSDirectoryEntry e[3]; // one per depth level (no recursion deeper than 2)
    FSDirectoryEntry &en = e[depth < 0 ? 0 : (depth > 2 ? 2 : depth)];
    while (FSReadDir(&s.cli, &s.blk, d, &en, FS_ERROR_FLAG_ALL) == FS_STATUS_OK) {
        if (en.name[0] == '.' && (en.name[1] == '\0' || (en.name[1] == '.' && en.name[2] == '\0'))) continue;
        bool safe = true;
        for (const char *c = en.name; *c; c++) if (*c == '"' || *c == '\\' || (unsigned char) *c < 0x20) safe = false;
        if (!safe) continue;
        bool dir = (en.info.flags & FS_STAT_DIRECTORY) != 0;
        if (!dir || listDirs) {
            int n = snprintf(out + *used, outSize - *used, "%s\"%s/%s%s\"", count ? "," : "", relDir, en.name, dir ? "/" : "");
            if (n <= 0 || *used + n >= outSize) break;
            *used += n;
            count++;
        }
        if (dir && depth > 0) {
            char sub[256];
            snprintf(sub, sizeof(sub), "%s/%s", relDir, en.name);
            count = sd_scan_json(s, sub, depth - 1, listDirs, out, used, outSize, count);
        }
    }
    FSCloseDir(&s.cli, &s.blk, d, FS_ERROR_FLAG_ALL);
    return count;
}

bool sd_mount_on(FSClient *client, char *mountOut, int mountOutSize) {
    FSCmdBlock blk __attribute__((aligned(0x40)));
    FSInitCmdBlock(&blk);
    mountOut[0] = '\0';
    return unlock_and_mount(client, &blk, mountOut, mountOutSize);
}

bool sd_unlock(SdSession &s) {
    if (Mocha_InitLibrary() != MOCHA_RESULT_SUCCESS) return false;
    bool ok = Mocha_UnlockFSClient(&s.cli) == MOCHA_RESULT_SUCCESS;
    Mocha_DeInitLibrary();
    return ok;
}

int sd_read_abs(SdSession &s, const char *absPath, void *alignedBuf, int max) {
    FSFileHandle h;
    if (FSOpenFile(&s.cli, &s.blk, absPath, "r", &h, FS_ERROR_FLAG_ALL) != FS_STATUS_OK) return -1;
    // Small reads through the session's own buffer (big direct reads hung inside the eShop).
    int total = 0;
    while (total < max) {
        int want = max - total < (int) sizeof(s.buf) ? max - total : (int) sizeof(s.buf);
        FSStatus n = FSReadFile(&s.cli, &s.blk, s.buf, 1, want, h, 0, FS_ERROR_FLAG_ALL);
        if (n <= 0) break;
        memcpy((uint8_t *) alignedBuf + total, s.buf, n);
        total += n;
        if (n < want) break;
    }
    FSCloseFile(&s.cli, &s.blk, h, FS_ERROR_FLAG_ALL);
    return total;
}

// ---------------------------------------------------------------------------
// Diagnostics stay in memory only: the eShop can be killed at any instant, and an SD write cut
// that way froze the next launch on the Wii U loading screen. The Wii U Menu writes the text to
// wiiu/eshop-u-diag.txt when it gets the screen back (diag_text).
// A tiny spin lock instead of an OSMutex: a thread killed with the eShop can leave it held, and
// diag_reset simply clears it on the next launch.
static volatile int s_diagLock = 0;
static char s_diagText[0x1800];
static int s_diagLen = 0;
static volatile uint32_t s_diagSerial = 0; // changes on every new line

void diag_reset() {
    __atomic_store_n(&s_diagLock, 0, __ATOMIC_SEQ_CST);
    s_diagLen     = 0;
    s_diagText[0] = '\0';
    s_diagSerial  = s_diagSerial + 1;
}

const char *diag_text(int *len, uint32_t *serial) {
    if (len) *len = s_diagLen;
    if (serial) *serial = s_diagSerial;
    return s_diagText;
}

void diag(const char *fmt, ...) {
    for (int i = 0; __atomic_exchange_n(&s_diagLock, 1, __ATOMIC_SEQ_CST); i++) {
        if (i > 200) return; // never block a caller for a log line
        OSSleepTicks(OSMillisecondsToTicks(1));
    }
    if (s_diagLen > (int) sizeof(s_diagText) - 200) { __atomic_store_n(&s_diagLock, 0, __ATOMIC_SEQ_CST); return; } // full
    OSCalendarTime ct;
    OSTicksToCalendarTime(OSGetTime(), &ct);
    int n = snprintf(s_diagText + s_diagLen, sizeof(s_diagText) - s_diagLen, "[%02d:%02d:%02d] ", ct.tm_hour, ct.tm_min, ct.tm_sec);
    if (n > 0 && s_diagLen + n < (int) sizeof(s_diagText)) s_diagLen += n;
    va_list a;
    va_start(a, fmt);
    n = vsnprintf(s_diagText + s_diagLen, sizeof(s_diagText) - s_diagLen - 1, fmt, a);
    va_end(a);
    if (n > 0) s_diagLen += n < (int) sizeof(s_diagText) - s_diagLen - 2 ? n : (int) sizeof(s_diagText) - s_diagLen - 2;
    s_diagText[s_diagLen++] = '\n';
    s_diagText[s_diagLen]   = '\0';
    s_diagSerial            = s_diagSerial + 1;
    __atomic_store_n(&s_diagLock, 0, __ATOMIC_SEQ_CST);
}
