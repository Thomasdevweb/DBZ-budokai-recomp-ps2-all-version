/* FR : Lecture d'un disque GameCube (GCM) : en-tête, FST vérifiée entrée par entrée, lecture et copie bornées des fichiers. */
/* See gc_disc.h. The image is untrusted input: sizes, offsets, name
 * offsets and the directory nesting are all checked. */
#if !defined(_WIN32) && !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L /* fseeko */
#endif
#ifndef _FILE_OFFSET_BITS
#define _FILE_OFFSET_BITS 64
#endif
#include "dbz_budokai/assets/gc/gc_disc.h"

#include <stdlib.h>
#include <string.h>

static uint32_t be32(const uint8_t* p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }

static void set_err(char* err, size_t n, const char* msg) {
    if (!err || !n) return;
    size_t l = strlen(msg);
    if (l >= n) l = n - 1;
    memcpy(err, msg, l);
    err[l] = 0;
}

int gc_disc_probe(const uint8_t* head, size_t size) { return head && size >= 0x20 && be32(head + 0x1C) == GC_DISC_MAGIC; }

uint8_t gc_region_from_code(char c) {
    switch (c) {
    case 'J': return GC_REGION_JAPAN;
    case 'E': return GC_REGION_USA;
    case 'P': case 'D': case 'F': case 'S': case 'I': case 'U': case 'X': case 'Y': return GC_REGION_EUROPE;
    default: return GC_REGION_UNKNOWN;
    }
}

const char* gc_region_name(uint8_t r) {
    switch (r) {
    case GC_REGION_JAPAN: return "Japon";
    case GC_REGION_USA: return "États-Unis";
    case GC_REGION_EUROPE: return "Europe";
    default: return "inconnue";
    }
}

static int printable_id(const uint8_t* p, size_t n) {
    for (size_t i = 0; i < n; ++i)
        if (!((p[i] >= 'A' && p[i] <= 'Z') || (p[i] >= '0' && p[i] <= '9'))) return 0;
    return 1;
}

int gc_disc_parse_header(const uint8_t* boot, size_t size, const uint8_t* bi2, size_t bi2_size, GcDiscHeader* h) {
    if (!boot || !h || size < GC_DISC_HEADER_SIZE || !gc_disc_probe(boot, size)) return 0;
    if (!printable_id(boot, 6)) return 0;
    memset(h, 0, sizeof *h);
    memcpy(h->game_id, boot, 6);
    memcpy(h->game_code, boot, 4);
    memcpy(h->maker, boot + 4, 2);
    h->disc_number = boot[6];
    h->version = boot[7];
    h->audio_streaming = boot[8];
    h->stream_buffer = boot[9];
    size_t t = 0;
    while (t < 0x3E0 && boot[0x20 + t]) ++t;
    memcpy(h->title, boot + 0x20, t);
    h->title[t] = 0;
    h->dol_offset = be32(boot + 0x420);
    h->fst_offset = be32(boot + 0x424);
    h->fst_size = be32(boot + 0x428);
    h->fst_max = be32(boot + 0x42C);
    h->region = GC_REGION_UNKNOWN;
    if (bi2 && bi2_size >= 0x1C) {
        uint32_t r = be32(bi2 + 0x18);
        if (r <= 2) h->region = (uint8_t)r;
    }
    return 1;
}

