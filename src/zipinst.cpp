#include "zipinst.h"

#include <cstdio>
#include <cstring>
#include <zlib.h>

static uint8_t s_in[0x8000];
static uint8_t s_out[0x10000] __attribute__((aligned(0x40)));
static uint8_t s_cd[0x40000];      // central directory
static char s_manifest[0x4000];
static char s_record[0x10000] __attribute__((aligned(0x40)));  // written by the download thread
static char s_recRead[0x10000];                                  // read by the server thread

static uint16_t le16(const uint8_t *p) { return (uint16_t) (p[0] | (p[1] << 8)); }
static uint32_t le32(const uint8_t *p) { return p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t) p[3] << 24); }

// Only relative paths under wiiu/, plain characters, no "..".
static bool safe_path(const char *p) {
    if (strncmp(p, "wiiu/", 5) != 0 || strstr(p, "..") || strstr(p, "//")) return false;
    for (const char *c = p; *c; c++) {
        unsigned char ch = (unsigned char) *c;
        if (ch < 0x20 || ch == '\\' || ch == ':' || ch == '*' || ch == '?' || ch == '"' || ch == '<' || ch == '>' || ch == '|') return false;
    }
    return p[strlen(p) - 1] != '/';
}

// Mode for a path from manifest.install: 'U', 'G', 'E' ... or 0 if not listed.
static char manifest_mode(const char *path) {
    size_t pl = strlen(path);
    for (const char *line = s_manifest; *line;) {
        const char *end = strchr(line, '\n');
        size_t len = end ? (size_t) (end - line) : strlen(line);
        while (len && (line[len - 1] == '\r' || line[len - 1] == ' ')) len--;
        if (len > 3 && line[1] == ':' && line[2] == ' ' && len - 3 == pl && strncmp(line + 3, path, pl) == 0) return line[0];
        if (!end) break;
        line = end + 1;
    }
    return 0;
}

static void parent_dir(const char *path, char *out, int outSize) {
    snprintf(out, outSize, "%s", path);
    char *s = strrchr(out, '/');
    if (s) *s = '\0';
    else out[0] = '\0';
}

// Inflate (or copy) one entry to an SD file. Returns false on error.
static bool extract_entry(SdSession &sd, FSFileHandle zh, uint32_t dataOff, uint32_t csize, uint32_t usize, int method,
                          uint32_t crcWant, const char *rel, volatile uint32_t *progress) {
    char dir[256];
    parent_dir(rel, dir, sizeof(dir));
    if (dir[0]) sd_mkdirs(sd, dir);
    FSFileHandle out;
    if (!sd_open_write(sd, rel, &out)) return false;
    uLong crc = crc32(0L, Z_NULL, 0);
    bool ok = true;
    uint32_t done = 0;
    if (method == 0) {
        while (done < csize && ok) {
            int want = csize - done < sizeof(s_out) ? (int) (csize - done) : (int) sizeof(s_out);
            int n = sd_read_at(sd, zh, dataOff + done, s_out, want);
            if (n != want) { ok = false; break; }
            crc = crc32(crc, s_out, n);
            ok = sd_write_chunk(sd, out, s_out, n);
            done += n;
            *progress = *progress + n;
        }
    } else if (method == 8) {
        z_stream zs;
        memset(&zs, 0, sizeof(zs));
        if (inflateInit2(&zs, -MAX_WBITS) != Z_OK) { sd_close(sd, out); return false; }
        uint32_t read = 0;
        int zr = Z_OK;
        while (ok && zr != Z_STREAM_END) {
            if (zs.avail_in == 0) {
                if (read >= csize) { ok = false; break; }
                int want = csize - read < sizeof(s_in) ? (int) (csize - read) : (int) sizeof(s_in);
                int n = sd_read_at(sd, zh, dataOff + read, s_in, want);
                if (n != want) { ok = false; break; }
                read += n;
                zs.next_in  = s_in;
                zs.avail_in = n;
            }
            zs.next_out  = s_out;
            zs.avail_out = sizeof(s_out);
            zr = inflate(&zs, Z_NO_FLUSH);
            if (zr != Z_OK && zr != Z_STREAM_END) { ok = false; break; }
            uint32_t got = sizeof(s_out) - zs.avail_out;
            if (got) {
                crc = crc32(crc, s_out, got);
                ok = sd_write_chunk(sd, out, s_out, got);
                done += got;
                *progress = *progress + got;
            }
        }
        inflateEnd(&zs);
    } else {
        ok = false;
    }
    sd_close(sd, out);
    if (ok && (done != usize || (uint32_t) crc != crcWant)) ok = false;
    if (!ok) sd_remove(sd, rel);
    return ok;
}

