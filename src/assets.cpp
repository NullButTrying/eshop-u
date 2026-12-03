#include "assets.h"
#include "config.h"
#include "flim.h"
#include "sdfs.h"
#include "sha256.h"

#include <coreinit/thread.h>
#include <coreinit/time.h>
#include <nsysnet/_netdb.h>
#include <nsysnet/_socket.h>
#include <notifications/notifications.h>
#include <mocha/mocha.h>

#include <mbedtls/ctr_drbg.h>
#include <mbedtls/entropy.h>
#include <mbedtls/net_sockets.h>
#include <mbedtls/ssl.h>

#include <sys/stat.h>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <malloc.h>

// ---------------------------------------------------------------------------
// The images. Downloads are pinned to the SHA-256 of the original files, so the TLS connection
// only has to carry them: whatever arrives is checked before it is saved.
// ---------------------------------------------------------------------------
#define IMG_FS "fs:/vol/external01/wiiu/eshop-u/img"
#define ARCHIVE_HOST "raw.githubusercontent.com"
#define ARCHIVE_PATH "/Greeeeen-lol/Greeeeen-lol.github.io/main/geisha_wup.cdn.nintendo.net/geisha-wup.cdn.nintendo.net/"

struct Item {
    const char *name;
    const char *dir;  // under img/ (and /ninja/img/ in the page)
    const char *src;  // archive path to download, or nullptr
    const char *sha;  // SHA-256 of the download
    const char *grey; // made from this file with a grey palette
};

static const Item ITEMS[] = {
        {"bg_dialog.png", "geisha", "geisha/image/bg_dialog_01.png", "f07cd120bf6c44303cec00366c45e005880675e67cfac06dda58ab5b194f32cf", nullptr},
        {"eval_b1.png", "geisha", "gameaboutpage_files/img_data01_01_evaluation_balloon_01.png", "bf7922bb097d86f19f35d0805c6c197bd189c9fc6b6bcf0a13e4642b5140817d", nullptr},
        {"eval_b2.png", "geisha", "gameaboutpage_files/img_data01_01_evaluation_balloon_02.png", "8327e955d75a4d2f2f170d17ffedfa30ab29137ead4d8b257c7dbae8d7dc3734", nullptr},
        {"eval_b3.png", "geisha", "gameaboutpage_files/img_data01_01_evaluation_balloon_03.png", "b40914dc0db59a06af317a3df2db6362ef68b45b7c43e372be087bd9a5849c1a", nullptr},
        {"eval_b4.png", "geisha", "gameaboutpage_files/img_data01_01_evaluation_balloon_04.png", "7d1fa7178c86f41bb53d81dfec78bd1450f62d6980856f8f79a220b4b978bf66", nullptr},
        {"eval_b5.png", "geisha", "gameaboutpage_files/img_data01_01_evaluation_balloon_05.png", "5ce04b2ac86ab3680855eb0d5134f619a80d32a82fa099722c543a734b228a6e", nullptr},
        {"eval_balloon.png", "geisha", "geisha/image/data01_01/img_data01_01_evaluation_balloon.png", "4fa8955cc27173d00b08d0a22d75427cfc0b9253a691ae927ee300df4ec30850", nullptr},
        {"ico_money06_credit.png", "geisha", "geisha/image/buy/ico_money06_credit.png", "d9c601349e21f23e24af6d60f19e1b3e80dd572f94cffe7c70f0a4886f6c7e1f", nullptr},
        {"ico_money06_prepaid.png", "geisha", "geisha/image/money/ico_money06_prepaid.png", "f50d4cd42483c8185be6659b1866846a296c6e8eeeacfc3bbdc416e669f552c2", nullptr},
        {"menu.png", "geisha", "geisha/image/menu-s86d7c3ff7b.png", "9190a51631c16f5fc8b1a279853f72a6ea33a7f00946704bea9ed3751fe1b700", nullptr},
        {"pagination.png", "geisha", "geisha/image/pagination-s043213fe99.png", "bc4dac477efcc5cb62b2816561ec0806376cca7cf03bd28ed8e38ea7d7637dfa", nullptr},
        {"shot_back.png", "geisha", "geisha/image/data01_01/btn_data01_01_back.png", "2335d68d34305fae3038c1ea444dc5ace11778ad9f42f17ba601cb46b7fa853f", nullptr},
        {"stars_l.png", "geisha", "gameaboutpage_files/img_data01_01_evaluation_large_05.png", "773c2cbdc6bb1bd7d674b57dfd80a020130408f7dd976216d11aba0fd693a9af", nullptr},
        {"stars_s.png", "geisha", "gameaboutpage_files/img_data01_01_evaluation_small_05.png", "7cf1aec03b5b45e47de608aee8806bf81c81265184a997e9435c6bcdb7984828", nullptr},
        {"top.png", "geisha", "geisha/image/top-sf60fceedc4.png", "f737aca8e5895f35c718c195d66fa13450df19a31709a7c41686bdd9959aec71", nullptr},
        {"stars_l_off.png", "geisha", nullptr, nullptr, "stars_l.png"},
        {"stars_s_off.png", "geisha", nullptr, nullptr, "stars_s.png"},
        {"bg.png", "native", nullptr, nullptr, nullptr}, // from the eShop applet on the console
};
static const int NITEMS = sizeof(ITEMS) / sizeof(ITEMS[0]);

