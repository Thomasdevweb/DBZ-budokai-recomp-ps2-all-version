/* See ps2_mcard_store.h. */
#define _POSIX_C_SOURCE 200809L /* gmtime_r */
#include "platform/ps2_mcard_store.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <sys/stat.h>
#ifdef _WIN32
#include <direct.h>
#define MKDIR(p) _mkdir(p)
#define SEP '\\'
#else
#define MKDIR(p) mkdir((p), 0755)
#define SEP '/'
#endif

int ps2_mcard_default_dir(char* out, size_t n) {
    const char* base;
    const char* sub;
#ifdef _WIN32
    base = getenv("APPDATA");
    sub = "\\ps2-native\\memcards";
#else
    base = getenv("XDG_DATA_HOME");
    sub = "/ps2-native/memcards";
    if (!base || !base[0]) {
        base = getenv("HOME");
        sub = "/.local/share/ps2-native/memcards";
    }
#endif
    if (!base || !base[0]) return 0;
    int k = snprintf(out, n, "%s%s", base, sub);
    return k > 0 && (size_t)k < n;
}

int ps2_mcard_path(const char* dir, int port, char* out, size_t n) {
    int k = snprintf(out, n, "%s%ccard%d.ps2", dir, SEP, port);
    return k > 0 && (size_t)k < n;
}

/* mkdir -p */
static int make_dirs(const char* dir) {
    char p[1024];
    size_t len = strlen(dir);
    if (!len || len >= sizeof p) return 0;
    memcpy(p, dir, len + 1);
    for (size_t i = 1; i <= len; ++i) {
        if (p[i] != '/' && p[i] != '\\' && p[i] != 0) continue;
        if (i == 2 && p[1] == ':') continue; /* Windows drive ("C:") */
        char ch = p[i];
        p[i] = 0;
        struct stat st;
        if (MKDIR(p) != 0 && errno != EEXIST && !(stat(p, &st) == 0 && S_ISDIR(st.st_mode))) return 0;
        p[i] = ch;
    }
    return 1;
}

int ps2_mcard_save(Ps2McCard* c, const char* path) {
    char tmp[1100];
    int k = snprintf(tmp, sizeof tmp, "%s.tmp", path);
    if (k <= 0 || (size_t)k >= sizeof tmp) return PS2_MCS_ERR_PATH;
    FILE* f = fopen(tmp, "wb");
    if (!f) return PS2_MCS_ERR_IO;
    int ok = fwrite(c->raw, 1, PS2_MCARD_IMAGE_SIZE, f) == PS2_MCARD_IMAGE_SIZE;
    ok = (fclose(f) == 0) && ok;
#ifdef _WIN32
    if (ok) remove(path); /* rename does not replace on Windows ⚠ not atomic there */
#endif
    if (!ok || rename(tmp, path) != 0) { remove(tmp); return PS2_MCS_ERR_IO; }
    c->dirty = 0;
    return PS2_MCS_OK;
}

int ps2_mcard_load_or_create(Ps2McCard* c, const char* dir, int port, const Ps2McTime* now) {
    char path[1024];
    c->raw = NULL;
    c->dirty = 0;
    if (!ps2_mcard_path(dir, port, path, sizeof path)) return PS2_MCS_ERR_PATH;
    FILE* f = fopen(path, "rb");
    if (f) {
        uint8_t* buf = malloc(PS2_MCARD_IMAGE_SIZE + 1);
        if (!buf) { fclose(f); return PS2_MCS_ERR_MEMORY; }
        size_t got = fread(buf, 1, PS2_MCARD_IMAGE_SIZE + 1, f); /* one more byte detects a longer file */
        int err = ferror(f);
        fclose(f);
        if (err) { free(buf); return PS2_MCS_ERR_IO; }
        if (got != PS2_MCARD_IMAGE_SIZE) { free(buf); return PS2_MCS_ERR_SIZE; }
        c->raw = buf; /* the extra byte is unused */
        return PS2_MCS_OK;
    }
#ifdef ENOTDIR
    if (errno == ENOTDIR) return PS2_MCS_ERR_PATH; /* a component of dir is a file */
#endif
    if (errno != ENOENT) return PS2_MCS_ERR_IO;
    if (!make_dirs(dir)) return PS2_MCS_ERR_PATH;
    if (!ps2_mcard_init_blank(c)) return PS2_MCS_ERR_MEMORY;
    ps2_mcard_format(c, now);
    int r = ps2_mcard_save(c, path);
    if (r != PS2_MCS_OK) { ps2_mcard_free(c); return r; }
    return PS2_MCS_CREATED;
}

void ps2_mcard_now(Ps2McTime* t) {
    time_t s = time(NULL) + 9 * 3600; /* JST */
    struct tm tm;
#ifdef _WIN32
    gmtime_s(&tm, &s);
#else
    gmtime_r(&s, &tm);
#endif
    t->sec = (uint8_t)tm.tm_sec; t->min = (uint8_t)tm.tm_min; t->hour = (uint8_t)tm.tm_hour;
    t->day = (uint8_t)tm.tm_mday; t->month = (uint8_t)(tm.tm_mon + 1);
    t->year = (uint16_t)(tm.tm_year + 1900);
}
