/* FR : Fichier de carte mémoire sur le disque (save/card0.ps2), écriture protégée. */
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
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <io.h>
#include <direct.h>
#define MKDIR(p) _mkdir(p)
#define SEP '\\'
#else
#include <fcntl.h>
#include <unistd.h>
#define MKDIR(p) mkdir((p), 0755)
#define SEP '/'
#endif

/* replaces dst by src (same directory) in one step where the system allows
 * it (DEC-070: MoveFileEx on Windows, where rename() does not replace) */
static int replace_file(const char* src, const char* dst) {
#ifdef _WIN32
    return MoveFileExA(src, dst, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
#else
    return rename(src, dst) == 0;
#endif
}

static int file_size_is(const char* path, long long size) {
    struct stat st;
    return stat(path, &st) == 0 && (long long)st.st_size == size;
}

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
    char bak[1100];
    k = snprintf(bak, sizeof bak, "%s.bak", path);
    if (k <= 0 || (size_t)k >= sizeof bak) return PS2_MCS_ERR_PATH;
    FILE* f = fopen(tmp, "wb");
    if (!f) return PS2_MCS_ERR_IO;
    int ok = fwrite(c->raw, 1, PS2_MCARD_IMAGE_SIZE, f) == PS2_MCARD_IMAGE_SIZE;
    ok = fflush(f) == 0 && ok;
    /* on the disk before it replaces the card (a crash or power cut keeps
     * either the old or the new card, never half of one) */
#ifdef _WIN32
    ok = _commit(_fileno(f)) == 0 && ok;
#else
    ok = fsync(fileno(f)) == 0 && ok;
#endif
    ok = (fclose(f) == 0) && ok;
    if (!ok) { remove(tmp); return PS2_MCS_ERR_IO; }
    /* DEC-070: the previous card stays as card<N>.ps2.bak (one generation);
     * between the two steps only the .bak and the .tmp exist, and
     * ps2_mcard_load_or_create recovers from them */
    if (file_size_is(path, PS2_MCARD_IMAGE_SIZE) && !replace_file(path, bak)) { remove(tmp); return PS2_MCS_ERR_IO; }
    if (!replace_file(tmp, path)) { remove(tmp); return PS2_MCS_ERR_IO; }
    c->dirty = 0;
    return PS2_MCS_OK;
}

int ps2_mcard_load_file(Ps2McCard* c, const char* path) {
    c->raw = NULL;
    c->dirty = 0;
    errno = 0;
    FILE* f = fopen(path, "rb");
    if (!f) return PS2_MCS_ERR_IO;
    uint8_t* buf = malloc(PS2_MCARD_IMAGE_SIZE + 1);
    if (!buf) { fclose(f); return PS2_MCS_ERR_MEMORY; }
    size_t got = fread(buf, 1, PS2_MCARD_IMAGE_SIZE + 1, f); /* one more byte detects a longer file */
    int err = ferror(f);
    fclose(f);
    errno = 0;
    if (err) { free(buf); return PS2_MCS_ERR_IO; }
    if (got != PS2_MCARD_IMAGE_SIZE) { free(buf); return PS2_MCS_ERR_SIZE; }
    c->raw = buf; /* the extra byte is unused */
    return PS2_MCS_OK;
}

void ps2_mcard_stamp(const char* path, Ps2McStamp* s) {
    memset(s, 0, sizeof *s);
#ifdef _WIN32
    WIN32_FILE_ATTRIBUTE_DATA a;
    if (!GetFileAttributesExA(path, GetFileExInfoStandard, &a)) return;
    s->exists = 1;
    s->size = (long long)a.nFileSizeHigh << 32 | a.nFileSizeLow;
    s->mtime = (long long)a.ftLastWriteTime.dwHighDateTime << 32 | a.ftLastWriteTime.dwLowDateTime;
    s->extra = (long long)a.ftCreationTime.dwHighDateTime << 32 | a.ftCreationTime.dwLowDateTime;
#else
    struct stat st;
    if (stat(path, &st) != 0) return;
    s->exists = 1;
    s->size = (long long)st.st_size;
    s->mtime = (long long)st.st_mtim.tv_sec * 1000000000LL + st.st_mtim.tv_nsec;
    s->extra = (long long)st.st_ino ^ ((long long)st.st_ctim.tv_sec * 1000000000LL + st.st_ctim.tv_nsec);
#endif
}