// ---------------------------------------------------------------------------
// In memory for the eShop. Plugin memory (BSS) is the same in every process; it is only written
// by the Wii U Menu while it has the screen, and s_count is set last.
// ---------------------------------------------------------------------------
static uint8_t s_blob[0x28000] __attribute__((aligned(0x40)));
static struct { uint32_t off, len; } s_ent[NITEMS];
static volatile int s_count = 0;

static void item_path(const Item &it, char *out, int cap) { snprintf(out, cap, IMG_FS "/%s/%s", it.dir, it.name); }

static bool have(const Item &it) {
    char p[128];
    item_path(it, p, sizeof(p));
    struct stat st;
    return stat(p, &st) == 0 && st.st_size > 0;
}

static int count_missing() {
    int n = 0;
    for (auto &it : ITEMS)
        if (!have(it)) n++;
    return n;
}

static int read_all(const char *path, uint8_t *buf, int cap) {
    FILE *f = fopen(path, "rb");
    if (!f) return -1;
    int n = (int) fread(buf, 1, (size_t) cap, f);
    bool more = n == cap && fgetc(f) != EOF;
    fclose(f);
    return more ? -1 : n;
}

static void load_all() {
    s_count = 0;
    __sync_synchronize();
    uint32_t used = 0;
    int n = 0;
    for (int i = 0; i < NITEMS; i++) {
        char p[128];
        item_path(ITEMS[i], p, sizeof(p));
        int got = read_all(p, s_blob + used, (int) (sizeof(s_blob) - used));
        s_ent[i].off = used;
        s_ent[i].len = got > 0 ? (uint32_t) got : 0;
        if (got > 0) {
            used += ((uint32_t) got + 3) & ~3u;
            n++;
        }
    }
    __sync_synchronize();
    s_count = n;
}

const uint8_t *assets_find(const char *path, uint32_t *len) {
    if (s_count <= 0 || strncmp(path, "/ninja/img/", 11) != 0) return nullptr;
    const char *rest = path + 11;
    for (int i = 0; i < NITEMS; i++) {
        size_t dl = strlen(ITEMS[i].dir);
        if (s_ent[i].len == 0 || strncmp(rest, ITEMS[i].dir, dl) != 0 || rest[dl] != '/' || strcmp(rest + dl + 1, ITEMS[i].name) != 0) continue;
        *len = s_ent[i].len;
        return s_blob + s_ent[i].off;
    }
    return nullptr;
}

int assets_count() { return s_count; }

// ---------------------------------------------------------------------------
// Thread state and status file
// ---------------------------------------------------------------------------
static OSThread s_thread __attribute__((aligned(16)));
static uint8_t *s_stack = nullptr;
#define STACK_SIZE 0x10000
static volatile bool s_run = false, s_started = false, s_paused = false;
static char s_status[2048];
static int s_statusLen = 0;

