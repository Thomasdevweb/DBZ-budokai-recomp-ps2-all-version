/* FR : Opening japonais dans les versions européennes, lu sur l'ISO japonaise du joueur (DEC-212). */
#include "dbz_budokai/dbz_opening.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "dbz_budokai/dbz_pctext.h"

enum {
    SECTOR = 2048,
    MAX_FILES = 5,
    /* Budokai 1: the files of the opening in DATA_xx.AFS, the same numbers in every edition */
    B1_ENTRIES = 2572, B1_FIRST = 1413, B1_LAST = 1730,
    B1_SCRIPT = 521, /* the opening's script */
};

/* sectors [at, at + n) of a file served: n sectors of a disc from lsn, or of memory */
typedef struct Piece {
    uint32_t at, n, lsn;
    Ps2Disc* disc;
    const uint8_t* mem;
} Piece;
typedef struct Served {
    char path[32];
    uint32_t lsn, size, sectors;
    Piece* piece;
    uint32_t npieces;
    uint8_t* table;
} Served;

static Served files[MAX_FILES];
static int nfiles, b1;
static Ps2Disc* jp;
static uint32_t end; /* first sector after the disc and the files served */

static uint32_t u32(const uint8_t* p) { return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static void put32(uint8_t* p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24); }
static uint32_t sectors(uint32_t bytes) { return bytes / SECTOR + (bytes % SECTOR != 0); }

void dbz_opening_close(void) {
    for (int i = 0; i < nfiles; ++i) {
        free(files[i].piece);
        free(files[i].table);
    }
    memset(files, 0, sizeof files);
    nfiles = b1 = 0;
    end = 0;
    if (jp) ps2_disc_close(jp);
    jp = NULL;
}

static int fail(char* why, size_t n, const char* text) {
    snprintf(why, n, "%s", text);
    dbz_opening_close();
    return 0;
}

static Served* serve(const char* path, uint32_t size) {
    if (nfiles == MAX_FILES) return NULL;
    Served* f = &files[nfiles++];
    snprintf(f->path, sizeof f->path, "%s", path);
    f->lsn = end;
    f->size = size;
    f->sectors = sectors(size);
    end += f->sectors;
    return f;
}

/* the header of an archive: count entries {offset, size} then the name table's */
static uint8_t* afs_table(Ps2Disc* d, const char* path, uint32_t* lsn, uint32_t* size) {
    const uint32_t bytes = 8 + 8 * (B1_ENTRIES + 1), n = sectors(bytes);
    uint8_t* t = ps2_disc_find(d, path, lsn, size) && *size >= bytes ? malloc((size_t)n * SECTOR) : NULL;
    if (!t) return NULL;
    int ok = ps2_disc_read(d, *lsn, n, t) && !memcmp(t, "AFS", 4) && u32(t + 4) == B1_ENTRIES;
    for (uint32_t i = 0; ok && i < B1_ENTRIES; ++i) {
        const uint32_t o = u32(t + 8 + 8 * i), s = u32(t + 12 + 8 * i);
        ok = o % SECTOR == 0 && o <= *size && s <= *size - o;
    }
    if (!ok) { free(t); t = NULL; }
    return t;
}

/* DATA_xx.AFS with the Japanese files of the opening: a new header, then every entry in order */
static int serve_archive(Ps2Disc* eur, const char* path, const uint8_t* jt, uint32_t jp_lsn) {
    uint32_t lsn, size;
    uint8_t* t = afs_table(eur, path, &lsn, &size);
    if (!t) return 0;
    Piece* p = calloc(B1_ENTRIES + 2, sizeof *p);
    const uint32_t first = u32(t + 8) / SECTOR, head = sectors(8 + 8 * (B1_ENTRIES + 1));
    if (!p || first < head) { free(p); free(t); return 0; }
    uint32_t n = 0, at = first, moved = 0;
    p[n++] = (Piece){0, head, 0, NULL, t};
    if (first > head) p[n++] = (Piece){head, first - head, lsn + head, eur, NULL};
    for (uint32_t i = 0; i < B1_ENTRIES; ++i) {
        uint8_t* e = t + 8 + 8 * i;
        const uint8_t* j = jt + 8 + 8 * i;
        const uint32_t take = (i >= B1_FIRST && i <= B1_LAST && u32(e + 4) <= 1 && u32(j + 4) > 1) || i == B1_SCRIPT;
        const uint32_t from = u32(take ? j : e), s = u32((take ? j : e) + 4);
        moved += take;
        put32(e, at * SECTOR);
        put32(e + 4, s);
        if (!s) continue;
        p[n++] = (Piece){at, sectors(s), (take ? jp_lsn : lsn) + from / SECTOR, take ? jp : eur, NULL};
        at += sectors(s);
    }
    uint8_t* names = t + 8 + 8 * B1_ENTRIES; /* a table of names after the entries: none in these archives */
    put32(names, 0);
    put32(names + 4, 0);
    Served* f = moved > 1 && at <= UINT32_MAX / SECTOR ? serve(path, at * SECTOR) : NULL;
    if (!f) { free(p); free(t); return 0; }
    f->piece = p;
    f->npieces = n;
    f->table = t;
    return 1;
}