int gc_disc_open(GcDisc* d, GcReadFn read, void* user, uint64_t disc_size, char* err, size_t err_size) {
    if (!d) return 0;
    memset(d, 0, sizeof *d);
    if (!read) { set_err(err, err_size, "aucune fonction de lecture"); return 0; }
    uint8_t boot[GC_DISC_HEADER_SIZE + 0x20];
    if (disc_size < sizeof boot || !read(user, 0, boot, sizeof boot)) {
        set_err(err, err_size, "image trop courte pour un disque GameCube");
        return 0;
    }
    if (!gc_disc_probe(boot, sizeof boot)) {
        set_err(err, err_size, "signature GameCube 0xC2339F3D absente à 0x1C");
        return 0;
    }
    if (!gc_disc_parse_header(boot, GC_DISC_HEADER_SIZE, boot + GC_DISC_HEADER_SIZE, 0x20, &d->h)) {
        set_err(err, err_size, "en-tête GameCube invalide (code du jeu illisible)");
        return 0;
    }
    const uint64_t fo = d->h.fst_offset, fs = d->h.fst_size;
    if (fs < 12 || fs > GC_DISC_MAX_FST || fo < GC_DISC_HEADER_SIZE || fo > disc_size || fs > disc_size - fo) {
        set_err(err, err_size, "table des fichiers (FST) hors de l'image ou de taille invalide");
        return 0;
    }
    uint8_t* fst = (uint8_t*)malloc((size_t)fs + 1);
    if (!fst) { set_err(err, err_size, "mémoire insuffisante"); return 0; }
    if (!read(user, fo, fst, (size_t)fs)) {
        free(fst);
        set_err(err, err_size, "lecture de la FST impossible");
        return 0;
    }
    const uint32_t count = be32(fst + 8);
    if (fst[0] != 1 || count == 0 || count > GC_DISC_MAX_ENTRIES || (uint64_t)count * 12u > fs) {
        free(fst);
        set_err(err, err_size, "FST invalide : racine absente ou nombre d'entrées incohérent");
        return 0;
    }
    d->names_size = (uint32_t)(fs - (uint64_t)count * 12u);
    d->names = (char*)malloc((size_t)d->names_size + 1);
    d->e = (GcFstEntry*)calloc(count, sizeof *d->e);
    uint32_t* stack = (uint32_t*)malloc(sizeof(uint32_t) * count);
    if (!d->names || !d->e || !stack) {
        free(fst); free(stack); gc_disc_close(d);
        set_err(err, err_size, "mémoire insuffisante");
        return 0;
    }
    memcpy(d->names, fst + (size_t)count * 12u, d->names_size);
    d->names[d->names_size] = 0;
    d->count = count;
    d->disc_size = disc_size;
    d->read = read;
    d->user = user;
    d->e[0].is_dir = 1;
    d->e[0].b = count;
    uint32_t depth = 0;
    stack[depth++] = 0;
    const char* bad = NULL;
    for (uint32_t i = 1; i < count && !bad; ++i) {
        const uint8_t* p = fst + (size_t)i * 12u;
        GcFstEntry* e = &d->e[i];
        const uint32_t w0 = be32(p);
        e->is_dir = (uint8_t)(w0 >> 24);
        e->name = w0 & 0xFFFFFFu;
        e->a = be32(p + 4);
        e->b = be32(p + 8);
        while (depth > 1 && d->e[stack[depth - 1]].b <= i) --depth;
        e->parent = stack[depth - 1];
        if (e->is_dir > 1) bad = "type d'entrée inconnu dans la FST";
        else if (e->name >= d->names_size) bad = "nom d'entrée hors de la FST";
        else if (d->names[e->name] == 0) bad = "nom d'entrée vide dans la FST";
        else if (e->is_dir) {
            if (e->a != e->parent) bad = "dossier rattaché au mauvais parent dans la FST";
            else if (e->b <= i || e->b > d->e[e->parent].b) bad = "dossier qui déborde de son parent dans la FST";
            else stack[depth++] = i;
        } else if ((uint64_t)e->a + e->b > disc_size) {
            bad = "fichier hors de l'image (image tronquée ?)";
        }
    }
    free(stack);
    free(fst);
    if (bad) {
        gc_disc_close(d);
        set_err(err, err_size, bad);
        return 0;
    }
    return 1;
}

void gc_disc_close(GcDisc* d) {
    if (!d) return;
    free(d->e);
    free(d->names);
    memset(d, 0, sizeof *d);
}