static void status(const char *fmt, ...) {
    if (s_statusLen >= (int) sizeof(s_status) - 2) return;
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(s_status + s_statusLen, sizeof(s_status) - s_statusLen - 1, fmt, ap);
    va_end(ap);
    if (n < 0) return;
    s_statusLen += n < (int) sizeof(s_status) - s_statusLen - 1 ? n : (int) sizeof(s_status) - s_statusLen - 2;
    s_status[s_statusLen++] = '\n';
    s_status[s_statusLen]   = '\0';
}

static bool write_file(const char *path, const void *data, size_t len) {
    char tmp[136];
    snprintf(tmp, sizeof(tmp), "%s.part", path);
    FILE *f = fopen(tmp, "wb");
    if (!f) return false;
    bool ok = fwrite(data, 1, len, f) == len;
    ok = fclose(f) == 0 && ok;
    if (ok) {
        remove(path);
        ok = rename(tmp, path) == 0;
    }
    if (!ok) remove(tmp);
    return ok;
}

static void make_dirs() {
    mkdir("fs:/vol/external01/wiiu", 0777);
    mkdir("fs:/vol/external01/wiiu/eshop-u", 0777);
    mkdir(IMG_FS, 0777);
    mkdir(IMG_FS "/geisha", 0777);
    mkdir(IMG_FS "/native", 0777);
}

// ---------------------------------------------------------------------------
// HTTPS client: mbedtls over the system sockets. Every wait is cut in 250 ms slices so stopping
// the thread (the Wii U Menu closing) never waits on the network.
// ---------------------------------------------------------------------------
static bool wait_sock(int s, bool rd, int ms) {
    for (int t = 0; t < ms && s_run; t += 250) {
        nsysnet_fd_set fs;
        struct nsysnet_timeval tv = {0, 250000};
        NSYSNET_FD_ZERO(&fs);
        NSYSNET_FD_SET(s, &fs);
        int r = rd ? RPLWRAP(select)(s + 1, &fs, nullptr, nullptr, &tv) : RPLWRAP(select)(s + 1, nullptr, &fs, nullptr, &tv);
        if (r > 0) return true;
        if (r < 0) return false;
    }
    return false;
}

static int bio_send(void *ctx, const unsigned char *buf, size_t len) {
    int s = *(int *) ctx;
    if (!wait_sock(s, false, 10000)) return MBEDTLS_ERR_NET_SEND_FAILED;
    int r = RPLWRAP(send)(s, buf, (int) len, 0);
    return r > 0 ? r : MBEDTLS_ERR_NET_SEND_FAILED;
}

static int bio_recv(void *ctx, unsigned char *buf, size_t len) {
    int s = *(int *) ctx;
    if (!wait_sock(s, true, 15000)) return MBEDTLS_ERR_NET_RECV_FAILED;
    int r = RPLWRAP(recv)(s, buf, (int) len, 0);
    if (r == 0) return MBEDTLS_ERR_NET_CONN_RESET;
    return r > 0 ? r : MBEDTLS_ERR_NET_RECV_FAILED;
}

static int tcp_connect(const char *host, int port) {
    struct hostent *he = RPLWRAP(gethostbyname)(host);
    if (!he || !he->h_addr_list || !he->h_addr_list[0]) return -1;
    struct sockaddr_in a;
    memset(&a, 0, sizeof(a));
    a.sin_family = AF_INET;
    a.sin_port   = htons(port);
    memcpy(&a.sin_addr, he->h_addr_list[0], 4);
    int s = RPLWRAP(socket)(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s < 0) return -1;
    if (s >= NSYSNET_FD_SETSIZE) { RPLWRAP(socketclose)(s); return -1; }
    int one = 1;
    RPLWRAP(setsockopt)(s, SOL_SOCKET, SO_NBIO, &one, sizeof(one));
    RPLWRAP(connect)(s, (struct sockaddr *) &a, sizeof(a));
    bool ok = wait_sock(s, false, 8000);
    if (ok) {
        int err = 0;
        socklen_t el = sizeof(err);
        ok = RPLWRAP(getsockopt)(s, SOL_SOCKET, SO_ERROR, &err, &el) == 0 && err == 0;
    }
    if (!ok) { RPLWRAP(socketclose)(s); return -1; }
    RPLWRAP(setsockopt)(s, SOL_SOCKET, SO_BIO, &one, sizeof(one)); // blocking again: every call waits on select first
    return s;
}