int dbz_opening_open(Ps2Disc* eur, const char* jp_iso, char* why, size_t why_size) {
    static const char* const b1_files[] = {"/USR/DATA_EN.AFS", "/USR/DATA_FR.AFS", "/USR/DATA_GE.AFS", "/USR/DATA_IT.AFS", "/USR/DATA_SP.AFS"};
    uint32_t lsn, size, l, s;
    dbz_opening_close();
    end = ps2_disc_sectors(eur);
    char err[200];
    if (!(jp = ps2_disc_open(jp_iso, err, sizeof err))) return fail(why, why_size, err);
    if (ps2_disc_find(eur, "/USR/DATA_FR.AFS", &l, &s) && ps2_disc_find(eur, "/USR/ADX_JP.AFS", &l, &s)) {
        uint8_t* jt = afs_table(jp, "/USR/DATA_JP.AFS", &lsn, &size);
        if (!jt) return fail(why, why_size, "not the Japanese Budokai 1");
        for (int i = 0; i < 5; ++i)
            if (!serve_archive(eur, b1_files[i], jt, lsn)) { free(jt); return fail(why, why_size, "an archive is not the known one"); }
        free(jt);
        return b1 = 1;
    }
    /* the movie of the European disc, the Japanese one, a file only this Japanese edition has */
    static const struct { const char *eur, *jp, *mark; } movie[] = {
        {"/USR/MOVIE_EU.SFD", "/USR/MOVIE_JV.SFD", "/USR/MOVIE_JI.SFD"},
        {"/USR/OPENING.SFD", "/USR/OPENING.SFD", "/USR/DBZ2_00.SFD"},
    };
    for (int i = 0; i < 2; ++i) {
        if (!ps2_disc_find(eur, movie[i].eur, &l, &s) || ps2_disc_find(eur, movie[i].mark, &l, &s)) continue;
        if (!ps2_disc_find(jp, movie[i].mark, &l, &s) || !ps2_disc_find(jp, movie[i].jp, &lsn, &size))
            return fail(why, why_size, "not the Japanese edition of this game");
        Piece* p = malloc(sizeof *p);
        Served* f = p ? serve(movie[i].eur, size) : NULL;
        if (!f) { free(p); return fail(why, why_size, "no memory"); }
        *p = (Piece){0, f->sectors, lsn, jp, NULL};
        f->piece = p;
        f->npieces = 1;
        return 1;
    }
    return fail(why, why_size, "not a European edition");
}

int dbz_opening_program(uint8_t* ram, uint32_t size) {
    enum { LIST = 0x361ad8 }; /* SLES-51233: the demos in turn, 1 = the Japanese opening, 3 = the European one */
    if (!b1) return 1;
    if (size < LIST + 4 || memcmp(ram + LIST, "\3\3\3\3", 4)) return 0;
    ram[LIST] = ram[LIST + 2] = 1;
    return 1;
}

static int same_path(const char* a, const char* b) {
    while (*a && toupper((unsigned char)*a) == toupper((unsigned char)*b)) ++a, ++b;
    return !*a && !*b;
}

int dbz_opening_find(Ps2Disc* eur, const char* path, uint32_t* lsn, uint32_t* size) {
    for (int i = 0; i < nfiles; ++i)
        if (same_path(files[i].path, path)) {
            *lsn = files[i].lsn;
            *size = files[i].size;
            return 1;
        }
    return ps2_disc_find(eur, path, lsn, size);
}

static int read_disc(Ps2Disc* eur, Ps2Disc* d, uint32_t lsn, uint32_t n, uint8_t* out) {
    if (!ps2_disc_read(d, lsn, n, out)) return 0;
    if (d == eur) dbz_pctext_apply(lsn, n, out); /* DEC-210 */
    return 1;
}

int dbz_opening_read(Ps2Disc* eur, uint32_t lsn, uint32_t count, uint8_t* out) {
    if (!nfiles || lsn < files[0].lsn) return read_disc(eur, eur, lsn, count, out);
    if (lsn > end || count > end - lsn) return 0;
    for (int i = 0; i < nfiles && count; ++i) {
        const Served* f = &files[i];
        if (lsn >= f->lsn + f->sectors) continue;
        uint32_t lo = 0, hi = f->npieces; /* the last piece that starts at or before lsn */
        while (hi - lo > 1) {
            const uint32_t mid = (lo + hi) / 2;
            if (f->piece[mid].at <= lsn - f->lsn) lo = mid; else hi = mid;
        }
        for (; lo < f->npieces && count; ++lo) {
            const Piece* p = &f->piece[lo];
            const uint32_t in = lsn - f->lsn - p->at, n = count < p->n - in ? count : p->n - in;
            if (p->mem) memcpy(out, p->mem + (size_t)in * SECTOR, (size_t)n * SECTOR);
            else if (!read_disc(eur, p->disc, p->lsn + in, n, out)) return 0;
            lsn += n;
            count -= n;
            out += (size_t)n * SECTOR;
        }
    }
    return count == 0;
}

uint32_t dbz_opening_sectors(Ps2Disc* eur) { return nfiles ? end : ps2_disc_sectors(eur); }