int ps2_mcard_stamp_equal(const Ps2McStamp* a, const Ps2McStamp* b) {
    return a->exists == b->exists && a->size == b->size && a->mtime == b->mtime && a->extra == b->extra;
}

struct Ps2McLock {
#ifdef _WIN32
    HANDLE h;
#else
    int fd;
#endif
};

Ps2McLock* ps2_mcard_lock(const char* dir) {
    char p[1100];
    int k = snprintf(p, sizeof p, "%s%ccards.lock", dir, SEP);
    if (k <= 0 || (size_t)k >= sizeof p) return NULL;
    Ps2McLock* l = malloc(sizeof *l);
    if (!l) return NULL;
#ifdef _WIN32
    l->h = CreateFileA(p, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_DELETE_ON_CLOSE, NULL);
    if (l->h == INVALID_HANDLE_VALUE) { free(l); return NULL; }
#else
    l->fd = open(p, O_RDWR | O_CREAT | O_CLOEXEC, 0644);
    struct flock fl;
    memset(&fl, 0, sizeof fl);
    fl.l_type = F_WRLCK;
    fl.l_whence = SEEK_SET;
    if (l->fd < 0 || fcntl(l->fd, F_SETLK, &fl) != 0) {
        if (l->fd >= 0) close(l->fd);
        free(l);
        return NULL;
    }
#endif
    return l;
}

void ps2_mcard_unlock(Ps2McLock* l) {
    if (!l) return;
#ifdef _WIN32
    CloseHandle(l->h);
#else
    close(l->fd); /* releases the lock; the file stays (harmless) */
#endif
    free(l);
}

int ps2_mcard_load_or_create(Ps2McCard* c, const char* dir, int port, const Ps2McTime* now) {
    char path[1024];
    c->raw = NULL;
    c->dirty = 0;
    if (!ps2_mcard_path(dir, port, path, sizeof path)) return PS2_MCS_ERR_PATH;
    char tmp[1100], bak[1100];
    snprintf(tmp, sizeof tmp, "%s.tmp", path);
    snprintf(bak, sizeof bak, "%s.bak", path);
    /* DEC-070: a save cut short leaves no card0.ps2 but a complete .tmp (the
     * new card) or .bak (the previous one): take it back rather than create
     * an empty card */
    struct stat st0;
    if (stat(path, &st0) != 0 && errno == ENOENT) {
        if (file_size_is(tmp, PS2_MCARD_IMAGE_SIZE)) replace_file(tmp, path);
        else if (file_size_is(bak, PS2_MCARD_IMAGE_SIZE)) {
            FILE* in = fopen(bak, "rb");
            FILE* out = in ? fopen(tmp, "wb") : NULL;
            int ok = in && out;
            static uint8_t chunk[65536];
            size_t got;
            while (ok && (got = fread(chunk, 1, sizeof chunk, in)) > 0) ok = fwrite(chunk, 1, got, out) == got;
            if (in) fclose(in);
            if (out) ok = fclose(out) == 0 && ok;
            if (ok) replace_file(tmp, path);
            else remove(tmp);
        }
    }
    int lr = ps2_mcard_load_file(c, path);
    if (lr == PS2_MCS_ERR_SIZE && file_size_is(bak, PS2_MCARD_IMAGE_SIZE)) {
        /* a damaged card0.ps2 (cut short, not a card): kept aside as .bad,
         * the previous card is used (DEC-070) */
        char bad[1100];
        snprintf(bad, sizeof bad, "%s.bad", path);
        if (replace_file(path, bad) && ps2_mcard_load_file(c, bak) == PS2_MCS_OK) {
            c->dirty = 1; /* written back as card0.ps2 at the first save */
            return ps2_mcard_save(c, path) == PS2_MCS_OK ? PS2_MCS_RECOVERED : PS2_MCS_ERR_IO;
        }
        return PS2_MCS_ERR_SIZE;
    }
    if (lr != PS2_MCS_ERR_IO) return lr;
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
