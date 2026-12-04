#include "news_watch.h"
#include "config.h"

#include <coreinit/thread.h>
#include <coreinit/time.h>
#include <nn/acp/drcled_c.h>
#include <nn/act/client_cpp.h>
#include <nsysnet/_netdb.h>
#include <nsysnet/_socket.h>

#include <sys/stat.h>
#include <cstdio>
#include <cstring>
#include <malloc.h>

#define SEEN_PATH "fs:/vol/external01/wiiu/eshop-u/news_seen.txt"
#define FIRST_CHECK_MS 15000          // let the network come up
#define CHECK_EVERY_MS (10 * 60000)   // then every 10 minutes


// Plugin memory survives app switches, so the eShop can mark news as seen and the Wii U Menu
// thread saves it to the SD card the next time it runs.
static char s_seen[48]   = "";       // last news revision the user saw
static bool s_seenLoaded = false;
static bool s_seenDirty  = false;
static char s_lit[48]    = "";       // revision the LED is on for
static uint32_t s_pid    = 0;
static OSTime s_ledOffAt  = 0;       // when the blink ends (0 = LED off)
#define BLINK_MS 6000              // how long the HOME light pulses for new news

static OSThread s_thread __attribute__((aligned(16)));
static uint8_t *s_stack = nullptr;
static volatile bool s_run = false, s_started = false;
static volatile bool s_paused = false; // an applet (the eShop...) has the screen: no SD or network work
static volatile bool s_sdBusy = false;

static bool sd_work_begin() {
    __atomic_store_n(&s_sdBusy, true, __ATOMIC_SEQ_CST);
    if (s_paused || !s_run) {
        __atomic_store_n(&s_sdBusy, false, __ATOMIC_SEQ_CST);
        return false;
    }
    return true;
}
static void sd_work_end() { __atomic_store_n(&s_sdBusy, false, __ATOMIC_SEQ_CST); }

static void led(bool on) {
    if (!s_pid) {
        nn::act::Initialize();
        s_pid = nn::act::GetPersistentId();
        for (uint8_t sl = 1; !s_pid && sl <= 12; sl++) s_pid = nn::act::GetPersistentIdEx(sl);
        nn::act::Finalize();
    }
    if (on) {
        if (s_pid) ACPTurnOnDrcLed(s_pid, (ACPDrcLedPattern) 1); // 1 = slow blue pulse
    } else {
        ACPTurnOffDrcLed();
    }
}

static void load_seen() {
    if (s_seenLoaded) return;
    if (!sd_work_begin()) return;
    FILE *f = fopen(SEEN_PATH, "r");
    if (f) {
        if (!fgets(s_seen, sizeof(s_seen), f)) s_seen[0] = '\0';
        fclose(f);
        s_seen[strcspn(s_seen, "\r\n")] = '\0';
    }
    s_seenLoaded = true;
    sd_work_end();
}

static void save_seen() {
    if (!s_seenDirty || !sd_work_begin()) return;
    mkdir("fs:/vol/external01/wiiu/eshop-u", 0777);
    FILE *f = fopen(SEEN_PATH, "w");
    if (f) {
        fprintf(f, "%s\n", s_seen);
        fclose(f);
        s_seenDirty = false;
    }
    sd_work_end();
}