struct Tls {
    mbedtls_entropy_context ent;
    mbedtls_ctr_drbg_context drbg;
    mbedtls_ssl_config conf;
    bool ready;
};

static bool tls_init(Tls &t) {
    mbedtls_entropy_init(&t.ent);
    mbedtls_ctr_drbg_init(&t.drbg);
    mbedtls_ssl_config_init(&t.conf);
    t.ready = mbedtls_ctr_drbg_seed(&t.drbg, mbedtls_entropy_func, &t.ent, (const unsigned char *) "eShop-U", 7) == 0 &&
              mbedtls_ssl_config_defaults(&t.conf, MBEDTLS_SSL_IS_CLIENT, MBEDTLS_SSL_TRANSPORT_STREAM, MBEDTLS_SSL_PRESET_DEFAULT) == 0;
    if (t.ready) {
        // The files are public and each one is checked against its SHA-256 before it is used,
        // so the server certificate is not what protects them (and no CA list has to be kept).
        mbedtls_ssl_conf_authmode(&t.conf, MBEDTLS_SSL_VERIFY_NONE);
        mbedtls_ssl_conf_rng(&t.conf, mbedtls_ctr_drbg_random, &t.drbg);
    }
    return t.ready;
}

static void tls_free(Tls &t) {
    mbedtls_ssl_config_free(&t.conf);
    mbedtls_ctr_drbg_free(&t.drbg);
    mbedtls_entropy_free(&t.ent);
}

// GET https://host/path. Returns the body length (body copied to the start of buf) or a negative
// step number: -1 connect, -2 handshake, -3 request, -4 read, -5 HTTP status, -6 too big.
static int https_get(Tls &t, const char *host, const char *path, uint8_t *buf, int cap, int *detail) {
    *detail = 0;
    int s = tcp_connect(host, 443);
    if (s < 0) return -1;
    mbedtls_ssl_context ssl;
    mbedtls_ssl_init(&ssl);
    int res = -2, r = mbedtls_ssl_setup(&ssl, &t.conf);
    if (r == 0) r = mbedtls_ssl_set_hostname(&ssl, host);
    if (r == 0) {
        mbedtls_ssl_set_bio(&ssl, &s, bio_send, bio_recv, nullptr);
        while ((r = mbedtls_ssl_handshake(&ssl)) == MBEDTLS_ERR_SSL_WANT_READ || r == MBEDTLS_ERR_SSL_WANT_WRITE)
            if (!s_run) break;
    }
    int got = 0;
    if (r == 0) {
        char req[400];
        int n = snprintf(req, sizeof(req), "GET %s HTTP/1.0\r\nHost: %s\r\nUser-Agent: eShop-U\r\nConnection: close\r\n\r\n", path, host);
        int sent = 0;
        while (sent < n && (r = mbedtls_ssl_write(&ssl, (const unsigned char *) req + sent, n - sent)) > 0) sent += r;
        res = sent == n ? 0 : -3;
        while (res == 0) {
            if (got >= cap) { res = -6; break; }
            r = mbedtls_ssl_read(&ssl, buf + got, cap - got);
            if (r > 0) { got += r; continue; }
            if (r == MBEDTLS_ERR_SSL_WANT_READ || r == MBEDTLS_ERR_SSL_WANT_WRITE) continue;
            if (r != 0 && r != MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY && r != MBEDTLS_ERR_NET_CONN_RESET) res = -4;
            break;
        }
        if (res == 0) mbedtls_ssl_close_notify(&ssl);
    }
    if (r < 0 && res != -6) *detail = r;
    mbedtls_ssl_free(&ssl);
    RPLWRAP(socketclose)(s);
    if (res != 0) return res;
    if (got < 12 || strncmp((char *) buf, "HTTP/1.", 7) != 0) return -5;
    if (strncmp((char *) buf + 8, " 200", 4) != 0) { *detail = atoi((char *) buf + 9); return -5; }
    uint8_t *body = nullptr;
    for (int i = 0; i + 3 < got; i++)
        if (memcmp(buf + i, "\r\n\r\n", 4) == 0) { body = buf + i + 4; break; }
    if (!body) return -5;
    int len = got - (int) (body - buf);
    memmove(buf, body, len);
    return len;
}

