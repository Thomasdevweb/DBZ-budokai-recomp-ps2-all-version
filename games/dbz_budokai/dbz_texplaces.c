/* FR : Nomme les textures d'un pack désignées par leur place dans les archives AFS du disque (ISSUE-119). */
/* See dbz_texplaces.h. */
#include "dbz_budokai/dbz_texplaces.h"

#include <stdlib.h>
#include <string.h>

#include "dbz_budokai/assets/dbz_amt.h"

#define MAX_ENTRY ((uint32_t)64 << 20) /* one AFS entry read into memory */
#define MAX_AFS_ENTRIES 65536u

typedef struct Archive {
    char name[32];
    uint32_t lsn, size, count;
    uint32_t* toc; /* count x (offset, size) */
} Archive;

static uint32_t le32(const uint8_t* p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }

/* bytes [off, off + n) of a file starting at lsn (size bytes long) */
static uint8_t* read_bytes(Ps2Disc* d, uint32_t lsn, uint32_t size, uint32_t off, uint32_t n) {
    if (off > size || n > size - off) return NULL;
    uint32_t first = off / 2048u, last = (off + n + 2047u) / 2048u;
    if (last == first) last = first + 1;
    uint8_t* buf = malloc((size_t)(last - first) * 2048u);
    if (!buf) return NULL;
    if (!ps2_disc_read(d, lsn + first, last - first, buf)) { free(buf); return NULL; }
    if (off % 2048u) memmove(buf, buf + off % 2048u, n);
    return buf;
}

static int open_archive(Ps2Disc* d, const char* name, Archive* a) {
    memset(a, 0, sizeof *a);
    snprintf(a->name, sizeof a->name, "%s", name);
    /* SLPS-25174 keeps its archives in /USR (DATA_JP.AFS, ADX_JP.AFS) */
    char path[64];
    snprintf(path, sizeof path, "/USR/%s.AFS", name);
    if (!ps2_disc_find(d, path, &a->lsn, &a->size)) {
        snprintf(path, sizeof path, "/%s.AFS", name);
        if (!ps2_disc_find(d, path, &a->lsn, &a->size)) return 0;
    }
    if (a->size < 8) return 0;
    uint8_t* head = read_bytes(d, a->lsn, a->size, 0, 8);
    if (!head) return 0;
    int ok = memcmp(head, "AFS\0", 4) == 0;
    a->count = le32(head + 4);
    free(head);
    if (!ok || a->count == 0 || a->count > MAX_AFS_ENTRIES || 8u + a->count * 8u > a->size) { a->count = 0; return 0; }
    uint8_t* t = read_bytes(d, a->lsn, a->size, 8, a->count * 8u);
    if (!t) { a->count = 0; return 0; }
    a->toc = malloc((size_t)a->count * 2 * sizeof *a->toc);
    if (a->toc)
        for (uint32_t i = 0; i < a->count * 2; ++i) a->toc[i] = le32(t + i * 4);
    free(t);
    if (!a->toc) a->count = 0;
    return a->toc != NULL;
}

typedef struct Job { uint32_t place; Ps2TexPlace w; } Job;

static int cmp_job(const void* x, const void* y) {
    const Job *a = x, *b = y;
    int c = strcmp(a->w.archive, b->w.archive);
    if (c) return c;
    if (a->w.entry != b->w.entry) return a->w.entry < b->w.entry ? -1 : 1;
    return a->place < b->place ? -1 : a->place > b->place;
}

/* name of texture t of the #AMT at data[0..size): its stored pixels */
static uint64_t name_of(const uint8_t* data, size_t size, uint32_t t, Ps2TexRect* r) {
    uint32_t cnt = 0;
    DbzAmtTex x;
    if (!dbz_amt_check(data, size, &cnt) || t >= cnt || !dbz_amt_texture(data, size, t, &x)) return 0;
    if (!x.w || !x.h || x.w > (1u << x.tw) || x.h > (1u << x.th)) return 0;
    uint8_t* px = malloc((size_t)x.w * x.h * 4);
    if (!px) return 0;
    uint64_t n = dbz_amt_decode(data, size, &x, px, 1) ? ps2_texpack_hash_rect(px, x.w, x.w, x.h) : 0;
    free(px);
    *r = (Ps2TexRect){x.tw, x.th, x.w, x.h};
    return n;
}

uint32_t dbz_texplaces_name(Ps2Disc* disc, Ps2TexPack* pack, FILE* log) {
    uint32_t n = ps2_texpack_places(pack);
    if (!n || !disc) return 0;
    Job* jobs = malloc((size_t)n * sizeof *jobs);
    uint64_t* names = calloc(n, sizeof *names);
    Ps2TexRect* rects = calloc(n, sizeof *rects);
    uint32_t named = 0, unknown = 0;
    if (!jobs || !names || !rects) goto done;
    for (uint32_t i = 0; i < n; ++i) {
        jobs[i].place = i;
        ps2_texpack_place(pack, i, &jobs[i].w);
    }
    /* by archive and entry: each entry is read once */
    qsort(jobs, n, sizeof *jobs, cmp_job);
    Archive a = {{0}, 0, 0, 0, NULL};
    int have = 0;
    uint8_t* data = NULL;
    uint32_t data_entry = UINT32_MAX, data_size = 0;
    for (uint32_t k = 0; k < n; ++k) {
        const Ps2TexPlace* w = &jobs[k].w;
        if (!have || strcmp(a.name, w->archive) != 0) {
            free(a.toc);
            free(data);
            data = NULL;
            data_entry = UINT32_MAX;
            have = open_archive(disc, w->archive, &a);
            if (!have) snprintf(a.name, sizeof a.name, "%s", w->archive);
        }
        uint64_t nm = 0;
        if (have && a.count && w->entry < a.count) {
            if (data_entry != w->entry) {
                free(data);
                data_size = a.toc[w->entry * 2 + 1];
                data = data_size <= MAX_ENTRY ? read_bytes(disc, a.lsn, a.size, a.toc[w->entry * 2], data_size) : NULL;
                data_entry = w->entry;
            }
            if (data && w->offset < data_size) nm = name_of(data + w->offset, data_size - w->offset, w->texture, &rects[jobs[k].place]);
        }
        if (nm) {
            names[jobs[k].place] = nm;
        } else if (unknown++ < 8 && log) {
            fprintf(log, "texture pack: %s/e%04u_0x%x_t%03u: no such texture on the disc (kept the original)\n", w->archive, w->entry, w->offset, w->texture);
        }
    }
    free(a.toc);
    free(data);
    named = ps2_texpack_name_places(pack, names, rects);
    if (log) fprintf(log, "runner: texture pack: %u textures named by their place on the disc (%u not found)\n", named, unknown);
done:
    free(jobs);
    free(names);
    free(rects);
    return named;
}