bool zip_install(SdSession &sd, const char *zipRel, const char *pkg, const char *version, char *err, int errSize,
                 volatile uint32_t *progress, volatile uint32_t *total) {
#define FAIL(msg) do { snprintf(err, errSize, "%s", msg); if (open) sd_close(sd, zh); return false; } while (0)
    FSFileHandle zh;
    uint32_t size = 0;
    bool open = sd_open_read(sd, zipRel, &zh, &size);
    if (!open) FAIL("zip-open");
    if (size < 22) FAIL("zip");

    // End of central directory (no zip64: packages are far below 4 GB).
    uint32_t tail = size < sizeof(s_in) ? size : sizeof(s_in);
    if (sd_read_at(sd, zh, size - tail, s_in, tail) != (int) tail) FAIL("zip-read");
    int eocd = -1;
    for (int i = (int) tail - 22; i >= 0; i--) if (le32(s_in + i) == 0x06054b50) { eocd = i; break; }
    if (eocd < 0) FAIL("zip-eocd");
    uint16_t entries = le16(s_in + eocd + 10);
    uint32_t cdSize = le32(s_in + eocd + 12), cdOff = le32(s_in + eocd + 16);
    if (cdSize > sizeof(s_cd) || cdOff + cdSize > size) FAIL("zip-cd");
    if (sd_read_at(sd, zh, cdOff, s_cd, cdSize) != (int) cdSize) FAIL("zip-read");

    // Pass 1: manifest.install and the total size.
    s_manifest[0] = '\0';
    uint32_t sum = 0;
    uint32_t p = 0;
    for (int i = 0; i < entries; i++) {
        if (p + 46 > cdSize || le32(s_cd + p) != 0x02014b50) FAIL("zip-cd");
        uint16_t method = le16(s_cd + p + 10), nlen = le16(s_cd + p + 28), elen = le16(s_cd + p + 30), clen = le16(s_cd + p + 32);
        uint32_t csize = le32(s_cd + p + 20), usize = le32(s_cd + p + 24), loff = le32(s_cd + p + 42);
        char name[256];
        int nl = nlen < sizeof(name) - 1 ? nlen : (int) sizeof(name) - 1;
        memcpy(name, s_cd + p + 46, nl);
        name[nl] = '\0';
        if (strcmp(name, "manifest.install") == 0 && usize < sizeof(s_manifest) - 1) {
            // small: inflate into memory
            uint8_t lh[30];
            if (sd_read_at(sd, zh, loff, lh, 30) != 30) FAIL("zip-read");
            uint32_t data = loff + 30 + le16(lh + 26) + le16(lh + 28);
            if (csize > sizeof(s_in)) FAIL("zip");
            if (sd_read_at(sd, zh, data, s_in, csize) != (int) csize) FAIL("zip-read");
            if (method == 0) {
                memcpy(s_manifest, s_in, usize);
            } else {
                uLongf outLen = sizeof(s_manifest) - 1;
                z_stream zs;
                memset(&zs, 0, sizeof(zs));
                inflateInit2(&zs, -MAX_WBITS);
                zs.next_in = s_in; zs.avail_in = csize;
                zs.next_out = (Bytef *) s_manifest; zs.avail_out = outLen;
                inflate(&zs, Z_FINISH);
                inflateEnd(&zs);
            }
            s_manifest[usize] = '\0';
        } else if (name[nl - 1] != '/') {
            sum += usize;
        }
        p += 46 + nlen + elen + clen;
    }
    *total    = sum;
    *progress = 0;

    // Pass 2: extract.
    int rl = snprintf(s_record, sizeof(s_record), "%s\n", version);
    int files = 0;
    p = 0;
    for (int i = 0; i < entries; i++) {
        uint16_t method = le16(s_cd + p + 10), nlen = le16(s_cd + p + 28), elen = le16(s_cd + p + 30), clen = le16(s_cd + p + 32);
        uint32_t crcWant = le32(s_cd + p + 16), csize = le32(s_cd + p + 20), usize = le32(s_cd + p + 24), loff = le32(s_cd + p + 42);
        char name[256];
        int nl = nlen < sizeof(name) - 1 ? nlen : (int) sizeof(name) - 1;
        memcpy(name, s_cd + p + 46, nl);
        name[nl] = '\0';
        p += 46 + nlen + elen + clen;
        if (!safe_path(name)) continue; // manifest.install, info.json, folders, anything outside wiiu/
        char mode = s_manifest[0] ? manifest_mode(name) : 'U';
        if (!mode) continue;
        if (mode == 'G' && sd_exists(sd, name, nullptr)) { *progress = *progress + usize; continue; }
        uint8_t lh[30];
        if (sd_read_at(sd, zh, loff, lh, 30) != 30 || le32(lh) != 0x04034b50) FAIL("zip-local");
        uint32_t data = loff + 30 + le16(lh + 26) + le16(lh + 28);
        if (!extract_entry(sd, zh, data, csize, usize, method, crcWant, name, progress)) {
            snprintf(err, errSize, "extract");
            sd_close(sd, zh);
            return false;
        }
        files++;
        int w = snprintf(s_record + rl, sizeof(s_record) - rl, "%s\n", name);
        if (w > 0 && rl + w < (int) sizeof(s_record)) rl += w;
    }
    sd_close(sd, zh);
    if (!files) { snprintf(err, errSize, "empty"); return false; }
    *progress = *total;

    sd_mkdirs(sd, INSTALLED_DIR_REL);
    char rec[160];
    snprintf(rec, sizeof(rec), "%s/%s.txt", INSTALLED_DIR_REL, pkg);
    FSFileHandle rh;
    if (sd_open_write(sd, rec, &rh)) {
        sd_write_chunk(sd, rh, s_record, rl);
        sd_close(sd, rh);
    }
    return true;
#undef FAIL
}