// ---------------------------------------------------------------------------
// The work of one round
// ---------------------------------------------------------------------------
static bool sink_file(void *ctx, const void *d, size_t n) { return fwrite(d, 1, n, (FILE *) ctx) == n; }

// The background of the eShop applet itself: layouts/bodies/WaveCurtain.arc -> timg/BG_00^i.bflim.
static bool make_bg(const Item &it) {
    static SdSession s;
    static const char *const IDS[] = {"1001400a", "1001410a", "1001420a", "1001430a", "1001450a", "1001460a"};
    const int CAP = 0x20000;
    uint8_t *arc = (uint8_t *) memalign(0x40, CAP);
    if (!arc) { status("error %s: sin memoria", it.name); return false; }
    int n = -1, how = 0;
    // System files need a client with full access. In the Wii U Menu the SD mounts without Mocha,
    // so the client is unlocked here on purpose.
    if (sd_begin(s)) {
        bool unlocked = sd_unlock(s);
        for (const char *id : IDS) {
            char p[128];
            snprintf(p, sizeof(p), "/vol/storage_mlc01/sys/title/00050030/%s/content/layouts/bodies/WaveCurtain.arc", id);
            n = sd_read_abs(s, p, arc, CAP);
            if (n > 0) { how = 1; break; }
        }
        sd_end(s);
        if (n <= 0) status("aviso %s: lectura directa sin exito (desbloqueo %d)", it.name, unlocked ? 1 : 0);
    }
    if (n <= 0 && Mocha_InitLibrary() == MOCHA_RESULT_SUCCESS) { // else through a Mocha mount of the system storage
        if (Mocha_MountFS("eshopu_bg", nullptr, "/vol/storage_mlc01") == MOCHA_RESULT_SUCCESS) {
            for (const char *id : IDS) {
                char p[128];
                snprintf(p, sizeof(p), "eshopu_bg:/sys/title/00050030/%s/content/layouts/bodies/WaveCurtain.arc", id);
                n = read_all(p, arc, CAP);
                if (n > 0) { how = 2; break; }
            }
            Mocha_UnmountFS("eshopu_bg");
        }
        Mocha_DeInitLibrary();
    }
    if (n <= 0 || n >= CAP) { free(arc); status("error %s: no se pudo leer el applet de la eShop (%d)", it.name, n); return false; }
    status("%s: applet leido (%d bytes, via %s)", it.name, n, how == 1 ? "FS" : "Mocha");
    const size_t BIG = 0x100000;
    uint8_t *big = (uint8_t *) malloc(BIG);
    size_t m = big ? arc_inflate(arc, (size_t) n, big, BIG) : 0;
    free(arc);
    const uint8_t *fl = nullptr;
    size_t flLen = 0;
    bool ok = m > 0 && sarc_find(big, m, "timg/BG_00^i.bflim", &fl, &flLen);
    if (!ok) { free(big); status("error %s: textura no encontrada", it.name); return false; }
    char path[128], tmp[136];
    item_path(it, path, sizeof(path));
    snprintf(tmp, sizeof(tmp), "%s.part", path);
    FILE *f = fopen(tmp, "wb");
    ok = f && flim_to_png(fl, flLen, sink_file, f);
    if (f) ok = fclose(f) == 0 && ok;
    free(big);
    if (ok) {
        remove(path);
        ok = rename(tmp, path) == 0;
    }
    if (!ok) remove(tmp);
    status("%s %s: del applet de la eShop", ok ? "ok" : "error", it.name);
    return ok;
}

static bool make_grey(const Item &it, uint8_t *buf, int cap) {
    char src[128], dst[128];
    snprintf(src, sizeof(src), IMG_FS "/%s/%s", it.dir, it.grey);
    item_path(it, dst, sizeof(dst));
    int n = read_all(src, buf, cap / 2);
    bool ok = n > 0 && png_grey_palette(buf, (size_t) n, buf + cap / 2) && write_file(dst, buf + cap / 2, (size_t) n);
    status("%s %s: gris de %s", ok ? "ok" : "error", it.name, it.grey);
    return ok;
}

