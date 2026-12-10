#include "local_server.h"
#include "config.h"
#include "i18n.h"
#include "news_watch.h"
#include "assets.h"
#include "https.h"
#include "sdfs.h"
#include "sha256.h"
#include "md5.h"
#include "zipinst.h"
#include "eshop_nusspli.h"

#include <coreinit/cache.h>
#include <coreinit/debug.h>
#include <coreinit/event.h>
#include <coreinit/mutex.h>
#include <coreinit/mcp.h>
#include <coreinit/thread.h>
#include <coreinit/time.h>
#include <nn/act.h>
#include <nsysnet/_netdb.h>
#include <nsysnet/_socket.h>

#include <cstdio>
#include <mocha/mocha.h>
#include <sys/stat.h>
#include <notifications/notifications.h>
#include <dirent.h>
#include <cstdarg>
#include <cstdlib>
#include <cstring>
#include <strings.h>

volatile int g_srv_state = 0;
static bool s_proxy = false;

static volatile bool s_closing = false; // the eShop is shutting its sockets down (socket_lib_finish)
#pragma weak eshop_nus_init
#pragma weak eshop_nus_shutdown
#pragma weak eshop_nus_enqueue
#pragma weak eshop_nus_cancel
#pragma weak eshop_nus_retry
static bool s_nusReady = false;
static volatile uint32_t s_nusCancelIds[16] = {0};
static uint32_t s_nusInstance = 0;
static OSMutex s_nusStatusMutex;
static EShopNusStatus s_nusStatus[32];
static bool s_nusStatusUsed[32] = {false};
static uint32_t s_nusStatusNextTerminal = 0;
static int hexv(char ch);