const char* gc_disc_name(const GcDisc* d, uint32_t i) {
    if (!d || i >= d->count || i == 0) return "";
    return d->names + d->e[i].name;
}

int gc_disc_path(const GcDisc* d, uint32_t i, char* out, size_t out_size) {
    if (!d || !out || !out_size || i >= d->count) return 0;
    uint32_t chain[64];
    uint32_t n = 0;
    for (uint32_t k = i; k != 0; k = d->e[k].parent) {
        if (n == 64) return 0;
        chain[n++] = k;
    }
    size_t len = 0;
    out[0] = 0;
    while (n) {
        const char* s = gc_disc_name(d, chain[--n]);
        size_t l = strlen(s);
        if (len + l + 2 > out_size) return 0;
        if (len) out[len++] = '/';
        memcpy(out + len, s, l);
        len += l;
        out[len] = 0;
    }
    return 1;
}

static int ieq(const char* a, size_t n, const char* b) {
    for (size_t i = 0; i < n; ++i) {
        char x = a[i], y = b[i];
        if (!y) return 0;
        if (x >= 'A' && x <= 'Z') x = (char)(x - 'A' + 'a');
        if (y >= 'A' && y <= 'Z') y = (char)(y - 'A' + 'a');
        if (x != y) return 0;
    }
    return b[n] == 0;
}

int64_t gc_disc_find(const GcDisc* d, const char* path) {
    if (!d || !path || !d->count) return -1;
    uint32_t dir = 0;
    const char* p = path;
    for (;;) {
        while (*p == '/') ++p;
        if (!*p) return dir;
        const char* end = p;
        while (*end && *end != '/') ++end;
        const size_t n = (size_t)(end - p);
        if (!d->e[dir].is_dir) return -1;
        int64_t found = -1;
        for (uint32_t k = dir + 1; k < d->e[dir].b; k = d->e[k].is_dir ? d->e[k].b : k + 1) {
            if (ieq(p, n, gc_disc_name(d, k))) { found = k; break; }
        }
        if (found < 0) return -1;
        dir = (uint32_t)found;
        p = end;
    }
}

int gc_disc_read(const GcDisc* d, uint32_t i, uint64_t offset, void* dst, size_t size) {
    if (!d || i >= d->count || d->e[i].is_dir) return 0;
    const GcFstEntry* e = &d->e[i];
    if (offset > e->b || size > e->b - offset) return 0;
    if (!size) return 1;
    return d->read(d->user, (uint64_t)e->a + offset, dst, size);
}

int gc_disc_copy(const GcDisc* d, uint32_t i, FILE* out, void (*progress)(void*, uint64_t, uint64_t), void* pu,
                 const volatile int* cancel) {
    if (!d || !out || i >= d->count || d->e[i].is_dir) return 0;
    const uint64_t total = d->e[i].b;
    enum { CHUNK = 1 << 20 };
    uint8_t* buf = (uint8_t*)malloc(CHUNK);
    if (!buf) return 0;
    uint64_t done = 0;
    int rc = 1;
    while (done < total) {
        if (cancel && *cancel) { rc = -1; break; }
        size_t n = total - done < CHUNK ? (size_t)(total - done) : (size_t)CHUNK;
        if (!gc_disc_read(d, i, done, buf, n) || fwrite(buf, 1, n, out) != n) { rc = 0; break; }
        done += n;
        if (progress) progress(pu, done, total);
    }
    free(buf);
    return rc;
}

int gc_stdio_read(void* file, uint64_t offset, void* dst, size_t size) {
    FILE* f = (FILE*)file;
    if (!f) return 0;
#if defined(_WIN32)
    if (_fseeki64(f, (long long)offset, SEEK_SET) != 0) return 0;
#else
    if (fseeko(f, (off_t)offset, SEEK_SET) != 0) return 0;
#endif
    return fread(dst, 1, size, f) == size;
}