static bool download(Tls &t, const Item &it, uint8_t *buf, int cap) {
    char path[300];
    snprintf(path, sizeof(path), ARCHIVE_PATH "%s", it.src);
    int detail = 0;
    int n = https_get(t, ARCHIVE_HOST, path, buf, cap, &detail);
    if (n <= 0) { status("error %s: descarga paso %d (%d / -0x%04X)", it.name, n, detail, detail < 0 ? -detail : 0); return false; }
    Sha256 c;
    char hex[65];
    sha256_init(c);
    sha256_update(c, buf, (size_t) n);
    sha256_hex(c, hex);
    if (strcmp(hex, it.sha) != 0) { status("error %s: SHA-256 distinto (%d bytes)", it.name, n); return false; }
    char dst[128];
    item_path(it, dst, sizeof(dst));
    bool ok = write_file(dst, buf, (size_t) n);
    status("%s %s: descargado (%d bytes)", ok ? "ok" : "error", it.name, n);
    return ok;
}

// Returns how many files it made.
static int work_round() {
    make_dirs();
    const int CAP = 0x10000;
    uint8_t *buf = (uint8_t *) malloc(CAP);
    if (!buf) { status("error: sin memoria"); return 0; }
    int made = 0;
    Tls t;
    bool tlsOk = false, tlsTried = false;
    for (int pass = 0; pass < 2; pass++) { // downloads first, then what is made from them
        for (const Item &it : ITEMS) {
            if (!s_run || s_paused) break;
            if (have(it)) continue;
            bool derived = it.grey != nullptr;
            if ((pass == 0) == derived) continue;
            if (it.src) {
                if (!tlsTried) {
                    tlsTried = true;
                    tlsOk    = tls_init(t);
                    if (!tlsOk) status("error: no se pudo iniciar TLS");
                }
                if (tlsOk && download(t, it, buf, CAP)) made++;
            } else if (it.grey) {
                if (make_grey(it, buf, CAP)) made++;
            } else if (make_bg(it)) {
                made++;
            }
        }
    }
    if (tlsTried) tls_free(t);
    free(buf);
    return made;
}

static int assets_main(int, const char **) {
    bool first = true, madeAny = false;
    int tries = 0;
    OSTime next = OSGetTime();
    while (s_run) {
        OSSleepTicks(OSMillisecondsToTicks(250));
        if (s_paused || OSGetTime() < next) continue;
        if (count_missing() == 0) { load_all(); break; }
        if (first) { // show what there is now, and give the network time to come up
            load_all();
            first = false;
            next  = OSGetTime() + OSMillisecondsToTicks(15000);
            continue;
        }
        s_statusLen = 0;
        status("eShop-U: imagenes originales de la eShop (uso personal)");
        int made = work_round();
        madeAny |= made > 0;
        if (s_paused || !s_run) { next = OSGetTime() + OSMillisecondsToTicks(5000); continue; }
        load_all();
        int missing = count_missing();
        status("faltan %d de %d", missing, NITEMS);
        write_file(IMG_FS "/estado.txt", s_status, (size_t) s_statusLen);
        if (missing == 0) {
            if (madeAny) NotificationModule_AddInfoNotification("eShop-U: aspecto original de la eShop listo");
            break;
        }
        if (++tries >= 3) break; // again the next time the Wii U Menu starts
        next = OSGetTime() + OSMillisecondsToTicks(120000);
    }
    s_run = false;
    return 0;
}

void assets_start() {
    if (s_started || !g_cfg.assets) return;
    if (s_count == NITEMS) return; // all loaded already (plugin memory survives app switches)
    if (!s_stack) s_stack = (uint8_t *) memalign(16, STACK_SIZE);
    if (!s_stack) return;
    s_run    = true;
    s_paused = false;
    if (!OSCreateThread(&s_thread, assets_main, 0, nullptr, s_stack + STACK_SIZE, STACK_SIZE, 30, OS_THREAD_ATTRIB_AFFINITY_ANY)) {
        s_run = false;
        return;
    }
    OSSetThreadName(&s_thread, "eShop-U assets");
    OSResumeThread(&s_thread);
    s_started = true;
}

void assets_stop() {
    if (!s_started) return;
    s_run = false;
    int r;
    OSJoinThread(&s_thread, &r);
    s_started = false;
}

void assets_pause(bool paused) { s_paused = paused; }
