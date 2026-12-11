/*
 * eShop-U NUSspli engine worker (implements eshop_nusspli.h)
 *
 * One worker thread owns every call into NUSspli's native queue. HTTP-thread
 * entry points only validate, copy and post commands to a mailbox, then
 * return. Status is published to host-owned snapshots via host->status_changed.
 *
 * Derived work: links against NUSspli (GPL-3.0). Keep upstream notices.
 *
 * STATUS: source only, not compiled or run on hardware. Fail-closed:
 * eshop_nus_init() returns false unless ESHOP_NUS_SOCKETS_COORDINATED is
 * defined, because NUSspli's downloader can reset the console-wide socket
 * library that eShop-U's local HTTP server depends on (see
 * docs/NUS_SPLI_BOOTSTRAP_AUDIT.md). Ticket policy: patch 0003 requires a
 * real ticket; nothing here generates tickets or keys.
 */
#include "eshop_nusspli.h"

#include <stdatomic.h>
#include <stdio.h>
#include <string.h>

#include <coreinit/mutex.h>
#include <coreinit/semaphore.h>
#include <coreinit/thread.h>
#include <coreinit/memdefaultheap.h>

#include <host_enqueue.h>
#include <queue.h>
#include <titles.h>

#define MAX_CMDS 16
#define MAX_JOBS 32
#define STACK_SIZE (128 * 1024)

typedef enum { CMD_NONE = 0, CMD_ENQUEUE, CMD_QUIT } CmdType;

typedef struct {
    bool used;
    uint32_t id;
    uint64_t tid;
    char title_id[17];
    char name[128];
    char version[6];
    bool install, usb;
    EShopNusState state;
    TitleEntry entry; /* must outlive the native queue job */
} Job;

static EShopNusHost s_host;
static bool s_ready;
static OSMutex s_lock;
static OSSemaphore s_wake;
static OSThread s_thread;
static uint8_t *s_stack;
static Job s_jobs[MAX_JOBS];
static uint32_t s_fifo[MAX_CMDS]; /* queue ids waiting for the worker */
static unsigned s_fifoHead, s_fifoCount;
static atomic_uint s_nextId = 1;
static atomic_bool s_quit;
static atomic_uint s_activeId;

static bool hex16(const char *s, uint64_t *out) {
    if (!s || strlen(s) != 16) return false;
    uint64_t v = 0;
    for (int i = 0; i < 16; i++) {
        char c = s[i]; int d;
        if (c >= '0' && c <= '9') d = c - '0';
        else if (c >= 'a' && c <= 'f') d = c - 'a' + 10;
        else if (c >= 'A' && c <= 'F') d = c - 'A' + 10;
        else return false;
        v = (v << 4) | (uint64_t) d;
    }
    *out = v;
    return true;
}

static bool valid_text(const char *s, size_t max) {
    size_t n = s ? strlen(s) : 0;
    if (n == 0 || n >= max) return false;
    for (size_t i = 0; i < n; i++) if ((unsigned char) s[i] < 0x20 || s[i] == 0x7f) return false;
    return true;
}

static void publish(Job *j, EShopNusState st, const char *err) {
    EShopNusStatus s;
    memset(&s, 0, sizeof(s));
    j->state = st;
    s.state = st;
    s.queue_id = j->id;
    snprintf(s.title_id, sizeof(s.title_id), "%s", j->title_id);
    snprintf(s.title, sizeof(s.title), "%s", j->name);
    if (err) snprintf(s.error, sizeof(s.error), "%s", err);
    if (s_host.status_changed) s_host.status_changed(s_host.user, &s);
}

/* Callers hold s_lock. */
static Job *find_job(uint32_t id) {
    for (int i = 0; i < MAX_JOBS; i++) if (s_jobs[i].used && s_jobs[i].id == id) return &s_jobs[i];
    return NULL;
}

static bool terminal(EShopNusState s) {
    return s == ESHOP_NUS_DONE || s == ESHOP_NUS_DOWNLOADED || s == ESHOP_NUS_FAILED ||
           s == ESHOP_NUS_CANCELLED;
}

static Job *alloc_job(void) {
    for (int i = 0; i < MAX_JOBS; i++) if (!s_jobs[i].used) return &s_jobs[i];
    for (int i = 0; i < MAX_JOBS; i++) /* recycle a finished job, never an active one */
        if (s_jobs[i].used && terminal(s_jobs[i].state)) return &s_jobs[i];
    return NULL;
}