static int read_record(SdSession &sd, const char *pkg) {
    char rec[160];
    snprintf(rec, sizeof(rec), "%s/%s.txt", INSTALLED_DIR_REL, pkg);
    FSFileHandle h;
    uint32_t size = 0;
    if (!sd_open_read(sd, rec, &h, &size)) return -1;
    if (size > sizeof(s_recRead) - 1) size = sizeof(s_recRead) - 1;
    int n = sd_read_at(sd, h, 0, s_recRead, size);
    sd_close(sd, h);
    if (n < 0) return -1;
    s_recRead[n] = '\0';
    return n;
}

bool zip_installed(SdSession &sd, const char *pkg, char *version, int versionSize) {
    version[0] = '\0';
    if (read_record(sd, pkg) < 0) return false;
    const char *e = strchr(s_recRead, '\n');
    int n = e ? (int) (e - s_recRead) : (int) strlen(s_recRead);
    if (n >= versionSize) n = versionSize - 1;
    memcpy(version, s_recRead, n);
    version[n] = '\0';
    return true;
}

bool zip_remove(SdSession &sd, const char *pkg) {
    if (read_record(sd, pkg) < 0) return false;
    char *line = strchr(s_recRead, '\n');
    while (line) {
        line++;
        char *end = strchr(line, '\n');
        if (end) *end = '\0';
        if (*line && safe_path(line)) sd_remove(sd, line);
        line = end;
    }
    char rec[160];
    snprintf(rec, sizeof(rec), "%s/%s.txt", INSTALLED_DIR_REL, pkg);
    return sd_remove(sd, rec);
}
