#include "assets.h"
#include "config.h"
#include "i18n.h"
#include "flim.h"
#include "https.h"
#include "sdfs.h"
#include "sha256.h"

#include <coreinit/thread.h>
#include <coreinit/time.h>
#include <notifications/notifications.h>
#include <mocha/mocha.h>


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
// Nintendo sprite sheets and payment icons are recolored in memory for the active theme.
// Dark variants are generated here too, so the Wii U applet does not depend on CSS filters.
static uint8_t s_tintBlob[5][0x20000] __attribute__((aligned(0x40)));
static struct { uint32_t off, len; } s_tintEnt[5][10];
static uint8_t s_reviewDarkBlob[0x20000] __attribute__((aligned(0x40)));
static struct { uint32_t off, len; } s_reviewDarkEnt[10];
static const char *const REVIEW_ASSETS[] = {
    "eval_balloon.png", "stars_l_off.png", "stars_s_off.png", "stars_l.png", "stars_s.png",
    "eval_b1.png", "eval_b2.png", "eval_b3.png", "eval_b4.png", "eval_b5.png"
};
static const char *const REVIEW_DARK_FILES[] = {
    "eval_balloon_dark.png", "stars_l_off_dark.png", "stars_s_off_dark.png", "stars_l_dark.png", "stars_s_dark.png",
    "eval_b1_dark.png", "eval_b2_dark.png", "eval_b3_dark.png", "eval_b4_dark.png", "eval_b5_dark.png"
};
static const char *const TINT_THEMES[] = {"orange", "blue", "green", "pretendo", "protarium"};
static const double TINT_HUES[] = {30.0, 210.0, 140.0, 270.0, 350.0};
static const char *const TINT_SPRITES[] = {
    "menu.png", "top.png", "pagination.png", "ico_money06_credit.png", "ico_money06_prepaid.png"
};
static const int NTINT_THEMES = sizeof(TINT_THEMES) / sizeof(TINT_THEMES[0]);
static const int NTINT_SPRITES = sizeof(TINT_SPRITES) / sizeof(TINT_SPRITES[0]);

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
    for (int t = 0; t < NTINT_THEMES; t++) {
        uint32_t tintUsed = 0;
        for (int s = 0; s < NTINT_SPRITES; s++) {
            int source = -1;
            for (int i = 0; i < NITEMS; i++)
                if (!strcmp(ITEMS[i].dir, "geisha") && !strcmp(ITEMS[i].name, TINT_SPRITES[s])) { source = i; break; }
            if (source < 0 || !s_ent[source].len || tintUsed >= sizeof(s_tintBlob[t])) continue;
            const uint8_t *src = s_blob + s_ent[source].off;
            size_t made = 0;
            s_tintEnt[t][s].off = tintUsed;
            s_tintEnt[t][s].len = 0;
            // The orange page already uses the original sprite files; only payment aliases need tinting.
            if (t > 0 && png_recolor_orange(src, s_ent[source].len, TINT_HUES[t],
                                            s_tintBlob[t] + tintUsed, sizeof(s_tintBlob[t]) - tintUsed, &made)) {
                s_tintEnt[t][s].len = (uint32_t) made;
                tintUsed += ((uint32_t) made + 3) & ~3u;
            }
            int darkIndex = s + NTINT_SPRITES;
            s_tintEnt[t][darkIndex].off = tintUsed;
            s_tintEnt[t][darkIndex].len = 0;
            if (s < 3 && png_recolor_orange_dark(src, s_ent[source].len, TINT_HUES[t], s + 1,
                                                  s_tintBlob[t] + tintUsed, sizeof(s_tintBlob[t]) - tintUsed, &made)) {
                s_tintEnt[t][darkIndex].len = (uint32_t) made;
                tintUsed += ((uint32_t) made + 3) & ~3u;
            }
        }
    }
    uint32_t reviewUsed = 0;
    for (int r = 0; r < 10; r++) {
        int source = -1;
        for (int i = 0; i < NITEMS; i++)
            if (!strcmp(ITEMS[i].dir, "geisha") && !strcmp(ITEMS[i].name, REVIEW_ASSETS[r])) { source = i; break; }
        s_reviewDarkEnt[r].off = reviewUsed;
        s_reviewDarkEnt[r].len = 0;
        if (source < 0 || !s_ent[source].len || reviewUsed >= sizeof(s_reviewDarkBlob)) continue;
        size_t made = 0;
        int kind = r == 0 ? 4 : (r <= 2 ? 5 : 6);
        if (png_dark_review_asset(s_blob + s_ent[source].off, s_ent[source].len, kind,
                                  s_reviewDarkBlob + reviewUsed, sizeof(s_reviewDarkBlob) - reviewUsed, &made)) {
            s_reviewDarkEnt[r].len = (uint32_t) made;
            reviewUsed += ((uint32_t) made + 3) & ~3u;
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
    if (!strncmp(rest, "geisha/", 7)) {
        const char *name = rest + 7;
        for (int r = 0; r < 10; r++) if (!strcmp(name, REVIEW_DARK_FILES[r]) && s_reviewDarkEnt[r].len) {
            *len = s_reviewDarkEnt[r].len;
            return s_reviewDarkBlob + s_reviewDarkEnt[r].off;
        }
        for (int t = 0; t < NTINT_THEMES; t++) for (int s = 0; s < NTINT_SPRITES; s++) {
            char themed[64];
            if (t > 0) {
                snprintf(themed, sizeof(themed), "%.*s-%s.png", (int) (strlen(TINT_SPRITES[s]) - 4),
                         TINT_SPRITES[s], TINT_THEMES[t]);
                if (!strcmp(name, themed) && s_tintEnt[t][s].len) {
                    *len = s_tintEnt[t][s].len;
                    return s_tintBlob[t] + s_tintEnt[t][s].off;
                }
            }
            if (s < 3) {
                if (t == 0) snprintf(themed, sizeof(themed), "%.*s-dark.png", (int) (strlen(TINT_SPRITES[s]) - 4), TINT_SPRITES[s]);
                else snprintf(themed, sizeof(themed), "%.*s-%s-dark.png", (int) (strlen(TINT_SPRITES[s]) - 4),
                              TINT_SPRITES[s], TINT_THEMES[t]);
                int darkIndex = s + NTINT_SPRITES;
                if (!strcmp(name, themed) && s_tintEnt[t][darkIndex].len) {
                    *len = s_tintEnt[t][darkIndex].len;
                    return s_tintBlob[t] + s_tintEnt[t][darkIndex].off;
                }
            }
        }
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
static volatile bool s_run = false, s_started = false, s_paused = false, s_busy = false;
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

static void migrate_image_status_name() {
    struct stat oldStatus, newStatus;
    if (stat(IMG_FS "/estado.txt", &oldStatus) == 0) {
        if (stat(IMG_FS "/status.txt", &newStatus) == 0) {
            remove(IMG_FS "/estado.txt");
        } else if (rename(IMG_FS "/estado.txt", IMG_FS "/status.txt") == 0) {
            FILE *f = fopen(IMG_FS "/status.txt", "w");
            if (f) { fputs("Legacy image download report migrated to status.txt.\n", f); fclose(f); }
        }
    }
}

static void make_dirs() {
    mkdir("fs:/vol/external01/wiiu", 0777);
    mkdir("fs:/vol/external01/wiiu/eshop-u", 0777);
    mkdir(IMG_FS, 0777);
    mkdir(IMG_FS "/geisha", 0777);
    mkdir(IMG_FS "/native", 0777);
    migrate_image_status_name();
}

static bool keep_going() { return s_run && !s_paused; }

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
    if (!arc) { status("error %s: out of memory", it.name); return false; }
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
        if (n <= 0) status("warning %s: direct read failed (unlocked=%d)", it.name, unlocked ? 1 : 0);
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
    if (n <= 0 || n >= CAP) { free(arc); status("error %s: could not read the eShop applet (%d)", it.name, n); return false; }
    status("%s: applet read (%d bytes, via %s)", it.name, n, how == 1 ? "FS" : "Mocha");
    const size_t BIG = 0x100000;
    uint8_t *big = (uint8_t *) malloc(BIG);
    size_t m = big ? arc_inflate(arc, (size_t) n, big, BIG) : 0;
    free(arc);
    const uint8_t *fl = nullptr;
    size_t flLen = 0;
    bool ok = m > 0 && sarc_find(big, m, "timg/BG_00^i.bflim", &fl, &flLen);
    if (!ok) { free(big); status("error %s: texture not found", it.name); return false; }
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
    status("%s %s: from the eShop applet", ok ? "ok" : "error", it.name);
    return ok;
}

static bool make_grey(const Item &it, uint8_t *buf, int cap) {
    char src[128], dst[128];
    snprintf(src, sizeof(src), IMG_FS "/%s/%s", it.dir, it.grey);
    item_path(it, dst, sizeof(dst));
    int n = read_all(src, buf, cap / 2);
    bool ok = n > 0 && png_grey_palette(buf, (size_t) n, buf + cap / 2) && write_file(dst, buf + cap / 2, (size_t) n);
    status("%s %s: grayscale from %s", ok ? "ok" : "error", it.name, it.grey);
    return ok;
}

static bool download(const Item &it, uint8_t *buf, int cap) {
    char path[300];
    snprintf(path, sizeof(path), ARCHIVE_PATH "%s", it.src);
    int detail = 0;
    int n = https_get(ARCHIVE_HOST, path, buf, cap, &detail, keep_going);
    if (n < 0) { status("error %s: download failed at step %d (-0x%04X)", it.name, n, detail < 0 ? -detail : 0); return false; }
    if (detail != 200 || n == 0) { status("error %s: HTTP %d", it.name, detail); return false; }
    if (s_paused || !s_run) return false; // do not begin an SD write after an applet requested pause
    Sha256 c;
    char hex[65];
    sha256_init(c);
    sha256_update(c, buf, (size_t) n);
    sha256_hex(c, hex);
    if (strcmp(hex, it.sha) != 0) { status("error %s: SHA-256 mismatch (%d bytes)", it.name, n); return false; }
    char dst[128];
    item_path(it, dst, sizeof(dst));
    bool ok = write_file(dst, buf, (size_t) n);
    status("%s %s: downloaded (%d bytes)", ok ? "ok" : "error", it.name, n);
    return ok;
}

// Returns how many files it made.
static int work_round() {
    make_dirs();
    const int CAP = 0x10000;
    uint8_t *buf = (uint8_t *) malloc(CAP);
    if (!buf) { status("error: out of memory"); return 0; }
    int made = 0;
    for (int pass = 0; pass < 2; pass++) { // downloads first, then what is made from them
        for (const Item &it : ITEMS) {
            if (!s_run || s_paused) break;
            if (have(it)) continue;
            bool derived = it.grey != nullptr;
            if ((pass == 0) == derived) continue;
            if (it.src) {
                if (download(it, buf, CAP)) made++;
            } else if (it.grey) {
                if (make_grey(it, buf, CAP)) made++;
            } else if (make_bg(it)) {
                made++;
            }
        }
    }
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
        // The Wii U Menu owns SD access only while it has the foreground. Coordinate with
        // ON_RELEASE_FOREGROUND so a round cannot begin after the applet asked us to pause.
        __atomic_store_n(&s_busy, true, __ATOMIC_SEQ_CST);
        if (s_paused || !s_run) {
            __atomic_store_n(&s_busy, false, __ATOMIC_SEQ_CST);
            continue;
        }
        if (count_missing() == 0) {
            load_all();
            __atomic_store_n(&s_busy, false, __ATOMIC_SEQ_CST);
            break;
        }
        if (first) { // show what there is now, and give the network time to come up
            load_all();
            first = false;
            next  = OSGetTime() + OSMillisecondsToTicks(15000);
            __atomic_store_n(&s_busy, false, __ATOMIC_SEQ_CST);
            continue;
        }
        s_statusLen = 0;
        status("eShop-U: original eShop images (personal use)");
        int made = work_round();
        madeAny |= made > 0;
        if (s_paused || !s_run) {
            next = OSGetTime() + OSMillisecondsToTicks(5000);
            __atomic_store_n(&s_busy, false, __ATOMIC_SEQ_CST);
            continue;
        }
        load_all();
        int missing = count_missing();
        status("%d of %d images missing", missing, NITEMS);
        write_file(IMG_FS "/status.txt", s_status, (size_t) s_statusLen);
        __atomic_store_n(&s_busy, false, __ATOMIC_SEQ_CST);
        if (missing == 0) {
            if (madeAny) NotificationModule_AddInfoNotification(tr(STR_NOTE_ASSETS_READY));
            break;
        }
        if (++tries >= 3) break; // again the next time the Wii U Menu starts
        next = OSGetTime() + OSMillisecondsToTicks(120000);
    }
    s_run = false;
    return 0;
}

void assets_start() {
    migrate_image_status_name();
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

void assets_pause(bool paused) {
    __atomic_store_n(&s_paused, paused, __ATOMIC_SEQ_CST);
    if (!paused) return;
    // A request already in flight observes s_paused in keep_going() and exits before
    // starting its next SD operation. Allow it to leave, but never hold applet startup
    // indefinitely if the card or filesystem itself is stalled.
    OSTime start = OSGetTime();
    while (__atomic_load_n(&s_busy, __ATOMIC_SEQ_CST) &&
           OSTicksToMilliseconds(OSGetTime() - start) < 1000)
        OSSleepTicks(OSMillisecondsToTicks(10));
}