// Waits until s is readable (or writable) for at most ms, giving up early when stopping.
static bool wait_sock(int s, bool rd, int ms) {
    for (int t = 0; t < ms && s_run && !s_paused; t += 250) {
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

// "news_rev" of http://GLOBAL_HOST/global.json (it is the first key). Nonblocking, so stopping
// the thread when the Wii U Menu closes never waits more than ~250 ms on the network.
static bool fetch_rev(char *out, size_t cap) {
    out[0] = '\0';
    static struct sockaddr_in a;
    static bool resolved = false;
    if (!resolved) {
        struct hostent *he = RPLWRAP(gethostbyname)(GLOBAL_HOST);
        if (!he || !he->h_addr_list || !he->h_addr_list[0]) return false;
        memset(&a, 0, sizeof(a));
        a.sin_family = AF_INET;
        a.sin_port   = htons(80);
        memcpy(&a.sin_addr, he->h_addr_list[0], 4);
        resolved = true;
    }
    int s = RPLWRAP(socket)(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s < 0) return false;
    if (s >= NSYSNET_FD_SETSIZE) { RPLWRAP(socketclose)(s); return false; }
    int one = 1;
    RPLWRAP(setsockopt)(s, SOL_SOCKET, SO_NBIO, &one, sizeof(one));
    RPLWRAP(connect)(s, (struct sockaddr *) &a, sizeof(a));
    static char buf[4096];
    int got = 0;
    if (wait_sock(s, false, 5000)) {
        char req[160];
        int n = snprintf(req, sizeof(req), "GET /global.json HTTP/1.0\r\nHost: " GLOBAL_HOST "\r\nUser-Agent: eShop-U\r\nConnection: close\r\n\r\n");
        if (RPLWRAP(send)(s, req, n, 0) == n) {
            while (got < (int) sizeof(buf) - 1 && wait_sock(s, true, 6000)) {
                int r = RPLWRAP(recv)(s, buf + got, sizeof(buf) - 1 - got, 0);
                if (r <= 0) break;
                got += r;
            }
        }
    }
    RPLWRAP(socketclose)(s);
    if (got <= 0) { resolved = false; return false; }
    buf[got] = '\0';
    if (strncmp(buf, "HTTP/1.", 7) != 0 || strncmp(buf + 8, " 200", 4) != 0) return false;
    const char *k = strstr(buf, "\"news_rev\"");
    if (!k) return false;
    k = strchr(k + 10, '"');
    if (!k) return false;
    k++;
    size_t i = 0;
    while (k[i] && k[i] != '"' && i + 1 < cap) { out[i] = k[i]; i++; }
    out[i] = '\0';
    return i > 0;
}

static int watch_main(int, const char **) {
    if (!s_lit[0]) led(false); // an older version left the slow pulse on: turn it off
    while (s_run && !s_seenLoaded) {
        load_seen();
        if (!s_seenLoaded) OSSleepTicks(OSMillisecondsToTicks(250));
    }
    save_seen();
    OSTime next = OSGetTime() + OSMillisecondsToTicks(FIRST_CHECK_MS);
    while (s_run) {
        OSSleepTicks(OSMillisecondsToTicks(250));
        if (s_ledOffAt != 0 && OSGetTime() >= s_ledOffAt) { // the blink is over
            s_ledOffAt = 0;
            led(false);
        }
        if (s_paused || OSGetTime() < next) continue;
        next = OSGetTime() + OSMillisecondsToTicks(CHECK_EVERY_MS);
        char rev[48];
        bool ok = fetch_rev(rev, sizeof(rev));
        if (!s_run) break;
        if (s_paused) continue; // the screen went to an applet meanwhile: try again later
        save_seen();
        if (!ok || !rev[0]) continue;
        if (!s_seen[0]) { // first time: everything published so far counts as seen
            snprintf(s_seen, sizeof(s_seen), "%s", rev);
            s_seenDirty = true;
            save_seen();
            continue;
        }
        if (strcmp(rev, s_seen) != 0 && strcmp(rev, s_lit) != 0) {
            led(true); // a short blink: it turns off by itself after BLINK_MS
            s_ledOffAt = OSGetTime() + OSMillisecondsToTicks(BLINK_MS);
            snprintf(s_lit, sizeof(s_lit), "%s", rev);
        }
    }
    return 0;
}

void news_watch_start() {
    if (s_started) return;
    if (!s_stack) s_stack = (uint8_t *) memalign(16, 0x4000);
    if (!s_stack) return;
    s_run = true;
    if (!OSCreateThread(&s_thread, watch_main, 0, nullptr, s_stack + 0x4000, 0x4000, 30, OS_THREAD_ATTRIB_AFFINITY_ANY)) {
        s_run = false;
        return;
    }
    OSSetThreadName(&s_thread, "eShop-U news");
    OSResumeThread(&s_thread);
    s_started = true;
}

void news_watch_stop() {
    if (!s_started) return;
    s_run = false;
    int r;
    OSJoinThread(&s_thread, &r);
    if (s_ledOffAt != 0) { s_ledOffAt = 0; led(false); }
    s_started = false;
}

void news_mark_seen(const char *rev) {
    if (!rev || !rev[0] || strlen(rev) >= sizeof(s_seen)) return;
    if (strcmp(rev, s_seen) != 0) {
        snprintf(s_seen, sizeof(s_seen), "%s", rev);
        s_seenLoaded = true;
        s_seenDirty  = true;
    }
    if (s_lit[0]) {
        led(false);
        s_lit[0] = '\0';
    }
}

void news_watch_pause(bool paused) {
    __atomic_store_n(&s_paused, paused, __ATOMIC_SEQ_CST);
    if (paused) {
        OSTime start = OSGetTime();
        while (__atomic_load_n(&s_sdBusy, __ATOMIC_SEQ_CST) &&
               OSTicksToMilliseconds(OSGetTime() - start) < 1000)
            OSSleepTicks(OSMillisecondsToTicks(10));
    }
}