static void nus_host_log(void *, int level, const char *message) {
    diag("NUSspli[%d]: %s", level, message ? message : "");
}
static bool nus_host_cancel(void *, uint32_t queue_id) {
    if (!queue_id) return false;
    for (unsigned i = 0; i < 16; ++i)
        if (__atomic_load_n(&s_nusCancelIds[i], __ATOMIC_SEQ_CST) == queue_id) return true;
    return false;
}
static bool nus_host_cancel_set(uint32_t queue_id) {
    if (!queue_id) return false;
    for (unsigned i = 0; i < 16; ++i) {
        uint32_t expected = 0;
        if (__atomic_compare_exchange_n(&s_nusCancelIds[i], &expected, queue_id, false,
                                        __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST)) return true;
        if (expected == queue_id) return true;
    }
    return false;
}
static void nus_host_cancel_clear(uint32_t queue_id) {
    if (!queue_id) return;
    for (unsigned i = 0; i < 16; ++i) {
        uint32_t expected = queue_id;
        __atomic_compare_exchange_n(&s_nusCancelIds[i], &expected, 0, false,
                                    __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
    }
}
static bool nus_host_applet_running(void *) {
    return !s_closing && __atomic_load_n(&s_nusInstance, __ATOMIC_SEQ_CST) ==
                         __atomic_load_n(&g_es_instance, __ATOMIC_SEQ_CST);
}
static bool nus_status_is_terminal(EShopNusState state) {
    return state == ESHOP_NUS_DOWNLOADED || state == ESHOP_NUS_DONE ||
           state == ESHOP_NUS_FAILED || state == ESHOP_NUS_CANCELLED;
}
static void nus_host_status(void *, const EShopNusStatus *status) {
    if (!status || !status->queue_id) return;
    OSLockMutex(&s_nusStatusMutex);
    int slot = -1;
    for (unsigned i = 0; i < 32; ++i) {
        if (s_nusStatusUsed[i] && s_nusStatus[i].queue_id == status->queue_id) {
            slot = (int)i;
            break;
        }
    }
    if (slot < 0) {
        /* Prefer an unused slot; never evict a job that is still in progress. */
        for (unsigned i = 0; i < 32; ++i) {
            if (!s_nusStatusUsed[i]) { slot = (int)i; break; }
        }
    }
    if (slot < 0) {
        /* Recycle only terminal history, rotating to spread out evictions. */
        for (unsigned n = 0; n < 32; ++n) {
            unsigned i = (s_nusStatusNextTerminal + n) % 32;
            if (nus_status_is_terminal(s_nusStatus[i].state)) {
                slot = (int)i;
                s_nusStatusNextTerminal = (i + 1) % 32;
                break;
            }
        }
    }
    if (slot < 0) {
        OSUnlockMutex(&s_nusStatusMutex);
        diag("NUSspli: status snapshot full; preserving active jobs");
        return;
    }
    s_nusStatusUsed[slot] = true;
    s_nusStatus[slot] = *status;
    OSUnlockMutex(&s_nusStatusMutex);
}
static void nus_host_progress(void *, uint32_t queue_id,
                            uint64_t bytes_done, uint64_t bytes_total) {
    if (!queue_id) return;
    OSLockMutex(&s_nusStatusMutex);
    for (unsigned i = 0; i < 32; ++i) {
        if (!s_nusStatusUsed[i] || s_nusStatus[i].queue_id != queue_id) continue;
        EShopNusStatus *st = &s_nusStatus[i];
        if (nus_status_is_terminal(st->state)) break;
        st->bytes_total = bytes_total;
        uint64_t bounded = bytes_total && bytes_done > bytes_total ? bytes_total : bytes_done;
        if (bounded > st->bytes_done) st->bytes_done = bounded;
        if (st->state == ESHOP_NUS_QUEUED || st->state == ESHOP_NUS_METADATA)
            st->state = ESHOP_NUS_DOWNLOADING;
        break;
    }
    OSUnlockMutex(&s_nusStatusMutex);
}
static bool nus_host_status_get(uint32_t queue_id, EShopNusStatus *out) {
    if (!queue_id || !out) return false;
    bool found = false;
    OSLockMutex(&s_nusStatusMutex);
    for (unsigned i = 0; i < 32; ++i) {
        if (s_nusStatusUsed[i] && s_nusStatus[i].queue_id == queue_id) {
            *out = s_nusStatus[i];
            found = true;
            break;
        }
    }
    OSUnlockMutex(&s_nusStatusMutex);
    return found;
}

static bool nus_engine_init() {
    if (s_nusReady) return nus_host_applet_running(nullptr);
    if (!eshop_nus_init || !eshop_nus_enqueue ||
        !eshop_nus_cancel || !eshop_nus_retry) return false;
    EShopNusHost host;
    memset(&host, 0, sizeof(host));
    host.log = nus_host_log;
    host.cancel_requested = nus_host_cancel;
    host.applet_running = nus_host_applet_running;
    host.status_changed = nus_host_status;
    host.progress_changed = nus_host_progress;
    __atomic_store_n(&s_nusInstance, __atomic_load_n(&g_es_instance, __ATOMIC_SEQ_CST), __ATOMIC_SEQ_CST);
    s_nusReady = eshop_nus_init(&host);
    if (!s_nusReady) __atomic_store_n(&s_nusInstance, 0, __ATOMIC_SEQ_CST);
    return s_nusReady;
}
static bool valid_title_id(const char *id) {
    if (!id || strlen(id) != 16) return false;
    for (int i = 0; i < 16; ++i) if (hexv(id[i]) < 0) return false;
    return true;
}
static bool valid_title_name(const char *name) {
    if (!name || !name[0]) return false;
    size_t length = strlen(name);
    if (length >= 128) return false;
    for (size_t i = 0; i < length; ++i) {
        unsigned char c = (unsigned char) name[i];
        if (c < 0x20 || c == 0x7f) return false;
    }
    return true;
}

// Queue IDs are opaque positive 32-bit values. Reject signs, whitespace,
// trailing junk, zero, and overflow instead of letting strtoul wrap them.
static bool parse_nus_queue_id(const char *text, uint32_t *out) {
    if (!text || !text[0] || !out) return false;
    uint32_t value = 0;
    for (const char *p = text; *p; ++p) {
        if (*p < '0' || *p > '9') return false;
        uint32_t digit = (uint32_t) (*p - '0');
        if (value > (UINT32_MAX - digit) / 10) return false;
        value = value * 10 + digit;
    }
    if (value == 0) return false;
    *out = value;
    return true;
}

static char s_user[nn::act::AccountIdSize + 1] = "";

// ---------------------------------------------------------------------------
// Threads (static memory: the plugin's memory is visible from the eShop process)
// ---------------------------------------------------------------------------
static OSThread s_srvThread __attribute__((aligned(16)));
static uint8_t s_srvStack[0x8000] __attribute__((aligned(16)));
static OSThread s_dlThread __attribute__((aligned(16)));
static uint8_t s_dlStack[0x8000] __attribute__((aligned(16)));

static SdSession s_srvSd; // used only by the server thread
static SdSession s_dlSd;  // used only by the download thread

static bool start_thread(OSThread *t, uint8_t *stack, uint32_t size, OSThreadEntryPointFn fn, const char *name) {
    memset(t, 0, sizeof(*t));
    if (!OSCreateThread(t, fn, 0, nullptr, stack + size, size, 12,
                        (OSThreadAttributes) (OS_THREAD_ATTRIB_AFFINITY_ANY | OS_THREAD_ATTRIB_DETACHED))) {
        return false;
    }
    OSSetThreadName(t, name);
    OSResumeThread(t);
    return true;
}

// ---------------------------------------------------------------------------
// Helpers
// ---------------------------------------------------------------------------
static bool send_all(int s, const void *data, int len) {
    const char *p = (const char *) data;
    while (len > 0) {
        int n = RPLWRAP(send)(s, p, len, 0);
        if (n <= 0) return false;
        p += n;
        len -= n;
    }
    return true;
}

static void reply(int c, int code, const char *type, const void *body, int len) {
    char h[320];
    int n = snprintf(h, sizeof(h),
                     "HTTP/1.0 %d %s\r\nContent-Type: %s\r\nContent-Length: %d\r\n"
                     "Access-Control-Allow-Origin: *\r\nCache-Control: no-store\r\nConnection: close\r\n\r\n",
                     code, code == 200 ? "OK" : "Error", type, len);
    send_all(c, h, n);
    if (len > 0) send_all(c, body, len);
}

static void reply_cached_asset(int c, const char *type, const void *body, int len) {
    char h[320];
    int n = snprintf(h, sizeof(h),
                     "HTTP/1.0 200 OK\r\nContent-Type: %s\r\nContent-Length: %d\r\n"
                     "Access-Control-Allow-Origin: *\r\nCache-Control: public, max-age=86400\r\nConnection: close\r\n\r\n",
                     type, len);
    send_all(c, h, n);
    if (len > 0) send_all(c, body, len);
}

static void reply_json(int c, const char *json) { reply(c, 200, "application/json", json, (int) strlen(json)); }

static int hexv(char ch) {
    if (ch >= '0' && ch <= '9') return ch - '0';
    if (ch >= 'a' && ch <= 'f') return ch - 'a' + 10;
    if (ch >= 'A' && ch <= 'F') return ch - 'A' + 10;
    return -1;
}

// Value of ?key= in the query string, URL-decoded. Returns false if missing or too long.
static bool qparam(const char *query, const char *key, char *out, int outSize) {
    size_t kl = strlen(key);
    const char *p = query;
    while (p && *p) {
        if (strncmp(p, key, kl) == 0 && p[kl] == '=') {
            p += kl + 1;
            int n = 0;
            while (*p && *p != '&') {
                char ch = *p++;
                if (ch == '+') ch = ' ';
                else if (ch == '%' && hexv(p[0]) >= 0 && hexv(p[1]) >= 0) {
                    ch = (char) (hexv(p[0]) * 16 + hexv(p[1]));
                    p += 2;
                }
                if (n >= outSize - 1) return false;
                out[n++] = ch;
            }
            out[n] = '\0';
            return true;
        }
        p = strchr(p, '&');
        if (p) p++;
    }
    return false;
}

// Only plain names: letters, digits, . _ - (no paths).
static bool safe_name(const char *s, int maxLen) {
    int n = 0;
    for (; s[n]; n++) {
        char c = s[n];
        bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-';
        if (!ok || n >= maxLen) return false;
    }
    return n > 0 && s[0] != '.';
}

static bool ends_with(const char *s, const char *suf) {
    size_t a = strlen(s), b = strlen(suf);
    return a >= b && strcmp(s + a - b, suf) == 0;
}

// dest + file -> path relative to the SD root. Only Aroma plugins (.wps) and apps (.wuhb / .rpx).
static char s_dlWupDir[40]; // dest "wup": sd:/install/<this>/

static bool dest_path(const char *dest, const char *file, char *dirOut, int dirSize, char *pathOut, int pathSize) {
    if (!safe_name(file, 64)) return false;
    if (strcmp(dest, "plugin-update") == 0 && strcmp(file, "eshop-u.wps") == 0) {
        snprintf(dirOut, dirSize, "wiiu/eshop-u/update");
        snprintf(pathOut, pathSize, "wiiu/eshop-u/update/eshop-u.wps");
        return true;
    }
    if (strcmp(dest, "wup") == 0) {
        if (!safe_name(s_dlWupDir, 32)) return false;
        if (!(ends_with(file, ".tmd") || ends_with(file, ".tik") || ends_with(file, ".cert") || ends_with(file, ".app") ||
              ends_with(file, ".h3")))
            return false;
        snprintf(dirOut, dirSize, "install/%s", s_dlWupDir);
        snprintf(pathOut, pathSize, "install/%s/%s", s_dlWupDir, file);
        return true;
    }
    const char *dir = nullptr;
    if (strcmp(dest, "plugins") == 0 && ends_with(file, ".wps")) dir = "wiiu/environments/aroma/plugins";
    else if (strcmp(dest, "apps") == 0 && (ends_with(file, ".wuhb") || ends_with(file, ".rpx"))) dir = "wiiu/apps";
    if (!dir) return false;
    snprintf(dirOut, dirSize, "%s", dir);
    snprintf(pathOut, pathSize, "%s/%s", dir, file);
    return true;
}

// ---------------------------------------------------------------------------
// Download (own thread, one at a time)
// ---------------------------------------------------------------------------
enum { DL_IDLE = 0, DL_CONNECT, DL_GET, DL_VERIFY, DL_DONE, DL_ERROR, DL_EXTRACT, DL_CANCELING, DL_CANCELLED };
// Homebrew App Store (https://hb-app.store): its Wii U CDN also answers plain HTTP.
#define HBAS_HOST "wiiu.cdn.fortheusers.org"
#define TMP_DIR_REL "wiiu/eshop-u/tmp"
static volatile bool s_dlZip = false;
static char s_dlPkg[72], s_dlVer[32], s_dlMd5[40];
static volatile int s_dlState = DL_IDLE;
static volatile int s_dlSocket = -1;
static volatile uint32_t s_dlGot = 0, s_dlTotal = 0;
static char s_dlErr[64];
static char s_dlUrl[256], s_dlDest[16], s_dlFile[72], s_dlSha[72];
static uint8_t s_chunk[0x10000] __attribute__((aligned(0x40)));

static bool dl_canceling() { return s_dlState == DL_CANCELING; }

static bool dl_transition(int from, int to) {
    return __sync_val_compare_and_swap(&s_dlState, from, to) == from;
}

static void dl_close_socket() {
    int s = __sync_lock_test_and_set(&s_dlSocket, -1);
    if (s >= 0) RPLWRAP(socketclose)(s);
}

static void dl_fail(const char *msg) {
    int state = s_dlState;
    if (state == DL_CANCELING) {
        s_dlErr[0] = '\0';
        dl_transition(DL_CANCELING, DL_CANCELLED);
    } else {
        snprintf(s_dlErr, sizeof(s_dlErr), "%s", msg);
        if ((state == DL_CONNECT || state == DL_GET) && !dl_transition(state, DL_ERROR)) {
            if (dl_transition(DL_CANCELING, DL_CANCELLED)) { s_dlErr[0] = '\0'; return; }
        }
        s_dlState = DL_ERROR;
    }
}

static int dl_main(int, const char **) {
    // URL already checked: http://<host>[:port]/<path>
    const char *hp = s_dlUrl + 7;
    const char *slash = strchr(hp, '/');
    char host[64], hostport[64];
    int hl = slash ? (int) (slash - hp) : 0;
    if (hl <= 0 || hl >= (int) sizeof(host)) { dl_fail("url"); return 0; }
    memcpy(host, hp, hl);
    host[hl] = '\0';
    memcpy(hostport, host, hl + 1);
    int port = 80;
    char *colon = strchr(host, ':');
    if (colon) { *colon = '\0'; port = atoi(colon + 1); }

    struct sockaddr_in a;
    memset(&a, 0, sizeof(a));
    a.sin_family = AF_INET;
    a.sin_port   = htons(port);
    if (RPLWRAP(inet_pton)(AF_INET, host, &a.sin_addr) != 1) {
        struct hostent *he = RPLWRAP(gethostbyname)(host);
        if (!he || !he->h_addr_list || !he->h_addr_list[0]) { dl_fail("dns"); return 0; }
        memcpy(&a.sin_addr, he->h_addr_list[0], 4);
    }
    if (dl_canceling()) { dl_fail("cancelled"); return 0; }
    int s = RPLWRAP(socket)(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s < 0) { dl_fail("socket"); return 0; }
    __sync_lock_test_and_set(&s_dlSocket, s);
    if (dl_canceling()) { dl_close_socket(); dl_fail("cancelled"); return 0; }
    if (RPLWRAP(connect)(s, (struct sockaddr *) &a, sizeof(a)) < 0) { dl_close_socket(); dl_fail("connect"); return 0; }
    if (dl_canceling()) { dl_close_socket(); dl_fail("cancelled"); return 0; }

    char req[400];
    int rl = snprintf(req, sizeof(req), "GET %s HTTP/1.0\r\nHost: %s\r\nUser-Agent: eShop-U/12 (Wii U)\r\nConnection: close\r\n\r\n",
                      slash, hostport);
    if (!send_all(s, req, rl)) { dl_close_socket(); dl_fail("send"); return 0; }

    // Headers
    if (!dl_transition(DL_CONNECT, DL_GET)) { dl_close_socket(); dl_fail("cancelled"); return 0; }
    int have = 0, body = -1;
    while (have < (int) sizeof(s_chunk) - 1) {
        if (dl_canceling()) break;
        int n = RPLWRAP(recv)(s, s_chunk + have, sizeof(s_chunk) - 1 - have, 0);
        if (n <= 0) break;
        have += n;
        s_chunk[have] = 0;
        char *e = strstr((char *) s_chunk, "\r\n\r\n");
        if (e) { body = (int) (e - (char *) s_chunk) + 4; break; }
    }
    if (dl_canceling()) { dl_close_socket(); dl_fail("cancelled"); return 0; }
    if (body < 0) { dl_close_socket(); dl_fail("http"); return 0; }
    int status = 0;
    sscanf((char *) s_chunk, "HTTP/%*d.%*d %d", &status);
    if (status != 200) {
        snprintf(s_dlErr, sizeof(s_dlErr), "http %d", status);
        dl_close_socket();
        if (!dl_transition(DL_GET, DL_ERROR)) dl_fail("cancelled");
        return 0;
    }
    const char *cl = strstr((char *) s_chunk, "Content-Length:");
    if (!cl) cl = strstr((char *) s_chunk, "content-length:");
    if (cl) s_dlTotal = (uint32_t) strtoul(cl + 15, nullptr, 10);

    char dir[64], rel[160], part[180];
    if (s_dlZip) {
        snprintf(dir, sizeof(dir), "%s", TMP_DIR_REL);
        snprintf(rel, sizeof(rel), "%s/%s.zip", TMP_DIR_REL, s_dlPkg);
    } else if (!dest_path(s_dlDest, s_dlFile, dir, sizeof(dir), rel, sizeof(rel))) { dl_close_socket(); dl_fail("dest"); return 0; }
    snprintf(part, sizeof(part), "%s.part", rel);
    if (dl_canceling()) { dl_close_socket(); dl_fail("cancelled"); return 0; }
    if (!sd_begin(s_dlSd)) { dl_close_socket(); dl_fail("sd"); return 0; }
    sd_mkdirs(s_dlSd, dir);
    FSFileHandle fh;
    if (!sd_open_write(s_dlSd, part, &fh)) { sd_end(s_dlSd); dl_close_socket(); dl_fail("sd-open"); return 0; }

    Sha256 sha;
    sha256_init(sha);
    Md5 md5;
    md5_init(md5);
    // Body bytes already received go to the front of the buffer.
    int fill = have - body;
    memmove(s_chunk, s_chunk + body, fill);
    bool ok = true;
    for (;;) {
        int n = 0;
        if (dl_canceling()) { ok = false; break; }
        if (s_closing) { ok = false; break; } // the eShop is closing: stop between chunks
        if (fill < (int) sizeof(s_chunk)) {
            n = RPLWRAP(recv)(s, s_chunk + fill, sizeof(s_chunk) - fill, 0);
            if (n > 0) fill += n;
        }
        if (fill == (int) sizeof(s_chunk) || (n <= 0 && fill > 0)) {
            if (s_dlZip) md5_update(md5, s_chunk, fill);
            else sha256_update(sha, s_chunk, fill);
            if (!sd_write_chunk(s_dlSd, fh, s_chunk, fill)) { ok = false; break; }
            s_dlGot = s_dlGot + fill;
            fill    = 0;
        }
        if (n <= 0) break;
    }
    dl_close_socket();
    sd_close(s_dlSd, fh);

    if (dl_canceling()) {
        sd_remove(s_dlSd, part);
        sd_end(s_dlSd);
        s_dlErr[0] = '\0';
        s_dlState = DL_CANCELLED;
        return 0;
    }
    if (!dl_transition(DL_GET, DL_VERIFY)) {
        sd_remove(s_dlSd, part);
        sd_end(s_dlSd);
        dl_fail("cancelled");
        return 0;
    }
    char hex[65], mhex[33];
    sha256_hex(sha, hex);
    md5_hex(md5, mhex);
    if (ok && s_dlTotal && s_dlGot != s_dlTotal) ok = false;
    if (ok && ((!s_dlZip && s_dlSha[0] && strcmp(hex, s_dlSha) != 0) || (s_dlZip && s_dlMd5[0] && strcmp(mhex, s_dlMd5) != 0))) {
        sd_remove(s_dlSd, part);
        sd_end(s_dlSd);
        dl_fail("sha");
        return 0;
    }
    if (!ok || !sd_rename(s_dlSd, part, rel)) {
        sd_remove(s_dlSd, part);
        sd_end(s_dlSd);
        dl_fail(ok ? "rename" : "write");
        return 0;
    }
    if (s_dlZip) {
        s_dlState = DL_EXTRACT;
        char err[32] = "";
        bool inst = zip_install(s_dlSd, rel, s_dlPkg, s_dlVer, err, sizeof(err), &s_dlGot, &s_dlTotal);
        sd_remove(s_dlSd, rel);
        sd_end(s_dlSd);
        if (!inst) { dl_fail(err); return 0; }
        s_dlState = DL_DONE;
        return 0;
    }
    sd_end(s_dlSd);
    s_dlState = DL_DONE;
    return 0;
}

// NUSspli queue API, kept separate from the Homebrew App Store /dl worker.
static void handle_nus_enqueue(int c, const char *q) {
    char titleId[20], titleName[128], version[40] = "", install[8] = "1", usb[8] = "0";
    if (!qparam(q, "title", titleId, sizeof(titleId)) || !valid_title_id(titleId)) {
        reply_json(c, "{\"ok\":0,\"err\":\"title_id\"}"); return;
    }
    if (!qparam(q, "name", titleName, sizeof(titleName)) || !valid_title_name(titleName)) {
        reply_json(c, "{\"ok\":0,\"err\":\"title_name\"}"); return;
    }
    qparam(q, "version", version, sizeof(version));
    qparam(q, "install", install, sizeof(install));
    qparam(q, "usb", usb, sizeof(usb));
    if (!nus_engine_init()) {
        const char *e = "{\"ok\":0,\"err\":\"engine_unavailable\"}";
        reply(c, 503, "application/json", e, (int) strlen(e)); return;
    }
    int id = eshop_nus_enqueue(titleId, titleName, version, strcmp(install, "0") != 0, strcmp(usb, "1") == 0);
    if (id < 0) { reply_json(c, "{\"ok\":0,\"err\":\"queue_rejected\"}"); return; }
    char out[96]; snprintf(out, sizeof(out), "{\"ok\":1,\"id\":%u}", (unsigned) id); reply_json(c, out);
}
static void handle_nus_status(int c, const char *q) {
    char value[20];
    uint32_t id = 0;
    if (!qparam(q, "id", value, sizeof(value)) || !parse_nus_queue_id(value, &id)) {
        reply_json(c, "{\"ok\":0,\"err\":\"id\"}"); return;
    }
    if (!nus_engine_init()) {
        const char *e = "{\"ok\":0,\"err\":\"engine_unavailable\"}";
        reply(c, 503, "application/json", e, (int) strlen(e)); return;
    }
    EShopNusStatus st; memset(&st, 0, sizeof(st));
    if (!nus_host_status_get(id, &st)) { reply_json(c, "{\"ok\":0,\"err\":\"not_found\"}"); return; }
    if (st.state == ESHOP_NUS_DONE || st.state == ESHOP_NUS_FAILED || st.state == ESHOP_NUS_CANCELLED)
        nus_host_cancel_clear(id);
    char out[320];
    snprintf(out, sizeof(out), "{\"ok\":1,\"id\":%u,\"state\":%u,\"position\":%u,\"files_done\":%u,\"files_total\":%u,\"bytes_done\":%llu,\"bytes_total\":%llu,\"eta\":%u}",
        (unsigned) st.queue_id, (unsigned) st.state, (unsigned) st.queue_position,
        (unsigned) st.files_done, (unsigned) st.files_total,
        (unsigned long long) st.bytes_done, (unsigned long long) st.bytes_total, (unsigned) st.eta_seconds);
    reply_json(c, out);
}
static void handle_nus_control(int c, const char *q, bool retry) {
    char value[20];
    uint32_t id = 0;
    if (!qparam(q, "id", value, sizeof(value)) || !parse_nus_queue_id(value, &id)) {
        reply_json(c, "{\"ok\":0,\"err\":\"id\"}"); return;
    }
    if (!nus_engine_init()) {
        const char *e = "{\"ok\":0,\"err\":\"engine_unavailable\"}";
        reply(c, 503, "application/json", e, (int) strlen(e)); return;
    }
    if (retry) {
        nus_host_cancel_clear(id);
        bool ok = eshop_nus_retry(id);
        reply_json(c, ok ? "{\"ok\":1}" : "{\"ok\":0,\"err\":\"rejected\"}");
        return;
    }
    if (!nus_host_cancel_set(id)) {
        reply_json(c, "{\"ok\":0,\"err\":\"cancel_capacity\"}");
        return;
    }
    bool ok = eshop_nus_cancel(id);
    if (!ok) nus_host_cancel_clear(id);
    reply_json(c, ok ? "{\"ok\":1}" : "{\"ok\":0,\"err\":\"rejected\"}");
}

static void handle_dl(int c, const char *q) {
    if (s_dlState == DL_CONNECT || s_dlState == DL_GET || s_dlState == DL_VERIFY || s_dlState == DL_EXTRACT || s_dlState == DL_CANCELING) {
        reply_json(c, "{\"ok\":0,\"err\":\"busy\"}");
        return;
    }
    dl_close_socket();
    char pkg[72];
    if (qparam(q, "pkg", pkg, sizeof(pkg))) {
        if (!safe_name(pkg, 64)) { reply_json(c, "{\"ok\":0,\"err\":\"params\"}"); return; }
        char tmp[40] = "";
        s_dlZip = true;
        snprintf(s_dlPkg, sizeof(s_dlPkg), "%s", pkg);
        snprintf(s_dlFile, sizeof(s_dlFile), "%s", pkg);
        snprintf(s_dlUrl, sizeof(s_dlUrl), "http://" HBAS_HOST "/zips/%s.zip", pkg);
        s_dlVer[0] = '\0';
        qparam(q, "ver", s_dlVer, sizeof(s_dlVer));
        s_dlMd5[0] = '\0';
        if (qparam(q, "md5", tmp, sizeof(tmp))) snprintf(s_dlMd5, sizeof(s_dlMd5), "%s", tmp);
        for (char *m = s_dlMd5; *m; m++) if (*m >= 'A' && *m <= 'F') *m = (char) (*m - 'A' + 'a');
        s_dlErr[0] = '\0';
        s_dlGot    = 0;
        s_dlTotal  = 0;
        s_dlState  = DL_CONNECT;
        if (!start_thread(&s_dlThread, s_dlStack, sizeof(s_dlStack), dl_main, "eShop-U download")) {
            dl_fail("thread");
            reply_json(c, "{\"ok\":0,\"err\":\"thread\"}");
            return;
        }
        reply_json(c, "{\"ok\":1}");
        return;
    }
    s_dlZip = false;
    char url[256], dest[16], file[72], sha[72] = "", tmpDir[64], tmpRel[160];
    s_dlWupDir[0] = '\0';
    qparam(q, "dir", s_dlWupDir, sizeof(s_dlWupDir));
    if (!qparam(q, "url", url, sizeof(url)) || !qparam(q, "dest", dest, sizeof(dest)) || !qparam(q, "file", file, sizeof(file)) ||
        !dest_path(dest, file, tmpDir, sizeof(tmpDir), tmpRel, sizeof(tmpRel))) {
        reply_json(c, "{\"ok\":0,\"err\":\"params\"}");
        return;
    }
    qparam(q, "sha", sha, sizeof(sha));
    // Only files from the store this plugin points to (server= / port= in eshop-u.ini).
    char prefix[96];
    if (g_cfg.port == 80) snprintf(prefix, sizeof(prefix), "http://%s/", g_cfg.host);
    else snprintf(prefix, sizeof(prefix), "http://%s:%d/", g_cfg.host, g_cfg.port);
    if (strncmp(url, "/__global__/", 12) == 0) { // global apps: from the global site
        char rel[256];
        snprintf(rel, sizeof(rel), "%s", url + 12);
        snprintf(url, sizeof(url), "http://" GLOBAL_HOST "/%s", rel);
        snprintf(prefix, sizeof(prefix), "http://" GLOBAL_HOST "/");
    } else if (url[0] == '/') { // relative to the store (page served through the proxy)
        char rel[256];
        snprintf(rel, sizeof(rel), "%s", url + 1);
        snprintf(url, sizeof(url), "%s%s", prefix, rel);
    }
    if (strncmp(url, prefix, strlen(prefix)) != 0 || strstr(url, "..")) {
        reply_json(c, "{\"ok\":0,\"err\":\"host\"}");
        return;
    }
    snprintf(s_dlUrl, sizeof(s_dlUrl), "%s", url);
    snprintf(s_dlDest, sizeof(s_dlDest), "%s", dest);
    snprintf(s_dlFile, sizeof(s_dlFile), "%s", file);
    snprintf(s_dlSha, sizeof(s_dlSha), "%s", sha);
    for (char *p = s_dlSha; *p; p++) if (*p >= 'A' && *p <= 'F') *p = (char) (*p - 'A' + 'a');
    s_dlErr[0] = '\0';
    s_dlGot    = 0;
    s_dlTotal  = (uint32_t) strtoul(qparam(q, "size", tmpRel, sizeof(tmpRel)) ? tmpRel : "0", nullptr, 10);
    s_dlState  = DL_CONNECT;
    if (!start_thread(&s_dlThread, s_dlStack, sizeof(s_dlStack), dl_main, "eShop-U download")) {
        dl_fail("thread");
        reply_json(c, "{\"ok\":0,\"err\":\"thread\"}");
        return;
    }
    reply_json(c, "{\"ok\":1}");
}

static void handle_status(int c) {
    static const char *names[] = {"idle", "connect", "download", "verify", "done", "error", "extract", "canceling", "cancelled"};
    char j[256];
    snprintf(j, sizeof(j), "{\"state\":\"%s\",\"got\":%u,\"total\":%u,\"file\":\"%s\",\"err\":\"%s\"}",
             names[s_dlState], (unsigned) s_dlGot, (unsigned) s_dlTotal, s_dlFile, s_dlErr);
    reply_json(c, j);
}

static void handle_cancel(int c) {
    int state = s_dlState;
    while (state == DL_CONNECT || state == DL_GET) {
        if (__sync_val_compare_and_swap(&s_dlState, state, DL_CANCELING) == state) {
            // Closing the active socket releases a blocked recv/connect; the download thread
            // removes its .part file before reporting the terminal cancelled state.
            dl_close_socket();
            reply_json(c, "{\"ok\":1}");
            return;
        }
        state = s_dlState;
    }
    reply_json(c, "{\"ok\":0,\"err\":\"not-cancellable\"}");
}

// ---------------------------------------------------------------------------
// SD helpers used by requests
// ---------------------------------------------------------------------------
static void handle_installed(int c, const char *q, bool remove) {
    char dest[16], file[72], dir[64], rel[160], pkg[72];
    if (qparam(q, "pkg", pkg, sizeof(pkg))) {
        if (!safe_name(pkg, 64) || !sd_begin(s_srvSd)) { reply_json(c, "{\"ok\":0,\"err\":\"params\"}"); return; }
        char ver[32] = "", j[128];
        if (remove) {
            bool r = zip_remove(s_srvSd, pkg);
            sd_end(s_srvSd);
            snprintf(j, sizeof(j), "{\"ok\":%d}", r ? 1 : 0);
        } else {
            bool there = zip_installed(s_srvSd, pkg, ver, sizeof(ver));
            sd_end(s_srvSd);
            for (char *v = ver; *v; v++) if (*v == '"' || *v == '\\' || (unsigned char) *v < 0x20) *v = '_';
            snprintf(j, sizeof(j), "{\"ok\":1,\"exists\":%d,\"ver\":\"%s\"}", there ? 1 : 0, ver);
        }
        reply_json(c, j);
        return;
    }
    if (!qparam(q, "dest", dest, sizeof(dest)) || !qparam(q, "file", file, sizeof(file)) ||
        !dest_path(dest, file, dir, sizeof(dir), rel, sizeof(rel))) {
        reply_json(c, "{\"ok\":0,\"err\":\"params\"}");
        return;
    }
    if (!sd_begin(s_srvSd)) { reply_json(c, "{\"ok\":0,\"err\":\"sd\"}"); return; }
    uint32_t size = 0;
    bool there = sd_exists(s_srvSd, rel, &size);
    bool removed = false;
    if (remove && there) removed = sd_remove(s_srvSd, rel);
    sd_end(s_srvSd);
    char j[96];
    if (remove) snprintf(j, sizeof(j), "{\"ok\":%d}", removed ? 1 : 0);
    else snprintf(j, sizeof(j), "{\"ok\":1,\"exists\":%d,\"size\":%u}", there ? 1 : 0, (unsigned) size);
    reply_json(c, j);
}

// Homebrew already on the SD (installed by any means), so the store can tell what is installed.
static void handle_sdscan(int c) {
    static char out[0x10000];
    int used = snprintf(out, sizeof(out), "{\"ok\":1,\"files\":[");
    int n = 0;
    if (sd_begin(s_srvSd)) {
        n = sd_scan_json(s_srvSd, "wiiu/apps", 1, false, out, &used, sizeof(out) - 8, n);
        n = sd_scan_json(s_srvSd, "wiiu/environments/aroma/plugins", 0, false, out, &used, sizeof(out) - 8, n);
        n = sd_scan_json(s_srvSd, "wiiu/environments/aroma/modules", 0, false, out, &used, sizeof(out) - 8, n);
        // Homebrew App Store's own install records (one folder per package)
        n = sd_scan_json(s_srvSd, "wiiu/apps/appstore/.get/packages", 0, true, out, &used, sizeof(out) - 8, n);
        n = sd_scan_json(s_srvSd, INSTALLED_DIR_REL, 0, false, out, &used, sizeof(out) - 8, n);
        sd_end(s_srvSd);
    }
    snprintf(out + used, sizeof(out) - used, "],\"n\":%d}", n);
    reply_json(c, out);
}

// Delete one file of a homebrew package (for programs installed outside this store). Only under wiiu/,
// never this plugin's own files. Empty parent folders are removed too.
static bool rm_path_ok(const char *p) {
    if (strncmp(p, "wiiu/", 5) != 0 || strstr(p, "..") || strstr(p, "//") || strstr(p, "eshop-u")) return false;
    for (const char *c = p; *c; c++) {
        unsigned char ch = (unsigned char) *c;
        if (ch < 0x20 || ch == '\\' || ch == ':' || ch == '*' || ch == '?' || ch == '"' || ch == '<' || ch == '>' || ch == '|') return false;
    }
    return strlen(p) > 5 && p[strlen(p) - 1] != '/';
}
static void handle_rmfile(int c, const char *q) {
    char rel[200];
    if (!qparam(q, "path", rel, sizeof(rel)) || !rm_path_ok(rel)) { reply_json(c, "{\"ok\":0,\"err\":\"params\"}"); return; }
    if (!sd_begin(s_srvSd)) { reply_json(c, "{\"ok\":0,\"err\":\"sd\"}"); return; }
    bool there = sd_exists(s_srvSd, rel, nullptr);
    bool ok = !there || sd_remove(s_srvSd, rel);
    // remove parent folders while they are empty (stop at wiiu/apps and the Aroma folders)
    for (int i = 0; ok && i < 3; i++) {
        char *sl = strrchr(rel, '/');
        if (!sl) break;
        *sl = '\0';
        if (strcmp(rel, "wiiu/apps") == 0 || strncmp(rel, "wiiu/environments", 17) == 0 || strchr(rel, '/') == strrchr(rel, '/')) break;
        if (!sd_remove(s_srvSd, rel)) break;
    }
    sd_end(s_srvSd);
    reply_json(c, ok ? "{\"ok\":1}" : "{\"ok\":0,\"err\":\"sd\"}");
}

static void handle_bgm(int c, const char *q) {
    char id[40];
    if (!qparam(q, "id", id, sizeof(id)) || !bgm_value_ok(id)) { reply_json(c, "{\"ok\":0,\"err\":\"id\"}"); return; }
    static char ini[0x1000], out[0x1100];
    bool ok = false;
    if (sd_begin(s_srvSd)) {
        int n = sd_read_small(s_srvSd, INI_REL, ini, sizeof(ini));
        if (n < 0) ini[0] = '\0';
        int m = ini_set(ini, "bgm", id, out, sizeof(out));
        ok = m > 0 && sd_write_small(s_srvSd, INI_REL, out, m);
        sd_end(s_srvSd);
    }
    if (ok) snprintf(g_cfg.bgm, sizeof(g_cfg.bgm), "%s", id);
    reply_json(c, ok ? "{\"ok\":1}" : "{\"ok\":0,\"err\":\"sd\"}");
}

static void handle_lang(int c, const char *q) {
    char id[8];
    if (!qparam(q, "id", id, sizeof(id))) { reply_json(c, "{\"ok\":0,\"err\":\"id\"}"); return; }
    int li = lang_index(id);
    if (li < 0) { reply_json(c, "{\"ok\":0,\"err\":\"id\"}"); return; }
    const char *code = lang_code(li);
    static char ini[0x1000], a[0x1100], b[0x1100];
    bool ok = false;
    if (sd_begin(s_srvSd)) {
        int n = sd_read_small(s_srvSd, INI_REL, ini, sizeof(ini));
        if (n < 0) ini[0] = '\0';
        int m = ini_set(ini, "lang", code, a, sizeof(a));
        if (m > 0) m = ini_set(a, "lang_ver", LANG_MIGRATION_VER, b, sizeof(b));
        ok = m > 0 && sd_write_small(s_srvSd, INI_REL, b, m);
        sd_end(s_srvSd);
    }
    if (ok) {
        snprintf(g_cfg.lang, sizeof(g_cfg.lang), "%s", code);
        snprintf(g_cfg.lang_ver, sizeof(g_cfg.lang_ver), "%s", LANG_MIGRATION_VER);
    }
    reply_json(c, ok ? "{\"ok\":1}" : "{\"ok\":0,\"err\":\"sd\"}");
}

static void handle_ping(int c) {
    static char music[700], j[1280];
    int count = 0;
    music[0] = '\0';
    bool sd = sd_begin(s_srvSd);
    if (sd) {
        count = sd_list_json(s_srvSd, MUSIC_DIR_REL, "bfstm", music, sizeof(music));
        sd_end(s_srvSd);
    }
    snprintf(j, sizeof(j),
             "{\"v\":\"1.4.4\",\"server\":\"%s\",\"port\":%d,\"user\":\"%s\",\"proxy\":%d,\"sd\":%d,\"mount\":%d,\"mocha\":%d,\"bgm\":\"%s\",\"lang\":\"%s\",\"clang\":\"%s\",\"season\":\"%s\",\"music\":[%s],\"nmusic\":%d,\"dl\":%d,\"assets\":%d}",
             g_cfg.host, g_cfg.port, s_user, s_proxy ? 1 : 0, sd ? 1 : 0, g_sd_mount_status, g_sd_mocha_status, g_cfg.bgm,
             lang_code(current_lang_idx()), console_lang_cached(), season_now(), music, count, s_dlState, assets_count());
    reply_json(c, j);
}

// Images: the console keeps the Mii portrait and each game's icon as uncompressed TGA.
// They are sent as 32-bit BMP, which the browser shows with transparency.
static uint8_t s_img[0x12000] __attribute__((aligned(0x40)));

static void send_tga_as_bmp(int c, const uint8_t *t, size_t size);

// The Mii is copied in the Wii U Menu (plugin context), never inside the eShop:
// calling nn::act from the eShop process crashed the console.
static uint8_t s_miiTga[0x12000] __attribute__((aligned(0x40)));
static volatile uint32_t s_miiLen = 0;
static volatile uint32_t s_pid = 0;  // principal id of the current account
static char s_miiName[48] = "";       // its Mii name, UTF-8

int local_server_cache_mii() {
    size_t size = 0;
    if (!nn::act::Initialize().IsSuccess()) return -1;
    bool got = nn::act::GetMiiImageEx(&size, s_miiTga, sizeof(s_miiTga), 0, nn::act::GetSlotNo()).IsSuccess();
    char id[nn::act::AccountIdSize] = "";
    if (nn::act::GetAccountId(id).IsSuccess()) {
        int k = 0;
        for (int i = 0; id[i] && i < (int) nn::act::AccountIdSize && k < (int) sizeof(s_user) - 1; i++)
            if ((id[i] >= '0' && id[i] <= '9') || (id[i] >= 'a' && id[i] <= 'z') || (id[i] >= 'A' && id[i] <= 'Z') || id[i] == '-' || id[i] == '_' || id[i] == '.') s_user[k++] = id[i];
        s_user[k] = 0;
    }
    s_pid = nn::act::GetPrincipalId();
    int16_t mn[nn::act::MiiNameSize] = {};
    if (nn::act::GetMiiName(mn).IsSuccess()) { // UTF-16 -> UTF-8 (BMP only, as Mii names are)
        int k = 0;
        for (size_t i = 0; i < nn::act::MiiNameSize && mn[i] && k < (int) sizeof(s_miiName) - 4; i++) {
            uint16_t ch = (uint16_t) mn[i];
            if (ch < 0x20) continue;
            if (ch < 0x80) s_miiName[k++] = (char) ch;
            else if (ch < 0x800) { s_miiName[k++] = (char) (0xC0 | ch >> 6); s_miiName[k++] = (char) (0x80 | (ch & 0x3F)); }
            else if (ch < 0xD800 || ch > 0xDFFF) {
                s_miiName[k++] = (char) (0xE0 | ch >> 12);
                s_miiName[k++] = (char) (0x80 | ((ch >> 6) & 0x3F));
                s_miiName[k++] = (char) (0x80 | (ch & 0x3F));
            }
        }
        s_miiName[k] = 0;
    }
    nn::act::Finalize();
    s_miiLen = got ? (uint32_t) size : 0;
    return got ? (int) size : -2;
}

// Global reviews: /__plugin__/grev/<what>?<page query> -> http://REVIEWS_HOST/<what>?...
// The page's own pid/user/name are dropped and the console's account is added, so a page can only
// write as the console it runs on. Plain HTTP on purpose: the TLS handshake (ECDSA/ECDHE maths)
// froze the eShop's browser. Outside s_apiMutex, one request at a time, at most GREV_WAIT_MS.
#define GREV_WAIT_MS 15000
static uint8_t s_grevBuf[0x10000];
static volatile uint32_t s_grevBusy = 0;   // a request is running (compare-and-swap); reset per eShop instance
static volatile uint32_t s_grevInst = 0;
static volatile OSTime s_grevStart = 0;
static bool grev_keep() {
    return !s_closing && s_grevInst == g_es_instance && OSTicksToMilliseconds(OSGetTime() - s_grevStart) < GREV_WAIT_MS;
}
static bool url_safe(char ch) {
    return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') || strchr("%._~-+*!'()=", ch);
}
static void url_append(char *o, int &n, int cap, const char *s) {
    static const char HEX[] = "0123456789ABCDEF";
    for (; *s && n < cap - 4; s++) {
        unsigned char ch = (unsigned char) *s;
        if ((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') || ch == '.' || ch == '_' || ch == '-') o[n++] = (char) ch;
        else { o[n++] = '%'; o[n++] = HEX[ch >> 4]; o[n++] = HEX[ch & 15]; }
    }
    o[n] = 0;
}
static volatile bool s_miiSent = false; // this console's Mii was uploaded during this boot
static int mii_post();
static void handle_grev(int c, const char *what, const char *q) {
    static const char *const OK[] = {"reviews", "review", "review_del", "ratings", "me"};
    bool known = false;
    for (const char *w : OK) known |= strcmp(what, w) == 0;
    if (!known) { reply_json(c, "{\"ok\":0,\"err\":\"path\"}"); return; }
    char path[1024];
    int n = snprintf(path, sizeof(path), "/%s?", what);
    // copy the page's parameters except identity and cache busters
    const char *p = q;
    while (*p && n < (int) sizeof(path) - 200) {
        const char *e = strchr(p, '&');
        int len = e ? (int) (e - p) : (int) strlen(p);
        bool skip = len == 0 || !strncmp(p, "pid=", 4) || !strncmp(p, "user=", 5) || !strncmp(p, "name=", 5) || !strncmp(p, "t=", 2);
        for (int i = 0; i < len && !skip; i++) skip = !url_safe(p[i]);
        if (!skip && n + len + 2 < (int) sizeof(path) - 200) {
            memcpy(path + n, p, len);
            n += len;
            path[n++] = '&';
        }
        p += len + (e ? 1 : 0);
    }
    n += snprintf(path + n, sizeof(path) - n, "pid=%u&user=", (unsigned) s_pid);
    url_append(path, n, sizeof(path), s_user);
    n += snprintf(path + n, sizeof(path) - n, "&name=");
    url_append(path, n, sizeof(path), s_miiName);

    // A finished thread of an earlier request: free its slot (it may still be leaving its function).
    // Another request still running (ratings and a review list at once): wait for it.
    bool got = false;
    for (OSTime w0 = OSGetTime(); !s_closing && OSTicksToMilliseconds(OSGetTime() - w0) < GREV_WAIT_MS; OSSleepTicks(OSMillisecondsToTicks(50)))
        if ((got = __sync_bool_compare_and_swap(&s_grevBusy, 0, 1))) break;
    if (!got) { reply_json(c, "{\"ok\":0,\"err\":\"net\"}"); return; }
    s_grevInst  = g_es_instance;
    static int s_miiTries = 0;
    if (!s_miiSent && s_miiTries < 2) { // this console's Mii, for the reviews on other consoles
        s_miiTries++;
        s_grevStart = OSGetTime();
        mii_post();
    }
    s_grevStart = OSGetTime();
    int detail  = 0;
    int len     = http_get(REVIEWS_HOST, path, s_grevBuf, sizeof(s_grevBuf) - 1, &detail, grev_keep);
    static int s_logged = 0;
    if (s_logged++ < 8) diag("global reviews: %s -> %d (HTTP %d) in %d ms", what, len, detail,
                             (int) OSTicksToMilliseconds(OSGetTime() - s_grevStart));
    if (len <= 0 || s_grevBuf[0] != '{') { s_grevBusy = 0; reply_json(c, "{\"ok\":0,\"err\":\"net\"}"); return; }
    reply(c, 200, "application/json", s_grevBuf, len); // the JSON says ok or err
    s_grevBusy = 0;
}

// /__plugin__/grev/mii_up: the plugin sends this console's Mii (as BMP) to the reviews server, so other
// consoles see it next to its reviews. The page can't: the eShop's browser only reaches 127.0.0.1.
// Sends the Mii; the caller holds s_grevBusy. The answer (JSON) is left in s_grevBuf. -100: no Mii.
static int mii_post() {
    const uint8_t *t = s_miiTga;
    uint32_t size = s_miiLen;
    if (size < 18 || t[2] != 2 || (t[16] != 32 && t[16] != 24) || !s_pid) return -100;
    uint32_t w = t[12] | (t[13] << 8), h = t[14] | (t[15] << 8), bpp = t[16];
    uint32_t off = 18 + t[0], data = w * h * (bpp / 8);
    if (off + data > size) return -100;
    uint8_t hd[54];
    memset(hd, 0, sizeof(hd));
    auto le32 = [&](int at, uint32_t v) { hd[at] = v; hd[at + 1] = v >> 8; hd[at + 2] = v >> 16; hd[at + 3] = v >> 24; };
    hd[0] = 'B';
    hd[1] = 'M';
    le32(2, 54 + data);
    le32(10, 54);
    le32(14, 40);
    le32(18, w);
    le32(22, (t[17] & 0x20) ? (uint32_t) -(int32_t) h : h);
    hd[26] = 1;
    hd[28] = (uint8_t) bpp;
    le32(34, data);
    char path[300];
    int n = snprintf(path, sizeof(path), "/mii?pid=%u&user=", (unsigned) s_pid);
    url_append(path, n, sizeof(path), s_user);
    n += snprintf(path + n, sizeof(path) - n, "&name=");
    url_append(path, n, sizeof(path), s_miiName);
    OSTime t0  = OSGetTime();
    int detail = 0;
    int len    = http_post(REVIEWS_HOST, path, hd, 54, t + off, (int) data, s_grevBuf, sizeof(s_grevBuf) - 1, &detail, grev_keep);
    bool ok    = len > 0 && s_grevBuf[0] == '{' && strstr((const char *) s_grevBuf, "\"ok\":1");
    if (len > 0) s_grevBuf[len] = 0;
    diag("Mii uploaded: %d (HTTP %d) %s in %d ms", len, detail, ok ? "ok" : len > 0 ? (const char *) s_grevBuf : "-",
         (int) OSTicksToMilliseconds(OSGetTime() - t0));
    if (ok) s_miiSent = true;
    return len > 0 && s_grevBuf[0] == '{' ? len : (len > 0 ? -7 : len);
}

static void handle_mii_up(int c) {
    bool got = false;
    for (OSTime w0 = OSGetTime(); !s_closing && OSTicksToMilliseconds(OSGetTime() - w0) < GREV_WAIT_MS; OSSleepTicks(OSMillisecondsToTicks(50)))
        if ((got = __sync_bool_compare_and_swap(&s_grevBusy, 0, 1))) break;
    if (!got) { reply_json(c, "{\"ok\":0,\"err\":\"net\"}"); return; }
    s_grevInst  = g_es_instance;
    s_grevStart = OSGetTime();
    int len     = mii_post();
    if (len == -100) { s_grevBusy = 0; reply_json(c, "{\"ok\":0,\"err\":\"nomii\"}"); return; }
    if (len <= 0) { s_grevBusy = 0; reply_json(c, "{\"ok\":0,\"err\":\"net\"}"); return; }
    reply(c, 200, "application/json", s_grevBuf, len);
    s_grevBusy = 0;
}

static void handle_mii(int c) {
    if (s_miiLen == 0) { reply(c, 404, "text/plain", "no mii", 6); return; }
    send_tga_as_bmp(c, s_miiTga, s_miiLen);
}

// ---------------------------------------------------------------------------
// Installed games (MCP title list + each game's meta.xml / iconTex.tga)
// ---------------------------------------------------------------------------
// The eShop never touches system title APIs (ACP crashed the console from inside it).
// In the Wii U Menu a background thread lists the games (MCP), reads each meta.xml and
// iconTex.tga (FS + Mocha) and saves them on the SD card:
//   wiiu/eshop-u/cache/titles.json   and   wiiu/eshop-u/cache/<titleid>.tga
// Inside the eShop /titles and /icon only read those SD files.
#define CACHE_DIR_REL "wiiu/eshop-u/cache"

static void send_tga_as_bmp(int c, const uint8_t *t, size_t size);

// Text of <tag ...>value</tag> in meta.xml, JSON-escaped, newlines as spaces.
static bool meta_value(const char *xml, const char *tag, char *out, int outSize) {
    char open[48], close[48];
    snprintf(open, sizeof(open), "<%s", tag);
    snprintf(close, sizeof(close), "</%s>", tag);
    const char *a = strstr(xml, open);
    if (!a) return false;
    a = strchr(a, '>');
    if (!a) return false;
    a++;
    const char *b = strstr(a, close);
    if (!b || b == a) return false;
    int n = 0;
    for (const char *p = a; p < b && n < outSize - 7; p++) {
        unsigned char ch = (unsigned char) *p;
        if (ch == '\n' || ch == '\r' || ch == '\t') {
            if (n && out[n - 1] != ' ') out[n++] = ' ';
        } else if (ch == '"' || ch == '\\') {
            out[n++] = '\\';
            out[n++] = (char) ch;
        } else if (ch >= 0x20) {
            if (ch == '&' && strncmp(p, "&amp;", 5) == 0) { out[n++] = '&'; p += 4; }
            else if (ch == '&' && strncmp(p, "&lt;", 4) == 0) { out[n++] = '<'; p += 3; }
            else if (ch == '&' && strncmp(p, "&gt;", 4) == 0) { out[n++] = '>'; p += 3; }
            else if (ch == '&' && strncmp(p, "&quot;", 6) == 0) { out[n++] = '\\'; out[n++] = '"'; p += 5; }
            else if (ch == '&' && strncmp(p, "&apos;", 6) == 0) { out[n++] = '\''; p += 5; }
            else out[n++] = (char) ch;
        }
    }
    while (n && out[n - 1] == ' ') n--;
    out[n] = '\0';
    return n > 0;
}


static MCPTitleListType s_mcpList[300] __attribute__((aligned(0x40)));
static MCPTitleListType s_extList[400] __attribute__((aligned(0x40))); // updates + DLC
static uint32_t s_extCount = 0;
static char s_sizes[0x3000];   // "id ver bytes" lines already measured (cache/sizes.txt)

// Version of the update (0005000E) or presence of DLC (0005000C) for a game id, -1 = none.
static int ext_version(unsigned long long gameId, uint32_t kind) {
    unsigned long long want = ((unsigned long long) kind << 32) | (gameId & 0xFFFFFFFFull);
    for (uint32_t i = 0; i < s_extCount; i++) if (s_extList[i].titleId == want) return s_extList[i].titleVersion;
    return -1;
}

// Total size of the files under dir (devoptab path), at most 8 levels deep.
static unsigned long long dir_size(char *path, int len, int cap, int depth) {
    unsigned long long total = 0;
    DIR *d = opendir(path);
    if (!d) return 0;
    struct dirent *e;
    while ((e = readdir(d)) != nullptr) {
        if (e->d_name[0] == '.' && (e->d_name[1] == 0 || (e->d_name[1] == '.' && e->d_name[2] == 0))) continue;
        int n = snprintf(path + len, cap - len, "/%s", e->d_name);
        if (n <= 0 || len + n >= cap) continue;
        struct stat st;
        bool isDir = e->d_type == DT_DIR;
        bool haveSt = false;
        if (e->d_type == DT_UNKNOWN && stat(path, &st) == 0) { haveSt = true; isDir = S_ISDIR(st.st_mode); }
        if (isDir) {
            if (depth < 8) total += dir_size(path, len + n, cap, depth + 1);
        } else if (haveSt || stat(path, &st) == 0) {
            total += (unsigned long long) st.st_size;
        }
        path[len] = '\0';
    }
    closedir(d);
    path[len] = '\0';
    return total;
}
static uint8_t s_meta[0x8000] __attribute__((aligned(0x40)));
static uint8_t s_cacheBuf[0x12000] __attribute__((aligned(0x40)));
static char s_cacheJson[0xC000];
static OSThread s_cacheThread __attribute__((aligned(16)));
static uint8_t s_cacheStack[0x6000] __attribute__((aligned(16)));
static volatile bool s_cacheBusy = false;
volatile int g_cache_result = 0; // games cached by the last run (<0: error)

// Menu side uses wut's devoptab (works in plugin context) and Mocha mounts for the title drives.
#define CACHE_FS "fs:/vol/external01/" CACHE_DIR_REL
static char s_step[160];

static void cache_step(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(s_step, sizeof(s_step), fmt, ap);
    va_end(ap);
    FILE *f = fopen(CACHE_FS "/progress.txt", "w");
    if (f) { fputs(s_step, f); fputc('\n', f); fclose(f); }
}

static int read_file(const char *path, void *buf, int max) {
    FILE *f = fopen(path, "rb");
    if (!f) return -1;
    int n = (int) fread(buf, 1, (size_t) max, f);
    fclose(f);
    return n;
}

static bool write_file(const char *path, const void *buf, int len) {
    FILE *f = fopen(path, "wb");
    if (!f) return false;
    bool ok = (int) fwrite(buf, 1, (size_t) len, f) == len;
    fclose(f);
    return ok;
}

// "/vol/storage_usb01/usr/title/..." -> "eshopu_usb:/usr/title/..."
static bool title_dir(const char *mcpPath, char *out, int outSize) {
    static const struct { const char *vol, *mnt; } map[] = {
            {"/vol/storage_usb01", "eshopu_usb:"}, {"/vol/storage_mlc01", "eshopu_mlc:"}, {"/vol/storage_usb02", "eshopu_usb2:"}};
    for (auto &m : map) {
        size_t n = strlen(m.vol);
        if (strncmp(mcpPath, m.vol, n) == 0) { snprintf(out, outSize, "%s%s", m.mnt, mcpPath + n); return true; }
    }
    return false;
}

// On-screen notification (Aroma's NotificationModule) while the list takes a while: first use,
// new icons to copy, sizes to measure. Not shown when there is nothing new.
static NotificationModuleHandle s_note = 0;
static bool s_noteOn = false;
static void note(const char *fmt, ...) {
    char t[128];
    va_list a;
    va_start(a, fmt);
    vsnprintf(t, sizeof(t), fmt, a);
    va_end(a);
    if (!s_noteOn) s_noteOn = NotificationModule_AddDynamicNotification(t, &s_note) == NOTIFICATION_MODULE_RESULT_SUCCESS;
    else NotificationModule_UpdateDynamicNotificationText(s_note, t);
}
static void note_end(const char *fmt, ...) {
    if (!s_noteOn) return;
    char t[128];
    va_list a;
    va_start(a, fmt);
    vsnprintf(t, sizeof(t), fmt, a);
    va_end(a);
    NotificationModule_UpdateDynamicNotificationText(s_note, t);
    NotificationModule_FinishDynamicNotification(s_note, 3.0f);
    s_noteOn = false;
}

static int cache_main(int, const char **) {
    int result = 0;
    mkdir("fs:/vol/external01/wiiu/eshop-u", 0777);
    mkdir(CACHE_FS, 0777);
    struct stat oldProgress, newProgress;
    if (stat(CACHE_FS "/estado.txt", &oldProgress) == 0) {
        if (stat(CACHE_FS "/progress.txt", &newProgress) == 0) remove(CACHE_FS "/estado.txt");
        else rename(CACHE_FS "/estado.txt", CACHE_FS "/progress.txt");
    }
    cache_step("1. Listing titles");
    struct stat first;
    bool firstRun = stat(CACHE_FS "/titles.json", &first) != 0;
    if (firstRun) note("%s", tr(STR_NOTE_PREPARE));
    int h = MCP_Open();
    uint32_t count = 0;
    if (h < 0) { cache_step("MCP_Open error %d", h); note_end("%s", tr(STR_NOTE_READ_ERR)); g_cache_result = -1; s_cacheBusy = false; return 0; }
    MCPError e = MCP_TitleListByAppType(h, MCP_APP_TYPE_GAME, &count, s_mcpList, sizeof(s_mcpList));
    uint32_t nu = 0, nd = 0;
    if (MCP_TitleListByAppType(h, MCP_APP_TYPE_GAME_UPDATE, &nu, s_extList, sizeof(s_extList)) < 0) nu = 0;
    if (nu > 400) nu = 400;
    if (nu < 400 && MCP_TitleListByAppType(h, MCP_APP_TYPE_GAME_DLC, &nd, s_extList + nu, (400 - nu) * sizeof(MCPTitleListType)) < 0) nd = 0;
    if (nu + nd > 400) nd = 400 - nu;
    s_extCount = nu + nd;
    MCP_Close(h);
    if (e < 0) { cache_step("MCP title list error %d", e); note_end("%s", tr(STR_NOTE_READ_ERR)); g_cache_result = -2; s_cacheBusy = false; return 0; }
    if (count > 300) count = 300;
    cache_step("2. %u titles; mounting storage", (unsigned) count);
    bool mocha = Mocha_InitLibrary() == MOCHA_RESULT_SUCCESS;
    int mu = -99, mm = -99, mu2 = -99;
    if (mocha) {
        mu  = Mocha_MountFS("eshopu_usb", nullptr, "/vol/storage_usb01");
        mm  = Mocha_MountFS("eshopu_mlc", nullptr, "/vol/storage_mlc01");
        mu2 = Mocha_MountFS("eshopu_usb2", nullptr, "/vol/storage_usb02");
    }
    cache_step("3. Mocha=%d USB=%d MLC=%d", mocha ? 1 : 0, mu, mm);
    int used = snprintf(s_cacheJson, sizeof(s_cacheJson), "{\"ok\":1,\"titles\":[");
    int icons = 0;
    for (uint32_t i = 0; i < count; i++) {
        char path[60], dev[12], name[300] = "", pub[160] = "", dir[128], p[160], out[128];
        memcpy(path, s_mcpList[i].path, 56);
        path[56] = '\0';
        memcpy(dev, s_mcpList[i].indexedDevice, 10);
        dev[10] = '\0';
        unsigned long long id = s_mcpList[i].titleId;
        if (mocha && title_dir(path, dir, sizeof(dir))) {
            cache_step("4. Title %u/%u %s", (unsigned) i + 1, (unsigned) count, dir);
            if (s_noteOn) note(tr(STR_NOTE_READING), (unsigned) i + 1, (unsigned) count);
            snprintf(p, sizeof(p), "%s/meta/meta.xml", dir);
            int n = read_file(p, s_meta, sizeof(s_meta) - 1);
            if (n > 0) {
                s_meta[n] = 0;
                const char *xml = (const char *) s_meta;
                char lnTag[24], pubTag[24];
                const char *lc = lang_code(current_lang_idx());
                snprintf(lnTag, sizeof(lnTag), "longname_%s", lc);
                snprintf(pubTag, sizeof(pubTag), "publisher_%s", lc);
                if (!meta_value(xml, lnTag, name, sizeof(name)) && !meta_value(xml, "longname_en", name, sizeof(name)))
                    meta_value(xml, "longname_es", name, sizeof(name));
                if (!meta_value(xml, pubTag, pub, sizeof(pub)) && !meta_value(xml, "publisher_en", pub, sizeof(pub)))
                    meta_value(xml, "publisher_es", pub, sizeof(pub));
            }
            snprintf(out, sizeof(out), "%s/%016llx.tga", CACHE_FS, id);
            struct stat st;
            if (stat(out, &st) != 0) {
                snprintf(p, sizeof(p), "%s/meta/iconTex.tga", dir);
                note(tr(STR_NOTE_ICONS), (unsigned) i + 1, (unsigned) count);
                n = read_file(p, s_cacheBuf, sizeof(s_cacheBuf));
                if (n > 18 && write_file(out, s_cacheBuf, n)) icons++;
            } else {
                icons++;
            }
        }
        int w = snprintf(s_cacheJson + used, sizeof(s_cacheJson) - used,
                         "%s{\"id\":\"%016llx\",\"name\":\"%s\",\"pub\":\"%s\",\"dev\":\"%s\",\"ver\":%u,\"upd\":%d,\"dlc\":%d}",
                         i ? "," : "", id, name, pub, dev, (unsigned) s_mcpList[i].titleVersion, ext_version(id, 0x0005000E),
                         ext_version(id, 0x0005000C) >= 0 ? 1 : 0);
        if (w < 0 || used + w >= (int) sizeof(s_cacheJson) - 4) break;
        used += w;
        result++;
    }
    used += snprintf(s_cacheJson + used, sizeof(s_cacheJson) - used, "]}");
    if (!write_file(CACHE_FS "/titles.json", s_cacheJson, used)) result = -4;
    if (mocha) {
        int sn = read_file(CACHE_FS "/sizes.txt", s_sizes, sizeof(s_sizes) - 1);
        s_sizes[sn > 0 ? sn : 0] = '\0';
        int measured = 0;
        for (uint32_t i = 0; i < count && result > 0; i++) {
            char key[32], dir[128], path[256];
            snprintf(key, sizeof(key), "%016llx %u ", s_mcpList[i].titleId, (unsigned) s_mcpList[i].titleVersion);
            if (strstr(s_sizes, key)) continue;
            char mp[60];
            memcpy(mp, s_mcpList[i].path, 56);
            mp[56] = '\0';
            if (!title_dir(mp, dir, sizeof(dir))) continue;
            cache_step("6. Measuring size %u/%u", (unsigned) i + 1, (unsigned) count);
            note(tr(STR_NOTE_SIZES), (unsigned) i + 1, (unsigned) count);
            int len = snprintf(path, sizeof(path), "%s", dir);
            unsigned long long bytes = dir_size(path, len, sizeof(path), 0);
            if (!bytes) continue;
            FILE *f = fopen(CACHE_FS "/sizes.txt", "a");
            if (!f) break;
            fprintf(f, "%s%llu\n", key, bytes);
            fclose(f);
            measured++;
        }
        cache_step("7. Measured sizes: %d", measured);
    }
    if (mocha) {
        if (mu == MOCHA_RESULT_SUCCESS) Mocha_UnmountFS("eshopu_usb");
        if (mm == MOCHA_RESULT_SUCCESS) Mocha_UnmountFS("eshopu_mlc");
        if (mu2 == MOCHA_RESULT_SUCCESS) Mocha_UnmountFS("eshopu_usb2");
        Mocha_DeInitLibrary();
    }
    cache_step("5. Ready: %d titles, %d icons", result, icons);
    if (result >= 0) note_end(tr(STR_NOTE_LIST_READY), result);
    else note_end("%s", tr(STR_NOTE_LIST_FAIL));
    g_cache_result = result;
    s_cacheBusy    = false;
    return 0;
}

void local_server_cache_titles() {
    if (s_cacheBusy) return;
    s_cacheBusy = true;
    memset(&s_cacheThread, 0, sizeof(s_cacheThread));
    if (!OSCreateThread(&s_cacheThread, cache_main, 0, nullptr, s_cacheStack + sizeof(s_cacheStack), sizeof(s_cacheStack), 25,
                        (OSThreadAttributes) (OS_THREAD_ATTRIB_AFFINITY_ANY | OS_THREAD_ATTRIB_DETACHED))) {
        s_cacheBusy = false;
        return;
    }
    OSSetThreadName(&s_cacheThread, "eShop-U titles");
    OSResumeThread(&s_cacheThread);
}

// ---- inside the eShop: SD files only
static char s_titlesJson[0xC000] __attribute__((aligned(0x40)));

static void handle_titles(int c) {
    int n = -1;
    if (sd_begin(s_srvSd)) {
        char rel[96], abs[200];
        snprintf(rel, sizeof(rel), "%s/titles.json", CACHE_DIR_REL);
        sd_path(s_srvSd, rel, abs, sizeof(abs));
        n = sd_read_abs(s_srvSd, abs, s_titlesJson, sizeof(s_titlesJson) - 1);
        sd_end(s_srvSd);
    }
    static int s_logged = 0;
    if (!s_logged++) diag("titles: cache %d bytes", n);
    if (n <= 0) { reply_json(c, "{\"ok\":1,\"nocache\":1,\"titles\":[]}"); return; }
    s_titlesJson[n] = '\0';
    reply_json(c, s_titlesJson);
}

// ---------------------------------------------------------------------------
// WUP install (homebrew channels only): sd:/install/<dir>/ -> internal memory or USB
// ---------------------------------------------------------------------------
// Only title IDs 00050000-xxxxxxxx that are NOT in the range Nintendo uses for retail and
// eShop games (00050000-1xxxxx00: unique id in the middle, low byte 00).
static bool homebrew_tid(unsigned long long tid) {
    uint32_t hi = (uint32_t) (tid >> 32), lo = (uint32_t) tid;
    if (hi != 0x00050000) return false;
    if ((lo >> 28) == 1 && (lo & 0xFF) == 0) return false;
    return true;
}

enum { WUP_IDLE = 0, WUP_CHECK, WUP_INSTALL, WUP_DONE, WUP_ERROR };
static volatile int s_wupState = WUP_IDLE;
static char s_wupDir[40], s_wupErr[48];
static volatile int s_wupUsb = 0;
static volatile unsigned long long s_wupTid = 0, s_wupGot = 0, s_wupTotal = 0;
static SdSession s_wupSd;
static uint8_t s_tmd[0x4000] __attribute__((aligned(0x40)));
static MCPInstallInfo s_wupInfo __attribute__((aligned(0x40)));
static MCPInstallTitleInfo s_wupTitleInfo __attribute__((aligned(0x40)));
static MCPInstallProgress s_wupProg __attribute__((aligned(0x40)));
static char s_wupPath[96] __attribute__((aligned(0x40)));
static OSThread s_wupThread __attribute__((aligned(16)));
static uint8_t s_wupStack[0x4000] __attribute__((aligned(16)));

static int wup_fail(const char *e) {
    snprintf(s_wupErr, sizeof(s_wupErr), "%s", e);
    diag("wup: error %s", e);
    s_wupState = WUP_ERROR;
    return 0;
}

static int wup_main(int, const char **) {
    char rel[96];
    // 1. the package: title.tmd + title.tik + title.cert, title id from the TMD
    if (!sd_begin(s_wupSd)) return wup_fail("sd");
    snprintf(rel, sizeof(rel), "install/%s/title.tmd", s_wupDir);
    int n = sd_read_small(s_wupSd, rel, (char *) s_tmd, sizeof(s_tmd));
    bool tik = false, cert = false;
    char tmp[8];
    snprintf(rel, sizeof(rel), "install/%s/title.tik", s_wupDir);
    tik = sd_read_small(s_wupSd, rel, tmp, sizeof(tmp)) > 0;
    snprintf(rel, sizeof(rel), "install/%s/title.cert", s_wupDir);
    cert = sd_read_small(s_wupSd, rel, tmp, sizeof(tmp)) > 0;
    sd_end(s_wupSd);
    if (n < 0x1A0) return wup_fail("tmd");
    if (!tik || !cert) return wup_fail("files");
    unsigned long long tid = 0;
    for (int i = 0; i < 8; i++) tid = (tid << 8) | s_tmd[0x18C + i];
    s_wupTid = tid;
    if (!homebrew_tid(tid)) return wup_fail("not-homebrew");

    // 2. MCP: where to install, and a path IOSU can read
    s_wupState = WUP_INSTALL;
    int h = MCP_Open();
    if (h < 0) return wup_fail("mcp");
    MCP_InstallSetTargetDevice(h, s_wupUsb ? MCP_INSTALL_TARGET_USB : MCP_INSTALL_TARGET_MLC);
    MCP_InstallSetTargetUsb(h, s_wupUsb ? 1 : 0);
    snprintf(s_wupPath, sizeof(s_wupPath), "/vol/external01/install/%s", s_wupDir);
    MCPError r = MCP_InstallGetInfo(h, s_wupPath, &s_wupInfo);
    bool mounted = false;
    if (r < 0) {
        diag("wup: info %s = %x", s_wupPath, (unsigned) r);
        if (Mocha_InitLibrary() == MOCHA_RESULT_SUCCESS &&
            Mocha_MountFS("eshopu_wup", "/dev/sdcard01", "/vol/eshopu_sd") == MOCHA_RESULT_SUCCESS) {
            mounted = true;
            snprintf(s_wupPath, sizeof(s_wupPath), "/vol/eshopu_sd/install/%s", s_wupDir);
            r = MCP_InstallGetInfo(h, s_wupPath, &s_wupInfo);
            diag("wup: info %s = %x", s_wupPath, (unsigned) r);
        }
    }
    if (r < 0) {
        MCP_Close(h);
        if (mounted) Mocha_UnmountFS("eshopu_wup");
        return wup_fail("info");
    }
    diag("wup: installing %016llx to %s from %s", tid, s_wupUsb ? "USB" : "internal storage", s_wupPath);
    r = MCP_InstallTitleAsync(h, s_wupPath, &s_wupTitleInfo);
    if (r < 0) {
        diag("wup: install = %x", (unsigned) r);
        MCP_Close(h);
        if (mounted) Mocha_UnmountFS("eshopu_wup");
        return wup_fail("install");
    }
    // 3. progress until MCP is done (it may take a moment to report it started)
    bool started = false;
    for (int waited = 0;; waited += 250) {
        OSSleepTicks(OSMillisecondsToTicks(250));
        memset(&s_wupProg, 0, sizeof(s_wupProg));
        if (MCP_InstallGetProgress(h, &s_wupProg) < 0) break;
        if (s_wupProg.inProgress) {
            started      = true;
            s_wupGot     = s_wupProg.sizeProgress;
            s_wupTotal   = s_wupProg.sizeTotal;
        } else if (started || waited > 5000) {
            break;
        }
    }
    // 4. installed = MCP knows the title now
    MCPTitleListType ti;
    memset(&ti, 0, sizeof(ti));
    r = MCP_GetTitleInfo(h, tid, &ti);
    MCP_Close(h);
    if (mounted) Mocha_UnmountFS("eshopu_wup");
    if (r < 0) {
        diag("wup: title not installed (%x)", (unsigned) r);
        return wup_fail("not-installed");
    }
    diag("wup: installed %016llx on %.10s", tid, ti.indexedDevice);
    s_wupState = WUP_DONE;
    return 0;
}

static void handle_wup(int c, const char *q) {
    if (s_wupState == WUP_CHECK || s_wupState == WUP_INSTALL) { reply_json(c, "{\"ok\":0,\"err\":\"busy\"}"); return; }
    if (s_dlState == DL_CONNECT || s_dlState == DL_GET || s_dlState == DL_VERIFY || s_dlState == DL_EXTRACT || s_dlState == DL_CANCELING) {
        reply_json(c, "{\"ok\":0,\"err\":\"busy\"}");
        return;
    }
    char dir[40], tgt[8];
    if (!qparam(q, "dir", dir, sizeof(dir)) || !safe_name(dir, 32)) { reply_json(c, "{\"ok\":0,\"err\":\"params\"}"); return; }
    snprintf(s_wupDir, sizeof(s_wupDir), "%s", dir);
    s_wupUsb   = qparam(q, "to", tgt, sizeof(tgt)) && strcmp(tgt, "usb") == 0;
    s_wupErr[0] = '\0';
    s_wupGot = s_wupTotal = 0;
    s_wupTid   = 0;
    s_wupState = WUP_CHECK;
    if (!start_thread(&s_wupThread, s_wupStack, sizeof(s_wupStack), wup_main, "eShop-U WUP")) {
        wup_fail("thread");
        reply_json(c, "{\"ok\":0,\"err\":\"thread\"}");
        return;
    }
    reply_json(c, "{\"ok\":1}");
}

static void handle_wupstatus(int c) {
    static const char *names[] = {"idle", "check", "install", "done", "error"};
    char j[200];
    snprintf(j, sizeof(j), "{\"state\":\"%s\",\"tid\":\"%016llx\",\"got\":%llu,\"total\":%llu,\"err\":\"%s\"}", names[s_wupState],
             (unsigned long long) s_wupTid, (unsigned long long) s_wupGot, (unsigned long long) s_wupTotal, s_wupErr);
    reply_json(c, j);
}

static void handle_sizes(int c) {
    int n = -1;
    if (sd_begin(s_srvSd)) {
        char rel[96], abs[200];
        snprintf(rel, sizeof(rel), "%s/sizes.txt", CACHE_DIR_REL);
        sd_path(s_srvSd, rel, abs, sizeof(abs));
        n = sd_read_abs(s_srvSd, abs, s_titlesJson, sizeof(s_titlesJson) - 1);
        sd_end(s_srvSd);
    }
    if (n < 0) n = 0;
    reply(c, 200, "text/plain", s_titlesJson, n);
}

// Free space for the "Space requirements" section: SD card, console memory and USB drive.
// Free space on a volume. Tries the path with and without the trailing slash (the FS is picky
// about it depending on the volume); err keeps the last FS status for diagnostics.
static bool free_space(SdSession &s, const char *path, uint64_t *out, int *err) {
    char p[64];
    for (int v = 0; v < 2; v++) {
        snprintf(p, sizeof(p), v ? "%s/" : "%s", path);
        uint64_t n = 0;
        FSStatus st = FSGetFreeSpaceSize(&s.cli, &s.blk, p, &n, FS_ERROR_FLAG_ALL);
        if (st == FS_STATUS_OK) { *out = n; *err = 0; return true; }
        *err = (int) st;
    }
    return false;
}

// Free space of the console memory and USB (where WUP channels go). Not the SD card: on a big
// SD card the query took ~50 s and locked the file system for everyone meanwhile (the eShop
// stopped loading). Runs on its own low-priority thread, only when a WUP channel's page asks;
// /space answers at once ("busy" until done) with timings for diagnostics.
static OSThread s_spThread __attribute__((aligned(16)));
static uint8_t s_spStack[0x4000] __attribute__((aligned(16)));
static SdSession s_spSd;
static volatile int s_spState = 0; // 0 not started, 1 working, 2 done
static volatile long long s_spVal[2] = {-1, -1};
static volatile int s_spErr[3] = {-999, -999, 0};
static volatile int s_spMs[2] = {0, 0};

static int space_main(int, const char **) {
    uint64_t v = 0;
    int e = 0;
    if (sd_begin(s_spSd)) {
        s_spErr[2] = sd_unlock(s_spSd) ? 1 : 0;
        static const char *const VOL[2] = {"/vol/storage_mlc01", "/vol/storage_usb01"};
        for (int i = 0; i < 2; i++) {
            OSTime t0 = OSGetTime();
            bool ok = free_space(s_spSd, VOL[i], &v, &e);
            s_spMs[i] = (int) OSTicksToMilliseconds(OSGetTime() - t0);
            s_spVal[i] = ok ? (long long) v : -1;
            s_spErr[i] = e;
        }
        sd_end(s_spSd);
    }
    s_spState = 2;
    return 0;
}

static void space_start() {
    if (s_spState != 0) return;
    s_spState = 1;
    memset(&s_spThread, 0, sizeof(s_spThread));
    if (!OSCreateThread(&s_spThread, space_main, 0, nullptr, s_spStack + sizeof(s_spStack), sizeof(s_spStack), 30,
                        (OSThreadAttributes) (OS_THREAD_ATTRIB_AFFINITY_ANY | OS_THREAD_ATTRIB_DETACHED))) {
        s_spState = 2;
        return;
    }
    OSSetThreadName(&s_spThread, "eShop-U space");
    OSResumeThread(&s_spThread);
}

static void handle_space(int c) {
    space_start();
    char j[256];
    snprintf(j, sizeof(j), "{\"ok\":1,\"busy\":%d,\"sd\":-1,\"mlc\":%lld,\"usb\":%lld,\"e\":[%d,%d,%d],\"ms\":[%d,%d]}",
             s_spState != 2, (long long) s_spVal[0], (long long) s_spVal[1],
             s_spErr[0], s_spErr[1], s_spErr[2], s_spMs[0], s_spMs[1]);
    reply_json(c, j);
}

static void handle_icon(int c, const char *q) {
    char id[24];
    if (!qparam(q, "id", id, sizeof(id)) || strlen(id) != 16 || strspn(id, "0123456789abcdef") != 16) {
        reply(c, 404, "text/plain", "id", 2);
        return;
    }
    int n = -1;
    if (sd_begin(s_srvSd)) {
        char rel[96], abs[200];
        snprintf(rel, sizeof(rel), "%s/%s.tga", CACHE_DIR_REL, id);
        sd_path(s_srvSd, rel, abs, sizeof(abs));
        n = sd_read_abs(s_srvSd, abs, s_img, sizeof(s_img));
        sd_end(s_srvSd);
    }
    if (n > 0) { send_tga_as_bmp(c, s_img, (size_t) n); return; }
    reply(c, 404, "text/plain", "no icon", 7);
}

static void send_tga_as_bmp(int c, const uint8_t *t, size_t size) {
    if (size < 18 || t[2] != 2 || (t[16] != 32 && t[16] != 24)) {
        reply(c, 404, "text/plain", "format", 6);
        return;
    }
    uint32_t w = t[12] | (t[13] << 8), h = t[14] | (t[15] << 8), bpp = t[16];
    uint32_t off = 18 + t[0], data = w * h * (bpp / 8);
    if (off + data > size) { reply(c, 404, "text/plain", "short", 5); return; }
    int32_t bh = (t[17] & 0x20) ? -(int32_t) h : (int32_t) h; // TGA top-left origin -> top-down BMP
    uint8_t hd[54];
    memset(hd, 0, sizeof(hd));
    auto le32 = [&](int at, uint32_t v) { hd[at] = v; hd[at + 1] = v >> 8; hd[at + 2] = v >> 16; hd[at + 3] = v >> 24; };
    hd[0] = 'B';
    hd[1] = 'M';
    le32(2, 54 + data);
    le32(10, 54);
    le32(14, 40);
    le32(18, w);
    le32(22, (uint32_t) bh);
    hd[26] = 1;
    hd[28] = (uint8_t) bpp;
    le32(34, data);
    le32(38, 2835);
    le32(42, 2835);
    char head[256];
    int n = snprintf(head, sizeof(head),
                     "HTTP/1.0 200 OK\r\nContent-Type: image/bmp\r\nContent-Length: %u\r\n"
                     "Access-Control-Allow-Origin: *\r\nCache-Control: public, max-age=86400\r\nConnection: close\r\n\r\n",
                     (unsigned) (54 + data));
    send_all(c, head, n);
    send_all(c, hd, 54);
    send_all(c, t + off, data);
}

// ---------------------------------------------------------------------------
// Server
// ---------------------------------------------------------------------------
// ---------------------------------------------------------------------------
// Proxy: everything that is not a plugin endpoint is fetched from the store server.
// ---------------------------------------------------------------------------
#define NWORKERS 4
// Two sets of server threads. Threads of a previous launch can stay blocked forever in accept()
// on a socket of a socket-library session that no longer exists; their set is then left alone
// and the other one is used. Each worker has its own buffers (slot = set * NWORKERS + w).
#define NSETS 2
#define NSLOTS (NSETS * NWORKERS)
static uint8_t s_pbuf[NSLOTS][0x4000];
static char s_req[NSLOTS][4096];
static char s_raw[NSLOTS][4096];
static OSMutex s_apiMutex;   // plugin endpoints share static buffers: one at a time
static OSMutex s_upMutex;    // upstream address cache
static OSThread s_wThread[NSLOTS] __attribute__((aligned(16)));
static uint8_t s_wStack[NSLOTS][0x6000] __attribute__((aligned(16)));
static struct sockaddr_in s_up;
static bool s_upOk = false;
static int s_proxied = 0;

static bool wait_readable(int s, int ms, int gen = 0); // defined with the server threads

// Resolves host (IP or name) without holding any lock.
static bool resolve(const char *host, int port, struct sockaddr_in *out) {
    memset(out, 0, sizeof(*out));
    out->sin_family = AF_INET;
    out->sin_port   = htons(port);
    if (RPLWRAP(inet_pton)(AF_INET, host, &out->sin_addr) == 1) return true;
    struct hostent *he = RPLWRAP(gethostbyname)(host);
    if (!he || !he->h_addr_list || !he->h_addr_list[0]) return false;
    memcpy(&out->sin_addr, he->h_addr_list[0], 4);
    return true;
}

static bool upstream_addr(struct sockaddr_in *out) {
    char host[64];
    int port;
    OSLockMutex(&s_upMutex);
    bool ok = s_upOk;
    if (ok) *out = s_up;
    snprintf(host, sizeof(host), "%s", g_cfg.host);
    port = g_cfg.port;
    OSUnlockMutex(&s_upMutex);
    if (ok) return true;
    struct sockaddr_in a;
    if (!resolve(host, port, &a)) { diag("proxy: DNS lookup failed for %s", host); return false; }
    OSLockMutex(&s_upMutex);
    if (strcmp(host, g_cfg.host) == 0 && port == g_cfg.port) { s_up = a; s_upOk = true; }
    OSUnlockMutex(&s_upMutex);
    *out = a;
    return true;
}

static bool skip_header(const char *line, int len) {
    static const char *const drop[] = {"host:", "connection:", "keep-alive:", "proxy-", "upgrade:"};
    for (auto d : drop) {
        int n = (int) strlen(d);
        if (len >= n && strncasecmp(line, d, n) == 0) return true;
    }
    return false;
}

static struct sockaddr_in s_hbUp, s_glUp, s_arUp;
static bool s_hbOk = false, s_glOk = false, s_arOk = false;

static bool cached_addr(struct sockaddr_in *cache, bool *okFlag, const char *host, struct sockaddr_in *out) {
    OSLockMutex(&s_upMutex);
    bool ok = *okFlag;
    if (ok) *out = *cache;
    OSUnlockMutex(&s_upMutex);
    if (ok) return true;
    struct sockaddr_in a;
    if (!resolve(host, 80, &a)) return false;
    OSLockMutex(&s_upMutex);
    *cache  = a;
    *okFlag = true;
    OSUnlockMutex(&s_upMutex);
    *out = a;
    return true;
}
static bool global_addr(struct sockaddr_in *out) { return cached_addr(&s_glUp, &s_glOk, GLOBAL_HOST, out); }
static bool hbas_addr(struct sockaddr_in *out) { return cached_addr(&s_hbUp, &s_hbOk, HBAS_HOST, out); }
static bool archive_addr(struct sockaddr_in *out) { return cached_addr(&s_arUp, &s_arOk, ARCHIVE_STREAM_HOST, out); }
static struct sockaddr_in s_rvUp;
static bool s_rvOk = false;
static bool rev_addr(struct sockaddr_in *out) { return cached_addr(&s_rvUp, &s_rvOk, REVIEWS_HOST, out); }

// mode 1: /__hbas__/ goes to the App Store CDN; mode 2: /__global__/ goes to the global eShop-U
// site (apps and news for everyone); mode 3: /__rev__/ goes to the reviews server (Mii pictures);
// mode 4: /__archive__/ relays archived MP4 byte-range requests through the local HTTP origin.
// The prefix is removed.
static void proxy(int c, const char *raw, uint8_t *pbuf, int pbufSize, int mode = 0) {
    bool hb = mode == 1, gl = mode == 2, rv = mode == 3, ar = mode == 4;
    // Target = text between "GET " and the next space, as sent by the browser.
    const char *t = raw + 4, *te = strchr(t, ' ');
    if (!te || te - t > 1500 || t[0] != '/') { reply(c, 400, "text/plain", "bad", 3); return; }
    if (hb) t += 9;  // "/__hbas__/x" -> "/x"
    if (gl) t += 11; // "/__global__/x" -> "/x"
    if (rv) t += 8;  // "/__rev__/x" -> "/x"
    if (ar) t += 12; // "/__archive__/x" -> "/x"
    bool trace = s_proxied < 3; // the first requests of each launch, step by step
    OSTime t0 = OSGetTime();
    struct sockaddr_in up;
    if (!(hb ? hbas_addr(&up) : gl ? global_addr(&up) : rv ? rev_addr(&up) : ar ? archive_addr(&up) : upstream_addr(&up))) { reply(c, 502, "text/plain", "dns", 3); return; }
    int msAddr = (int) OSTicksToMilliseconds(OSGetTime() - t0);
    int s = RPLWRAP(socket)(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s < 0) { reply(c, 502, "text/plain", "socket", 6); return; }
    // Nonblocking connect with a 5 s limit: a dead network must not hold a worker forever.
    bool conn = false;
    if (s < NSYSNET_FD_SETSIZE) {
        int one = 1;
        RPLWRAP(setsockopt)(s, SOL_SOCKET, SO_NBIO, &one, sizeof(one));
        RPLWRAP(connect)(s, (struct sockaddr *) &up, sizeof(up));
        nsysnet_fd_set fs;
        struct nsysnet_timeval tv = {5, 0};
        NSYSNET_FD_ZERO(&fs); NSYSNET_FD_SET(s, &fs);
        if (RPLWRAP(select)(s + 1, nullptr, &fs, nullptr, &tv) > 0) {
            int err = 0;
            socklen_t el = sizeof(err);
            conn = RPLWRAP(getsockopt)(s, SOL_SOCKET, SO_ERROR, &err, &el) == 0 && err == 0;
        }
        RPLWRAP(setsockopt)(s, SOL_SOCKET, SO_BIO, &one, sizeof(one)); // back to blocking
    } else {
        conn = RPLWRAP(connect)(s, (struct sockaddr *) &up, sizeof(up)) >= 0;
    }
    int msConn = (int) OSTicksToMilliseconds(OSGetTime() - t0);
    if (!conn) {
        RPLWRAP(socketclose)(s);
        if (hb) s_hbOk = false; else if (gl) s_glOk = false; else if (rv) s_rvOk = false; else if (ar) s_arOk = false; else s_upOk = false; // resolve again next time
        const char *host = hb ? HBAS_HOST : gl ? GLOBAL_HOST : rv ? REVIEWS_HOST : ar ? ARCHIVE_STREAM_HOST : g_cfg.host;
        if (trace) diag("proxy: connection failed (%s, %d ms)", host, msConn);
        reply(c, 502, "text/plain", "connect", 7);
        return;
    }
    if (trace) diag("proxy: %.*s -> address %d ms, connected %d ms", (int) (te - t > 50 ? 50 : te - t), t, msAddr, msConn);
    char *o = (char *) pbuf;
    int n = 0, cap = pbufSize - 64;
    n += snprintf(o + n, cap - n, "GET %.*s HTTP/1.0\r\n", (int) (te - t), t);
    if (hb) n += snprintf(o + n, cap - n, "Host: " HBAS_HOST "\r\n");
    else if (gl) n += snprintf(o + n, cap - n, "Host: " GLOBAL_HOST "\r\n");
    else if (rv) n += snprintf(o + n, cap - n, "Host: " REVIEWS_HOST "\r\n");
    else if (ar) n += snprintf(o + n, cap - n, "Host: " ARCHIVE_STREAM_HOST "\r\n");
    else if (g_cfg.port == 80) n += snprintf(o + n, cap - n, "Host: %s\r\n", g_cfg.host);
    else n += snprintf(o + n, cap - n, "Host: %s:%d\r\n", g_cfg.host, g_cfg.port);
    const char *line = strstr(raw, "\r\n");
    while (line && n < cap) {
        line += 2;
        const char *end = strstr(line, "\r\n");
        if (!end || end == line) break;
        int len = (int) (end - line);
        if (!skip_header(line, len) && n + len + 2 < cap) {
            memcpy(o + n, line, len);
            n += len;
            o[n++] = '\r';
            o[n++] = '\n';
        }
        line = end;
    }
    n += snprintf(o + n, pbufSize - n, "Connection: close\r\n\r\n");
    if (send_all(s, o, n)) {
        for (;;) {
            if (!wait_readable(s, 15000)) { // at most 15 s without data from the server
                if (trace) diag("proxy: server did not respond (15 s)");
                break;
            }
            int r = RPLWRAP(recv)(s, pbuf, pbufSize, 0);
            if (r <= 0) break;
            if (!send_all(c, pbuf, r)) break;
        }
    }
    RPLWRAP(socketclose)(s);
    if (++s_proxied <= 3) diag("proxy: %.*s served in %d ms", (int) (te - t > 50 ? 50 : te - t), t,
                               (int) OSTicksToMilliseconds(OSGetTime() - t0));
}

// Store server chosen in the page's settings: /server?host=<name or IP>&port=<n>.
// The new server must answer GET /catalog.json with 200 before it is used and saved
// to the ini, so a typo can't leave the eShop without a page.
static bool host_ok(const char *h) {
    size_t n = strlen(h);
    if (n == 0 || n > 63) return false;
    for (size_t i = 0; i < n; i++) {
        char ch = h[i];
        if (!((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') || ch == '.' || ch == '-')) return false;
    }
    return true;
}

static int server_check(const char *host, int port) {
    struct sockaddr_in a;
    memset(&a, 0, sizeof(a));
    a.sin_family = AF_INET;
    a.sin_port   = htons(port);
    if (RPLWRAP(inet_pton)(AF_INET, host, &a.sin_addr) != 1) {
        struct hostent *he = RPLWRAP(gethostbyname)(host);
        if (!he || !he->h_addr_list || !he->h_addr_list[0]) return 1; // dns
        memcpy(&a.sin_addr, he->h_addr_list[0], 4);
    }
    int s = RPLWRAP(socket)(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s < 0) return 2;
    if (RPLWRAP(connect)(s, (struct sockaddr *) &a, sizeof(a)) < 0) { RPLWRAP(socketclose)(s); return 2; } // connect
    char req[160], resp[64];
    int n = snprintf(req, sizeof(req), "GET /catalog.json HTTP/1.0\r\nHost: %s\r\nConnection: close\r\n\r\n", host);
    int got = 0;
    if (send_all(s, req, n)) {
        while (got < (int) sizeof(resp) - 1) {
            int r = RPLWRAP(recv)(s, resp + got, sizeof(resp) - 1 - got, 0);
            if (r <= 0) break;
            got += r;
            if (memchr(resp, '\n', got)) break;
        }
    }
    RPLWRAP(socketclose)(s);
    resp[got] = '\0';
    if (strncmp(resp, "HTTP/1.", 7) != 0) return 3;                  // no answer
    if (strncmp(resp + 8, " 200", 4) != 0) return 4;                 // no catalog.json there
    return 0;
}

static void handle_server(int c, const char *q) {
    char host[64], ports[8];
    if (!qparam(q, "host", host, sizeof(host)) || !host_ok(host)) { reply_json(c, "{\"ok\":0,\"err\":\"host\"}"); return; }
    int port = qparam(q, "port", ports, sizeof(ports)) ? atoi(ports) : 80;
    if (port < 1 || port > 65535) { reply_json(c, "{\"ok\":0,\"err\":\"port\"}"); return; }
    static const char *const ERR[] = {"", "dns", "connect", "noanswer", "nocatalog"};
    int e = server_check(host, port);
    if (e) {
        char j[64];
        snprintf(j, sizeof(j), "{\"ok\":0,\"err\":\"%s\"}", ERR[e]);
        reply_json(c, j);
        return;
    }
    static char ini[0x1000], tmp[0x1100], out[0x1100];
    bool ok = false;
    if (sd_begin(s_srvSd)) {
        int n = sd_read_small(s_srvSd, INI_REL, ini, sizeof(ini));
        if (n < 0) ini[0] = '\0';
        char pv[8];
        snprintf(pv, sizeof(pv), "%d", port);
        int m = ini_set(ini, "server", host, tmp, sizeof(tmp));
        if (m > 0) m = ini_set(tmp, "port", pv, out, sizeof(out));
        ok = m > 0 && sd_write_small(s_srvSd, INI_REL, out, m);
        sd_end(s_srvSd);
    }
    // use it right away (also when the SD could not be written: then only until the eShop closes)
    OSLockMutex(&s_upMutex);
    snprintf(g_cfg.host, sizeof(g_cfg.host), "%s", host);
    g_cfg.port = port;
    s_upOk     = false;
    OSUnlockMutex(&s_upMutex);
    diag("store server: %s:%d%s", host, port, ok ? "" : " (could not save to config)");
    reply_json(c, ok ? "{\"ok\":1}" : "{\"ok\":1,\"saved\":0}");
}


static void handle(int c, int w) {
    char *req = s_req[w];
    char *raw = s_raw[w];
    int have = 0;
    while (have < 4096 - 1) {
        if (!wait_readable(c, 10000)) break; // nothing in 10 s (or the eShop is closing)
        int n = RPLWRAP(recv)(c, req + have, 4096 - 1 - have, 0);
        if (n <= 0) break;
        have += n;
        req[have] = '\0';
        if (strstr(req, "\r\n\r\n")) break;
    }
    if (have < 5 || strncmp(req, "GET ", 4) != 0) { reply(c, 400, "text/plain", "bad", 3); return; }
    memcpy(raw, req, have + 1);
    char *path = req + 4;
    char *sp   = strchr(path, ' ');
    if (sp) *sp = '\0';
    char *q = strchr(path, '?');
    if (q) *q++ = '\0';
    else q = (char *) "";

    if (strcmp(path, "/__plugin__/alive") == 0) { reply(c, 200, "text/plain", "ok", 2); return; }
    if (strcmp(path, "/__plugin__/archive-proxy") == 0) {
        static const char capability[] = "archive-proxy-v1";
        reply(c, 200, "text/plain", capability, sizeof(capability) - 1);
        return;
    }
    if (strcmp(path, "/__plugin__/space") == 0) { handle_space(c); return; }
    static int s_logged = 0;
    if (strncmp(path, "/__plugin__/", 12) == 0) {
        path += 11;
        if (s_logged++ < 12) diag("plugin: %s", path);
    }
    else if (strncmp(path, "/__hbas__/", 10) == 0) { proxy(c, raw, s_pbuf[w], sizeof(s_pbuf[w]), 1); return; }
    else if (strncmp(path, "/__global__/", 12) == 0) { proxy(c, raw, s_pbuf[w], sizeof(s_pbuf[w]), 2); return; }
    else if (strncmp(path, "/__rev__/mii/", 13) == 0) { proxy(c, raw, s_pbuf[w], sizeof(s_pbuf[w]), 3); return; }
    else if (strncmp(path, "/__archive__/", 13) == 0) {
        // Fixed route for captured MP4 files; this is not a general purpose proxy.
        const char *v = path + 13;
        bool valid = strlen(v) == 83 && v[14] == '/' && strcmp(v + 79, ".mp4") == 0;
        for (int i = 0; valid && i < 14; i++) valid = v[i] >= '0' && v[i] <= '9';
        for (int i = 15; valid && i < 79; i++) valid = hexv(v[i]) >= 0;
        if (!valid) { reply(c, 404, "text/plain", "not found", 9); return; }
        proxy(c, raw, s_pbuf[w], sizeof(s_pbuf[w]), 4);
        return;
    }
    else if (s_proxy) {
        // The original eShop images the console got for itself (assets.cpp), from memory.
        uint32_t alen = 0;
        const uint8_t *img = assets_find(path, &alen);
        if (img) { reply_cached_asset(c, "image/png", img, (int) alen); return; }
        proxy(c, raw, s_pbuf[w], sizeof(s_pbuf[w]));
        return;
    }
    if (strcmp(path, "/grev/mii_up") == 0) { handle_mii_up(c); return; }
    if (strncmp(path, "/grev/", 6) == 0) { handle_grev(c, path + 6, q); return; } // own thread, no lock
    OSLockMutex(&s_apiMutex);

    if (strcmp(path, "/nus/enqueue") == 0) handle_nus_enqueue(c, q);
    else if (strcmp(path, "/nus/status") == 0) handle_nus_status(c, q);
    else if (strcmp(path, "/nus/cancel") == 0) handle_nus_control(c, q, false);
    else if (strcmp(path, "/nus/retry") == 0) handle_nus_control(c, q, true);
    else if (strcmp(path, "/ping") == 0) handle_ping(c);
    else if (strcmp(path, "/mii.bmp") == 0) handle_mii(c);
    else if (strcmp(path, "/bgm") == 0) handle_bgm(c, q);
    else if (strcmp(path, "/lang") == 0) handle_lang(c, q);
    else if (strcmp(path, "/dl") == 0) handle_dl(c, q);
    else if (strcmp(path, "/cancel") == 0) handle_cancel(c);
    else if (strcmp(path, "/status") == 0) handle_status(c);
    else if (strcmp(path, "/installed") == 0) handle_installed(c, q, false);
    else if (strcmp(path, "/remove") == 0) handle_installed(c, q, true);
    else if (strcmp(path, "/sdscan") == 0) handle_sdscan(c);
    else if (strcmp(path, "/rmfile") == 0) handle_rmfile(c, q);
    else if (strcmp(path, "/titles") == 0) handle_titles(c);
    else if (strcmp(path, "/icon") == 0) handle_icon(c, q);
    else if (strcmp(path, "/server") == 0) handle_server(c, q);
    else if (strcmp(path, "/sizes") == 0) handle_sizes(c);
    else if (strcmp(path, "/space") == 0) handle_space(c);
    else if (strcmp(path, "/newsseen") == 0) { // the store showed the global news: LED off
        char rev[48];
        if (qparam(q, "rev", rev, sizeof(rev))) news_mark_seen(rev);
        reply_json(c, "{\"ok\":1}");
    }
    else if (strcmp(path, "/wup") == 0) handle_wup(c, q);
    else if (strcmp(path, "/wupstatus") == 0) handle_wupstatus(c);
    else reply(c, 404, "text/plain", "not found", 9);
    OSUnlockMutex(&s_apiMutex);
}

// ---------------------------------------------------------------------------
// Server threads. Designed "crash-only": the eShop can be killed at any instant (Aroma runs no
// exit hook for it), so nothing here relies on threads finishing normally. Each worker records
// the eShop instance it belongs to and a heartbeat; the Wii U Menu bumps the instance when the
// eShop closes, which marks every older thread and socket as dead without touching them.
// ---------------------------------------------------------------------------
volatile uint32_t g_es_instance = 1;          // bumped by the Wii U Menu each time an applet closes
static int s_lsock = -1;                      // listening socket of the current server
static uint32_t s_lsockInst = 0;              // instance that opened it (its number means nothing elsewhere)
static int s_port = 0;
static int s_requests = 0;
static volatile int s_gen = 0;                // current generation (one per server start)
static int s_curSet = -1;
static volatile uint32_t s_wInst[NSLOTS];     // instance each worker was started in
static volatile OSTime s_wBeat[NSLOTS];       // last sign of life
static volatile bool s_wLive[NSLOTS];         // set while the worker runs (stays set if it is killed)
static volatile int s_healing = 0;

#define BEAT_DEAD_MS 20000 // a worker of this instance silent this long is gone (it beats every 0.5 s while waiting)

static int my_slot() {
    OSThread *t = OSGetCurrentThread();
    for (int i = 0; i < NSLOTS; i++) if (t == &s_wThread[i]) return i;
    return -1;
}
static void beat() {
    int i = my_slot();
    if (i >= 0) s_wBeat[i] = OSGetTime();
}
static bool slot_free(int i) {
    if (!s_wLive[i] || s_wInst[i] != g_es_instance) return true; // finished, or its eShop is gone
    return OSTicksToMilliseconds(OSGetTime() - s_wBeat[i]) > BEAT_DEAD_MS;
}

// Waits up to ms for s to have data (or a connection). False on timeout, error, closing or a new launch.
static bool wait_readable(int s, int ms, int gen) { // declared before handle()
    if (s < 0 || s >= NSYSNET_FD_SETSIZE) return true; // cannot select: let the call block
    for (int t = 0; t < ms; t += 500) {
        beat();
        if ((gen && gen != s_gen) || s_closing) return false;
        nsysnet_fd_set fs;
        struct nsysnet_timeval tv = {0, 500000};
        NSYSNET_FD_ZERO(&fs);
        NSYSNET_FD_SET(s, &fs);
        int r = RPLWRAP(select)(s + 1, &fs, nullptr, nullptr, &tv);
        if (r > 0) return true;
        if (r < 0) return false;
    }
    return false;
}

// Each worker accepts and serves connections on its own, so an idle connection that the browser
// opened in advance cannot hold up the others. It leaves within 0.5 s of a new start or a close.
static void serve_loop(int slot, int gen, int ls) {
    s_wInst[slot] = g_es_instance;
    s_wBeat[slot] = OSGetTime();
    s_wLive[slot] = true;
    int bad = 0;
    for (;;) {
        s_wBeat[slot] = OSGetTime();
        if (gen != s_gen || s_closing) break;
        nsysnet_fd_set fs;
        struct nsysnet_timeval tv = {0, 500000};
        int r = 1;
        if (ls < NSYSNET_FD_SETSIZE) {
            NSYSNET_FD_ZERO(&fs);
            NSYSNET_FD_SET(ls, &fs);
            r = RPLWRAP(select)(ls + 1, &fs, nullptr, nullptr, &tv);
            if (r == 0) continue; // nothing yet: check again
        }
        int c = r > 0 ? RPLWRAP(accept)(ls, nullptr, nullptr) : -1;
        if (c >= 0) {
            bad = 0;
            if (++s_requests <= 3) diag("server: request %d received (thread %d)", s_requests, slot);
            handle(c, slot);
            RPLWRAP(socketclose)(c);
            continue;
        }
        if (gen != s_gen || s_closing) break;
        static int s_acceptErr = 0;
        if (s_acceptErr++ < 3) diag("server: accept failed (%d) thread %d", RPLWRAP(socketlasterr)(), slot);
        if (++bad >= 10) { // the socket library is gone: this launch is over
            g_srv_state = 0;
            break;
        }
        OSSleepTicks(OSMillisecondsToTicks(50));
    }
    s_wLive[slot] = false;
}
static volatile int s_startLs = -1;
static int worker_main(int arg, const char **) {
    serve_loop(arg & 0xff, arg >> 8, s_startLs);
    return 0;
}

static int free_set() {
    for (int i = 0; i < NSETS; i++) {
        int k = (s_curSet + 1 + i + NSETS) % NSETS; // prefer the set not used last time
        bool ok = true;
        for (int w = 0; w < NWORKERS; w++) ok &= slot_free(k * NWORKERS + w);
        if (ok) return k;
    }
    return -1;
}

// True if workers of the current server are running in this eShop instance.
bool local_server_alive() {
    if (g_srv_state != 1 || s_lsock < 0 || s_lsockInst != g_es_instance || s_curSet < 0) return false;
    for (int w = 0; w < NWORKERS; w++) {
        int i = s_curSet * NWORKERS + w;
        if (s_wLive[i] && s_wInst[i] == g_es_instance && OSTicksToMilliseconds(OSGetTime() - s_wBeat[i]) < 3000) return true;
    }
    return false;
}

int local_server_port() { return s_port > 0 ? s_port : 80; }

// The plugin's own threads must not trigger launch handling from the hooks.
bool local_server_own_thread() {
    OSThread *t = OSGetCurrentThread();
    if (t == &s_dlThread || t == &s_srvThread || t == &s_spThread) return true;
    return my_slot() >= 0;
}

static void start_workers(int ls) {
    // Workers of this same instance (a second start) leave within 0.5 s once s_gen changes.
    int set = free_set();
    for (int i = 0; set < 0 && i < 40; i++) {
        OSSleepTicks(OSMillisecondsToTicks(25));
        set = free_set();
    }
    if (set < 0) {
        g_srv_state = -4;
        diag("server: all %d thread groups are still busy", NSETS);
        return;
    }
    int gen = s_gen + 1;
    if (gen > 0xffffff) gen = 1;
    s_gen     = gen;
    s_curSet  = set;
    s_startLs = ls;
    int made  = 0;
    for (int w = 0; w < NWORKERS; w++) {
        int slot = set * NWORKERS + w;
        s_wLive[slot] = false;
        memset(&s_wThread[slot], 0, sizeof(s_wThread[slot]));
        if (OSCreateThread(&s_wThread[slot], worker_main, slot | (gen << 8), nullptr, s_wStack[slot] + sizeof(s_wStack[slot]),
                           sizeof(s_wStack[slot]), 12, (OSThreadAttributes) (OS_THREAD_ATTRIB_AFFINITY_ANY | OS_THREAD_ATTRIB_DETACHED))) {
            OSSetThreadName(&s_wThread[slot], "eShop-U worker");
            s_wInst[slot] = g_es_instance;
            s_wBeat[slot] = OSGetTime();
            s_wLive[slot] = true; // counts as running from now on (the thread sets it again)
            OSResumeThread(&s_wThread[slot]);
            made++;
        }
    }
    g_srv_state = made ? 1 : -3;
    diag("server: %d new threads (group %d, generation %d, instance %u) on 127.0.0.1:%d", made, set, gen,
         (unsigned) g_es_instance, s_port);
}

static int srv_main(int, const char **) {
    // direct mode (no proxy): listen on LOCAL_PORT
    int one = 1;
    struct sockaddr_in a;
    int ls = RPLWRAP(socket)(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (ls < 0) { g_srv_state = -1; diag("server: socket() failed (%d)", RPLWRAP(socketlasterr)()); return 0; }
    RPLWRAP(setsockopt)(ls, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    memset(&a, 0, sizeof(a));
    a.sin_family      = AF_INET;
    a.sin_port        = htons(LOCAL_PORT);
    a.sin_addr.s_addr = htonl(INADDR_ANY);
    if (RPLWRAP(bind)(ls, (struct sockaddr *) &a, sizeof(a)) < 0 || RPLWRAP(listen)(ls, 4) < 0) {
        diag("server: bind/listen on %d failed (%d)", LOCAL_PORT, RPLWRAP(socketlasterr)());
        RPLWRAP(socketclose)(ls);
        g_srv_state = -2;
        return 0;
    }
    s_port      = LOCAL_PORT;
    s_lsock     = ls;
    s_lsockInst = g_es_instance;
    start_workers(ls);
    return 0;
}

// Ports for the proxy. Port 80 comes first and is opened with SO_REUSEADDR: after a close it
// stays "in use" for a while (old connections in TIME_WAIT), and moving to another port changed
// the page URL, which broke every launch that was not detected exactly. The sockets of a closed
// eShop are gone with its process, so reusing the port is safe.
static const int PROXY_PORTS[] = {80, 8080, 8081, 8082, 8083};

// Closes the listening socket, only if this eShop instance opened it (in a new process that
// number may belong to one of the eShop's own sockets).
static void close_listen() {
    int ls = s_lsock;
    bool mine = ls >= 0 && s_lsockInst == g_es_instance;
    s_lsock = -1;
    if (mine) {
        RPLWRAP(shutdown)(ls, 2);
        RPLWRAP(socketclose)(ls);
    }
}

static int open_port(int port) {
    int ls = RPLWRAP(socket)(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (ls < 0) { diag("proxy: socket() failed (%d)", RPLWRAP(socketlasterr)()); return -2; }
    int one = 1;
    RPLWRAP(setsockopt)(ls, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    struct sockaddr_in a;
    memset(&a, 0, sizeof(a));
    a.sin_family      = AF_INET;
    a.sin_port        = htons(port);
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK); // only the console itself
    if (RPLWRAP(bind)(ls, (struct sockaddr *) &a, sizeof(a)) < 0 || RPLWRAP(listen)(ls, 16) < 0) {
        diag("proxy: 127.0.0.1:%d is busy (%d)", port, RPLWRAP(socketlasterr)());
        RPLWRAP(socketclose)(ls);
        return -1;
    }
    return ls;
}

static int open_proxy_ports(bool enable, int onlyPort) {
    s_gen = s_gen + 1; // workers of a previous start in this same eShop leave within 0.5 s
    close_listen();
    s_proxy   = false;
    s_upOk    = false;
    s_proxied = 0;
    s_closing = false;
    if (!enable) return 0;
    socket_lib_init(); // the applet does it too; harmless
    OSTime t0 = OSGetTime();
    for (int port : PROXY_PORTS) {
        if (onlyPort && port != onlyPort) continue;
        int ls = open_port(port);
        if (ls == -2) return 0;
        if (ls < 0) continue;
        s_lsock     = ls;
        s_lsockInst = g_es_instance;
        s_port      = port;
        s_proxy     = true;
    diag("proxy: 127.0.0.1:%d ready (%u ms, instance %u)", port, (unsigned) OSTicksToMilliseconds(OSGetTime() - t0),
             (unsigned) g_es_instance);
        return port;
    }
    diag("proxy: no free port available");
    return 0;
}

int local_server_open_proxy(bool enable) { return open_proxy_ports(enable, 0); }

void local_server_start() {
    OSInitMutex(&s_apiMutex);
    OSInitMutex(&s_nusStatusMutex);
    OSInitMutex(&s_upMutex);
    nus_engine_init();
    s_upOk = s_glOk = s_hbOk = false; // the network may have changed since the last launch
    s_proxied = 0;
    socket_lib_init(); // already done by the applet; harmless
    s_requests = 0;
    s_closing  = false;
    if (s_dlState != DL_DONE && s_dlState != DL_ERROR && s_dlState != DL_CANCELLED) s_dlState = DL_IDLE; // a download cut by closing the eShop
    if (s_spState == 2) s_spState = 0; // measure again on this launch (when a WUP page asks)
    if (s_lsock >= 0 && s_lsockInst == g_es_instance) { // proxy mode: the socket is open already
        start_workers(s_lsock);
        return;
    }
    if (free_set() < 0) { g_srv_state = -4; diag("server: threads are busy"); return; }
    if (!start_thread(&s_srvThread, s_srvStack, sizeof(s_srvStack), srv_main, "eShop-U server")) {
        g_srv_state = -3;
        diag("server: OSCreateThread failed");
    } else {
        diag("server: thread created");
    }
}

// The browser is connecting to our address but no server of this instance is running (the start
// was missed, or the server died): start one right now on that port.
void local_server_heal(int port) {
    if (s_closing || !g_cfg.enabled || !g_cfg.proxy) return;
    if (__atomic_exchange_n(&s_healing, 1, __ATOMIC_SEQ_CST)) { // another thread is doing it
        for (int i = 0; s_healing && i < 60; i++) OSSleepTicks(OSMillisecondsToTicks(25));
        return;
    }
    if (!local_server_alive()) {
        diag("server: page connected to 127.0.0.1:%d with no server; starting now", port);
        if (open_proxy_ports(true, port) > 0) local_server_start();
    }
    __atomic_store_n(&s_healing, 0, __ATOMIC_SEQ_CST);
}

// The eShop is shutting down its sockets (socket_lib_finish): stop before the library goes away.
void local_server_closing() {
    s_closing   = true;
    s_gen       = s_gen + 1;
    g_srv_state = 0;
    dl_close_socket();
    close_listen();
}

// The eShop came back from socket_lib_finish (it initialises the library again).
void local_server_reopened() { s_closing = false; }

// Wii U Menu: the applet closed. Its threads and sockets died with its process; forget them.
void local_server_on_applet_closed() {
    s_grevBusy = 0;
    g_es_instance = g_es_instance + 1;

    // The eShop applet process and its worker threads are gone at this point.
    // Drop the host-side NUSspli state as well: otherwise s_nusReady would keep
    // referring to the previous applet instance and every later launch would
    // fail nus_host_applet_running() forever.
    s_nusReady = false;
    __atomic_store_n(&s_nusInstance, 0, __ATOMIC_SEQ_CST);
    for (unsigned i = 0; i < 16; ++i)
        __atomic_store_n(&s_nusCancelIds[i], 0, __ATOMIC_SEQ_CST);
    memset(s_nusStatus, 0, sizeof(s_nusStatus));
    memset(s_nusStatusUsed, 0, sizeof(s_nusStatusUsed));
    s_nusStatusNextTerminal = 0;

    s_lsock     = -1;
    s_proxy     = false;
    s_closing   = false;
    g_srv_state = 0;
    s_healing   = 0;
    for (int i = 0; i < NSLOTS; i++) s_wLive[i] = false;
    if (s_dlState != DL_DONE && s_dlState != DL_ERROR && s_dlState != DL_IDLE && s_dlState != DL_CANCELLED) {
        snprintf(s_dlErr, sizeof(s_dlErr), "cerrado");
        if (s_dlState == DL_CANCELING) { s_dlErr[0] = '\0'; s_dlState = DL_CANCELLED; }
        else s_dlState = DL_ERROR; // a download cut by closing the eShop
    }
    if (s_spState == 1) s_spState = 0;
    if (s_wupState == WUP_CHECK || s_wupState == WUP_INSTALL) s_wupState = WUP_ERROR;
}

// Exit hooks of normal apps (never called for the eShop applet).
void local_server_stop(const char *) {}