static bool post(uint32_t id) {
    if (s_fifoCount >= MAX_CMDS) return false;
    s_fifo[(s_fifoHead + s_fifoCount++) % MAX_CMDS] = id;
    OSSignalSemaphore(&s_wake);
    return true;
}

/* ---- callbacks handed to NUSspli (called on its worker threads) ---- */
static bool cb_should_continue(void) {
    return !atomic_load(&s_quit) && (!s_host.applet_running || s_host.applet_running(s_host.user));
}
static void cb_set_busy(bool busy) { (void) busy; }
static bool cb_cancel(uint32_t id) {
    return s_host.cancel_requested && s_host.cancel_requested(s_host.user, id);
}
static void cb_progress(uint32_t id, uint64_t done, uint64_t total) {
    if (s_host.progress_changed) s_host.progress_changed(s_host.user, id, done, total);
}
static void cb_log(int level, const char *msg) {
    if (s_host.log) s_host.log(s_host.user, level, msg);
}

static void run_job(uint32_t id) {
    OSLockMutex(&s_lock);
    Job *j = find_job(id);
    if (!j || j->state != ESHOP_NUS_QUEUED) { OSUnlockMutex(&s_lock); return; }
    Job local = *j; /* entry.name must point into the persistent slot */
    OSUnlockMutex(&s_lock);

    if (cb_cancel(id)) { OSLockMutex(&s_lock); publish(j, ESHOP_NUS_CANCELLED, NULL); OSUnlockMutex(&s_lock); return; }

    OSLockMutex(&s_lock); publish(j, ESHOP_NUS_METADATA, NULL); OSUnlockMutex(&s_lock);
    atomic_store(&s_activeId, id);

    /* Install target: internal storage, or the attached USB if requested.
       getUSB() comes from NUSspli's filesystem layer. */
    NUSDEV installDev = local.usb ? getUSB() : NUSDEV_MLC;
    if (local.install && local.usb && installDev == NUSDEV_NONE) {
        OSLockMutex(&s_lock); publish(j, ESHOP_NUS_FAILED, "No USB storage found."); OSUnlockMutex(&s_lock);
        atomic_store(&s_activeId, 0);
        return;
    }

    bool queued = nusspli_enqueue_host(&j->entry, local.version[0] ? local.version : NULL, NULL,
                                       local.install, NUSDEV_SD, installDev, local.usb,
                                       !local.install /* keep files if download-only */, id);
    if (!queued) {
        OSLockMutex(&s_lock);
        publish(j, cb_cancel(id) ? ESHOP_NUS_CANCELLED : ESHOP_NUS_FAILED,
                "Title metadata was rejected or could not be fetched.");
        OSUnlockMutex(&s_lock);
        atomic_store(&s_activeId, 0);
        return;
    }

    OSLockMutex(&s_lock); publish(j, ESHOP_NUS_DOWNLOADING, NULL); OSUnlockMutex(&s_lock);
    bool ok = proccessQueue(); /* blocks; progress arrives through cb_progress */
    atomic_store(&s_activeId, 0);

    OSLockMutex(&s_lock);
    if (ok) publish(j, local.install ? ESHOP_NUS_DONE : ESHOP_NUS_DOWNLOADED, NULL);
    else if (cb_cancel(id)) publish(j, ESHOP_NUS_CANCELLED, NULL);
    else publish(j, ESHOP_NUS_FAILED, "NUSspli reported a failure; see the log.");
    OSUnlockMutex(&s_lock);
    /* A failed proccessQueue() can leave entries; drop them so the next job starts clean. */
    if (!ok) clearQueue();
}

static int worker(int argc, const char **argv) {
    (void) argc; (void) argv;
    for (;;) {
        OSWaitSemaphore(&s_wake);
        if (atomic_load(&s_quit)) break;
        OSLockMutex(&s_lock);
        if (s_fifoCount == 0) { OSUnlockMutex(&s_lock); continue; }
        uint32_t id = s_fifo[s_fifoHead];
        s_fifoHead = (s_fifoHead + 1) % MAX_CMDS; s_fifoCount--;
        OSUnlockMutex(&s_lock);
        run_job(id);
    }
    return 0;
}

bool eshop_nus_init(const EShopNusHost *host) {
    if (s_ready || !host) return false;
#ifndef ESHOP_NUS_SOCKETS_COORDINATED
    /* Fail closed until socket-library ownership is coordinated with the
       local HTTP server and verified on hardware. */
    (void) host;
    return false;
#else
    s_host = *host;
    OSInitMutex(&s_lock);
    OSInitSemaphore(&s_wake, 0);
    s_fifoHead = s_fifoCount = 0;
    memset(s_jobs, 0, sizeof(s_jobs));
    atomic_store(&s_quit, false);
    atomic_store(&s_activeId, 0);

    /* Ownership matrix still to be settled (docs/NUS_SPLI_BOOTSTRAP_AUDIT.md):
       crypto, MCP, downloader, I/O thread, queue. Unwind in reverse on failure. */
    setQueueLogCallback(cb_log);
    setQueueProgressCallback(cb_progress);
    setQueueCancelCallback(cb_cancel);
    setQueueHostCallbacks(cb_should_continue, cb_set_busy);
    if (!initQueue()) return false;

    s_stack = MEMAllocFromDefaultHeapEx(STACK_SIZE, 16);
    if (!s_stack) { shutdownQueue(); return false; }
    if (!OSCreateThread(&s_thread, worker, 0, NULL, s_stack + STACK_SIZE, STACK_SIZE, 16,
                        OS_THREAD_ATTRIB_AFFINITY_ANY)) {
        MEMFreeToDefaultHeap(s_stack); s_stack = NULL; shutdownQueue(); return false;
    }
    OSSetThreadName(&s_thread, "eShop-U NUS worker");
    OSResumeThread(&s_thread);
    s_ready = true;
    return true;
#endif
}

void eshop_nus_shutdown(void) {
    if (!s_ready) return;
    atomic_store(&s_quit, true);          /* 1. stop accepting, ask native work to stop */
    OSSignalSemaphore(&s_wake);
    int rc; OSJoinThread(&s_thread, &rc);  /* 2. wait for the worker */
    OSDetachThread(&s_thread);
    MEMFreeToDefaultHeap(s_stack); s_stack = NULL;
    shutdownQueue();                       /* 3. release NUS-owned state only */
    setQueueHostCallbacks(NULL, NULL);
    s_ready = false;                       /* sockets are finished by the host owner */
}

int eshop_nus_enqueue(const char *title_id, const char *title_name, const char *version,
                      bool install_after_download, bool use_usb) {
    uint64_t tid;
    if (!s_ready || atomic_load(&s_quit) || !hex16(title_id, &tid) || tid == 0 ||
        !valid_text(title_name, 128))
        return -1;
    size_t vl = version ? strlen(version) : 0;
    if (vl > 5) return -1;
    for (size_t i = 0; i < vl; i++) if (version[i] < '0' || version[i] > '9') return -1;

    OSLockMutex(&s_lock);
    Job *j = alloc_job();
    if (!j || s_fifoCount >= MAX_CMDS) { OSUnlockMutex(&s_lock); return -1; }
    memset(j, 0, sizeof(*j));
    j->used = true;
    j->id = atomic_fetch_add(&s_nextId, 1);
    if (j->id == 0) j->id = atomic_fetch_add(&s_nextId, 1);
    j->tid = tid;
    snprintf(j->title_id, sizeof(j->title_id), "%s", title_id);
    snprintf(j->name, sizeof(j->name), "%s", title_name);
    if (vl) memcpy(j->version, version, vl);
    j->install = install_after_download;
    j->usb = use_usb;
    /* Persistent entry for the native queue. The key field is unused: patch
       0003 removed ticket synthesis, so a real ticket is required. */
    TitleEntry e = { .name = j->name, .tid = tid, .region = MCP_REGION_UNKNOWN, .key = TITLE_KEY_mypass };
    memcpy(&j->entry, &e, sizeof(e));
    uint32_t id = j->id;
    publish(j, ESHOP_NUS_QUEUED, NULL);
    post(id);
    OSUnlockMutex(&s_lock);
    return (int) id;
}

bool eshop_nus_cancel(uint32_t id) {
    if (!s_ready || id == 0) return false;
    OSLockMutex(&s_lock);
    Job *j = find_job(id);
    bool ok = j && !terminal(j->state);
    if (ok && j->state == ESHOP_NUS_QUEUED) publish(j, ESHOP_NUS_CANCELLED, NULL); /* worker skips it */
    OSUnlockMutex(&s_lock);
    /* Running jobs stop through cb_cancel(), which polls the host's cancel set. */
    return ok;
}

bool eshop_nus_retry(uint32_t id) {
    if (!s_ready || id == 0) return false;
    OSLockMutex(&s_lock);
    Job *j = find_job(id);
    bool ok = j && (j->state == ESHOP_NUS_FAILED || j->state == ESHOP_NUS_CANCELLED) &&
              s_fifoCount < MAX_CMDS;
    if (ok) { publish(j, ESHOP_NUS_QUEUED, NULL); ok = post(id); }
    OSUnlockMutex(&s_lock);
    return ok;
}
