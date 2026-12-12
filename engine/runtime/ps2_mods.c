/* FR : Mods (DEC-101) : lecture du manifeste, patchs mémoire à chaque VBLANK, remplacement de fichiers AFS sur le disque (copie en mémoire). */
/* See ps2_mods.h. */
#include "runtime/ps2_mods.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "formats/ps2_json.h"
#include "formats/ps2_zip.h"

#define MAX_MANIFEST ((size_t)1 << 20)

/* ---- manifest */

static void copy(char* dst, size_t n, const char* src) {
    snprintf(dst, n, "%s", src ? src : "");
}

static int id_ok(const char* s) {
    size_t l = strlen(s);
    if (!l || l > PS2_MOD_ID_MAX) return 0;
    for (; *s; ++s)
        if (!((*s >= 'a' && *s <= 'z') || (*s >= '0' && *s <= '9') || *s == '.' || *s == '_' || *s == '-')) return 0;
    return 1;
}

int ps2_mod_path_ok(const char* s) {
    size_t l = s ? strlen(s) : 0;
    if (!l || l > 255 || s[0] == '/' || s[l - 1] == '/' || strchr(s, '\\') || strchr(s, ':')) return 0;
    for (const char* c = s; *c; ++c)
        if ((unsigned char)*c < 0x20) return 0;
    /* each component: not empty, not "." or ".." */
    const char* c = s;
    while (*c) {
        const char* e = strchr(c, '/');
        size_t n = e ? (size_t)(e - c) : strlen(c);
        if (n == 0 || (n == 1 && c[0] == '.') || (n == 2 && c[0] == '.' && c[1] == '.')) return 0;
        c += n;
        if (*c == '/') ++c;
    }
    return 1;
}

static int type_size(const char* t, int* is_float) {
    *is_float = 0;
    if (!t) return 0;
    if (!strcmp(t, "u8")) return 1;
    if (!strcmp(t, "u16")) return 2;
    if (!strcmp(t, "u32")) return 4;
    if (!strcmp(t, "f32")) { *is_float = 1; return 4; }
    return 0;
}

/* value of a patch: integer of the type's width, or a float's bits */
static int patch_value(const Ps2Json* v, int size, int is_float, uint32_t* out) {
    if (is_float) {
        if (!v || v->type != PS2_JSON_NUMBER) return 0;
        float f = (float)v->num;
        memcpy(out, &f, 4);
        return 1;
    }
    if (!ps2_json_u32(v, out)) return 0;
    return size == 4 || *out < (1u << (8 * size));
}

static int parse_patch(Ps2ModPatch* p, const Ps2Json* j, char* why, size_t wn) {
    int fl;
    int size = type_size(ps2_json_string(ps2_json_get(j, "type"), "u32"), &fl);
    if (!size) { copy(why, wn, "type: u8, u16, u32 or f32"); return 0; }
    if (!ps2_json_u32(ps2_json_get(j, "address"), &p->addr)) { copy(why, wn, "address missing"); return 0; }
    p->addr &= 0x1fffffffu; /* kseg0 / kseg1 / uncached addresses name the same memory */
    if (p->addr % (uint32_t)size) { copy(why, wn, "address not aligned to the type"); return 0; }
    if (!patch_value(ps2_json_get(j, "value"), size, fl, &p->value)) { copy(why, wn, "value missing or out of range"); return 0; }
    p->size = (uint32_t)size;
    const char* when = ps2_json_string(ps2_json_get(j, "when"), "always");
    if (strcmp(when, "always") && strcmp(when, "once")) { copy(why, wn, "when: always or once"); return 0; }
    p->once = !strcmp(when, "once");
    const Ps2Json* c = ps2_json_get(j, "if");
    if (c) {
        int cf;
        int cs = type_size(ps2_json_string(ps2_json_get(c, "type"), "u32"), &cf);
        if (!cs || !ps2_json_u32(ps2_json_get(c, "address"), &p->if_addr)) { copy(why, wn, "if: address / type"); return 0; }
        p->if_addr &= 0x1fffffffu;
        if (p->if_addr % (uint32_t)cs || !patch_value(ps2_json_get(c, "equals"), cs, cf, &p->if_value)) {
            copy(why, wn, "if: equals missing, out of range or address not aligned");
            return 0;
        }
        p->if_size = (uint32_t)cs;
        p->has_if = 1;
    }
    return 1;
}

int ps2_mod_parse(Ps2Mod* m, const char* text, size_t n, char* err, size_t err_size) {
    char jerr[200];
    m->patch = NULL;
    m->file = NULL;
    m->patches = m->files = 0;
    Ps2Json* j = ps2_json_parse(text, n, jerr, sizeof jerr);
    if (!j) { snprintf(err, err_size, "mod.json: %s", jerr); return 0; }
    char why[160] = "";
    uint32_t fmt = 0;
    const char* s;
    if (j->type != PS2_JSON_OBJECT) { copy(why, sizeof why, "not an object"); goto bad; }
    if (!ps2_json_u32(ps2_json_get(j, "format"), &fmt) || fmt != 1) { copy(why, sizeof why, "format: 1 expected"); goto bad; }
    s = ps2_json_string(ps2_json_get(j, "id"), NULL);
    if (!s || !id_ok(s)) { copy(why, sizeof why, "id: 1 to 64 characters a-z 0-9 . _ -"); goto bad; }
    copy(m->id, sizeof m->id, s);
    s = ps2_json_string(ps2_json_get(j, "name"), NULL);
    if (!s || !s[0] || strlen(s) >= sizeof m->name) { copy(why, sizeof why, "name: 1 to 127 bytes"); goto bad; }
    copy(m->name, sizeof m->name, s);
    copy(m->version, sizeof m->version, ps2_json_string(ps2_json_get(j, "version"), ""));
    copy(m->author, sizeof m->author, ps2_json_string(ps2_json_get(j, "author"), ""));
    copy(m->description, sizeof m->description, ps2_json_string(ps2_json_get(j, "description"), ""));
    copy(m->game, sizeof m->game, ps2_json_string(ps2_json_get(j, "game"), ""));
    s = ps2_json_string(ps2_json_get(j, "scope"), "launcher");
    if (!strcmp(s, "launcher")) m->scope = PS2_MOD_SCOPE_LAUNCHER;
    else if (!strcmp(s, "game")) m->scope = PS2_MOD_SCOPE_GAME;
    else { copy(why, sizeof why, "scope: launcher or game"); goto bad; }
    m->enabled_by_default = 0;
    if (ps2_json_get(j, "enabled_by_default") && !ps2_json_bool(ps2_json_get(j, "enabled_by_default"), &m->enabled_by_default)) {
        copy(why, sizeof why, "enabled_by_default: true or false");
        goto bad;
    }
    m->textures[0] = 0;
    s = ps2_json_string(ps2_json_get(j, "textures"), NULL);
    if (ps2_json_get(j, "textures")) {
        if (!s || !ps2_mod_path_ok(s)) { copy(why, sizeof why, "textures: a folder inside the mod"); goto bad; }
        copy(m->textures, sizeof m->textures, s);
    }
    const Ps2Json* pl = ps2_json_get(j, "patches");
    if (pl && pl->type != PS2_JSON_ARRAY) { copy(why, sizeof why, "patches: an array"); goto bad; }
    if (ps2_json_count(pl) > PS2_MOD_MAX_PATCHES) { copy(why, sizeof why, "more than 256 patches"); goto bad; }
    if (ps2_json_count(pl)) {
        m->patch = calloc(ps2_json_count(pl), sizeof *m->patch);
        if (!m->patch) { copy(why, sizeof why, "out of memory"); goto bad; }
        for (size_t i = 0; i < ps2_json_count(pl); ++i) {
            char pw[100];
            if (!parse_patch(&m->patch[i], ps2_json_at(pl, i), pw, sizeof pw)) {
                snprintf(why, sizeof why, "patch %u: %s", (unsigned)i + 1, pw);
                goto bad;
            }
            ++m->patches;
        }
    }
    const Ps2Json* fl = ps2_json_get(j, "files");
    if (fl && fl->type != PS2_JSON_ARRAY) { copy(why, sizeof why, "files: an array"); goto bad; }
    if (ps2_json_count(fl) > PS2_MOD_MAX_FILES) { copy(why, sizeof why, "more than 64 files"); goto bad; }
    if (ps2_json_count(fl)) {
        m->file = calloc(ps2_json_count(fl), sizeof *m->file);
        if (!m->file) { copy(why, sizeof why, "out of memory"); goto bad; }
        for (size_t i = 0; i < ps2_json_count(fl); ++i) {
            const Ps2Json* e = ps2_json_at(fl, i);
            const char* a = ps2_json_string(ps2_json_get(e, "archive"), NULL);
            const char* f = ps2_json_string(ps2_json_get(e, "file"), NULL);
            Ps2ModFile* o = &m->file[i];
            if (!a || a[0] != '/' || strlen(a) >= sizeof o->archive || strchr(a, '\\') || strstr(a, "/..") ||
                !ps2_json_u32(ps2_json_get(e, "entry"), &o->entry) || !f || !ps2_mod_path_ok(f)) {
                snprintf(why, sizeof why, "file %u: archive (\"/DIR/NAME.AFS\"), entry and file (inside the mod) needed", (unsigned)i + 1);
                goto bad;
            }
            copy(o->archive, sizeof o->archive, a);
            copy(o->file, sizeof o->file, f);
            ++m->files;
        }
    }
    ps2_json_free(j);
    return 1;
bad:
    snprintf(err, err_size, "mod.json: %s", why);
    ps2_json_free(j);
    ps2_mod_free(m);
    return 0;
}

void ps2_mod_free(Ps2Mod* m) {
    if (!m) return;
    free(m->patch);
    free(m->file);
    m->patch = NULL;
    m->file = NULL;
    m->patches = m->files = 0;
}

static uint8_t* read_file(const char* path, size_t max, size_t* size) {
    FILE* f = fopen(path, "rb");
    if (!f) return NULL;
    uint8_t* d = NULL;
    long sz;
    if (fseek(f, 0, SEEK_END) != 0 || (sz = ftell(f)) < 0 || (size_t)sz > max || fseek(f, 0, SEEK_SET) != 0) goto out;
    d = malloc((size_t)sz ? (size_t)sz : 1);
    if (d && fread(d, 1, (size_t)sz, f) != (size_t)sz) { free(d); d = NULL; }
    if (d) *size = (size_t)sz;
out:
    fclose(f);
    return d;
}

uint8_t* ps2_mod_read(const Ps2Mod* m, const char* rel, size_t max, size_t* size) {
    if (!ps2_mod_path_ok(rel)) return NULL;
    if (!m->zipped) {
        char p[PS2_MOD_PATH_MAX + 260];
        snprintf(p, sizeof p, "%s/%s", m->root, rel);
        return read_file(p, max, size);
    }
    Ps2Zip z; /* DEC-104: only the directory and the file asked are read */
    uint8_t* out = NULL;
    if (ps2_zip_open_file(&z, m->root)) {
        for (uint32_t i = 0; i < z.count; ++i)
            if (!z.entries[i].is_dir && strcmp(z.entries[i].name, rel) == 0) {
                if (z.entries[i].size <= max && (out = ps2_zip_extract(&z, i, max)) != NULL) *size = z.entries[i].size;
                break;
            }
        ps2_zip_close(&z);
    }
    return out;
}

/* "pack-" + the file name without .zip, lowercase, other characters as '-' */
static void legacy_id(const char* file, char* id, size_t n) {
    size_t k = (size_t)snprintf(id, n, "pack-");
    size_t fl = strlen(file);
    for (size_t i = 0; i + 4 < fl && k + 1 < n; ++i) {
        char ch = file[i] >= 'A' && file[i] <= 'Z' ? (char)(file[i] + 32) : file[i];
        id[k++] = (ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9') || ch == '.' || ch == '_' ? ch : '-';
    }
    id[k < n ? k : n - 1] = 0;
}

int ps2_mod_open(Ps2Mod* m, const char* root, const char* file_name, int zipped, char* err, size_t err_size) {
    memset(m, 0, sizeof *m);
    if (err_size) err[0] = 0;
    snprintf(m->root, sizeof m->root, "%s", root);
    m->zipped = zipped ? 1 : 0;
    size_t sz = 0;
    uint8_t* text = ps2_mod_read(m, "mod.json", MAX_MANIFEST, &sz);
    if (text) {
        int ok = ps2_mod_parse(m, (const char*)text, sz, err, err_size); /* root and zipped are kept */
        free(text);
        if (!ok) return 0;
    } else if (zipped) {
        size_t fl = strlen(file_name);
        if (fl <= 4) { snprintf(err, err_size, "%s: not a mod", file_name); return 0; }
        legacy_id(file_name, m->id, sizeof m->id);
        snprintf(m->name, sizeof m->name, "%.*s", (int)(fl - 4 < sizeof m->name - 1 ? fl - 4 : sizeof m->name - 1), file_name);
        snprintf(m->description, sizeof m->description, "Pack de textures (.zip sans mod.json)");
        m->legacy_pack = 1;
        m->scope = PS2_MOD_SCOPE_LAUNCHER;
    } else {
        return 0; /* a folder without mod.json: not a mod */
    }
    m->enabled = m->enabled_by_default;
    return 1;
}

/* ---- patches */

static uint32_t load(const uint8_t* ram, uint32_t a, uint32_t size) {
    uint32_t v = 0;
    memcpy(&v, ram + a, size); /* little-endian host and guest */
    return v;
}

uint32_t ps2_mods_patch(Ps2Mod* mods, uint32_t n, uint8_t* ram, uint32_t ram_size) {
    uint32_t written = 0;
    /* lowest priority first: the highest-priority mod writes last and wins */
    for (uint32_t k = n; k-- > 0;) {
        Ps2Mod* m = &mods[k];
        if (!m->enabled) continue;
        for (uint32_t i = 0; i < m->patches; ++i) {
            Ps2ModPatch* p = &m->patch[i];
            if (p->done || p->addr > ram_size - p->size) continue;
            if (p->has_if && (p->if_addr > ram_size - p->if_size || load(ram, p->if_addr, p->if_size) != p->if_value)) continue;
            memcpy(ram + p->addr, &p->value, p->size);
            ++written;
            if (p->once) p->done = 1;
        }
    }
    return written;
}

void ps2_mod_rearm(Ps2Mod* m) {
    for (uint32_t i = 0; i < m->patches; ++i) m->patch[i].done = 0;
}

/* ---- state file */

int ps2_mods_state(const char* text, const char* id, int def) {
    size_t il = strlen(id);
    for (const char* l = text; l && *l;) {
        const char* e = strchr(l, '\n');
        size_t n = e ? (size_t)(e - l) : strlen(l);
        while (n && (l[n - 1] == '\r' || l[n - 1] == ' ')) --n;
        if (n > il + 1 && l[0] != '#' && memcmp(l, id, il) == 0 && l[il] == '=' && n == il + 2 && (l[il + 1] == '0' || l[il + 1] == '1'))
            def = l[il + 1] == '1';
        l = e ? e + 1 : NULL;
    }
    return def;
}

/* the id of a state line l (n bytes, no newline) when it is one: "id=0" / "id=1" */
static int state_line(const char* l, size_t n, const char** id, size_t* il) {
    while (n && (l[n - 1] == '\r' || l[n - 1] == ' ')) --n;
    if (n < 3 || l[0] == '#' || l[n - 2] != '=' || (l[n - 1] != '0' && l[n - 1] != '1')) return 0;
    *id = l;
    *il = n - 2;
    return 1;
}

int ps2_mods_rank(const char* text, const char* id) {
    size_t want = strlen(id);
    int rank = 0;
    for (const char* l = text; l && *l;) {
        const char* e = strchr(l, '\n');
        size_t n = e ? (size_t)(e - l) : strlen(l);
        const char* s;
        size_t sl;
        if (state_line(l, n, &s, &sl)) {
            if (sl == want && memcmp(s, id, sl) == 0) return rank;
            ++rank;
        }
        l = e ? e + 1 : NULL;
    }
    return -1;
}

/* qsort is not stable: the keys (rank, id) are unique, ids being unique */
typedef struct SortKey { int rank; uint32_t index; const char* id; } SortKey;
static int cmp_key(const void* a, const void* b) {
    const SortKey *x = a, *y = b;
    unsigned rx = (unsigned)x->rank, ry = (unsigned)y->rank; /* -1 (no line) after every rank */
    if (rx != ry) return rx < ry ? -1 : 1;
    int c = strcmp(x->id, y->id);
    return c ? c : (x->index < y->index ? -1 : x->index > y->index);
}

void ps2_mods_sort(Ps2Mod* mods, uint32_t n, const char* state_text) {
    if (n < 2) return;
    SortKey* k = malloc(n * sizeof *k);
    Ps2Mod* tmp = malloc(n * sizeof *tmp);
    if (!k || !tmp) { free(k); free(tmp); return; } /* left as it was */
    for (uint32_t i = 0; i < n; ++i) {
        k[i].rank = state_text ? ps2_mods_rank(state_text, mods[i].id) : -1;
        k[i].index = i;
        k[i].id = mods[i].id;
    }
    qsort(k, n, sizeof *k, cmp_key);
    for (uint32_t i = 0; i < n; ++i) tmp[i] = mods[k[i].index]; /* moves the pointers too: no double free */
    memcpy(mods, tmp, n * sizeof *tmp);
    free(tmp);
    free(k);
}

size_t ps2_mods_state_write(const Ps2Mod* mods, uint32_t n, char* out, size_t out_size) {
    size_t k = 0;
    int w = snprintf(out, out_size, "# Mods switched on (1) or off (0), DEC-101; highest priority first (the line order is the load order)\n");
    if (w < 0 || (size_t)w >= out_size) return 0;
    k = (size_t)w;
    for (uint32_t i = 0; i < n; ++i) {
        w = snprintf(out + k, out_size - k, "%s=%d\n", mods[i].id, mods[i].enabled ? 1 : 0);
        if (w < 0 || (size_t)w >= out_size - k) return 0;
        k += (size_t)w;
    }
    return k;
}

/* ---- disc overlay */

typedef struct Chunk {
    uint32_t lsn, sectors;
    uint8_t* data;          /* sectors * 2048 */
    uint32_t arch, entry;   /* archive index, entry (UINT32_MAX: the table) */
} Chunk;

typedef struct Arch {
    char path[256];
    uint32_t lsn, size;
    uint32_t entries;
    Chunk* toc;             /* the table's sectors (patched) */
} Arch;

struct Ps2ModDisc {
    void* user;
    Ps2ModDiscFind find;
    Ps2ModDiscRead read;
    uint32_t disc_sectors;
    Arch arch[16];
    uint32_t narch;
    Chunk chunk[PS2_MODS_MAX * PS2_MOD_MAX_FILES / 4 + 16];
    uint32_t nchunk;
    uint64_t hits;
    uint32_t replaced;
};

Ps2ModDisc* ps2_mod_disc_new(void* user, Ps2ModDiscFind find, Ps2ModDiscRead read, uint32_t disc_sectors) {
    Ps2ModDisc* d = calloc(1, sizeof *d);
    if (!d) return NULL;
    d->user = user;
    d->find = find;
    d->read = read;
    d->disc_sectors = disc_sectors;
    return d;
}

void ps2_mod_disc_free(Ps2ModDisc* d) {
    if (!d) return;
    for (uint32_t i = 0; i < d->nchunk; ++i) free(d->chunk[i].data);
    free(d);
}

static uint32_t rd32le(const uint8_t* p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static void wr32le(uint8_t* p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24); }

static int same_path(const char* a, const char* b) {
    for (; *a && *b; ++a, ++b) {
        char x = *a >= 'a' && *a <= 'z' ? (char)(*a - 32) : *a, y = *b >= 'a' && *b <= 'z' ? (char)(*b - 32) : *b;
        if (x != y) return 0;
    }
    return *a == *b;
}

static Chunk* new_chunk(Ps2ModDisc* d, uint32_t lsn, uint32_t sectors) {
    if (d->nchunk == sizeof d->chunk / sizeof d->chunk[0]) return NULL;
    uint8_t* data = calloc(sectors, 2048);
    if (!data) return NULL;
    Chunk* c = &d->chunk[d->nchunk++];
    c->lsn = lsn;
    c->sectors = sectors;
    c->data = data;
    return c;
}

static Arch* open_arch(Ps2ModDisc* d, const char* path, char* err, size_t en) {
    for (uint32_t i = 0; i < d->narch; ++i)
        if (same_path(d->arch[i].path, path)) return &d->arch[i];
    if (d->narch == sizeof d->arch / sizeof d->arch[0]) { snprintf(err, en, "too many archives"); return NULL; }
    uint32_t lsn, size;
    if (!d->find(d->user, path, &lsn, &size)) { snprintf(err, en, "%s: not on the disc", path); return NULL; }
    uint8_t s0[2048];
    if (size < 16 || !d->read(d->user, lsn, 1, s0) || memcmp(s0, "AFS", 4) != 0) { snprintf(err, en, "%s: not an AFS archive", path); return NULL; }
    uint32_t n = rd32le(s0 + 4);
    /* the table: header, n pairs, and the name table's pair after them */
    uint64_t tbytes = 8ull + 8ull * n + 8ull;
    if (n == 0 || n > 1000000u || tbytes > size) { snprintf(err, en, "%s: bad entry count", path); return NULL; }
    uint32_t ts = (uint32_t)((tbytes + 2047) / 2048);
    Chunk* t = new_chunk(d, lsn, ts);
    if (!t) { snprintf(err, en, "out of memory"); return NULL; }
    if (!d->read(d->user, lsn, ts, t->data)) { snprintf(err, en, "%s: table unreadable", path); free(t->data); --d->nchunk; return NULL; }
    t->entry = UINT32_MAX;
    t->arch = d->narch;
    Arch* a = &d->arch[d->narch++];
    snprintf(a->path, sizeof a->path, "%s", path);
    a->lsn = lsn;
    a->size = size;
    a->entries = n;
    a->toc = t;
    return a;
}

int ps2_mod_disc_replace(Ps2ModDisc* d, const char* archive, uint32_t entry, const uint8_t* data, uint32_t size, char* err,
                         size_t err_size) {
    Arch* a = open_arch(d, archive, err, err_size);
    if (!a) return 0;
    if (entry >= a->entries) { snprintf(err, err_size, "%s: entry %u past the %u entries", archive, entry, a->entries); return 0; }
    uint8_t* te = a->toc->data + 8 + 8 * (size_t)entry;
    uint32_t off = rd32le(te), old = rd32le(te + 4);
    (void)old;
    /* room in place: up to the next entry's start (or the archive's end) */
    uint64_t next = a->size;
    for (uint32_t i = 0; i < a->entries; ++i) {
        uint32_t o = rd32le(a->toc->data + 8 + 8 * (size_t)i);
        if (o > off && o < next) next = o;
    }
    uint32_t sectors = (size + 2047) / 2048;
    if (!sectors) sectors = 1;
    /* DEC-101: only in place. The game's archive loader (CRI middleware)
     * finds its files by the archive's layout, not only by the table's
     * offsets: an entry moved after the disc's end crashed the game even
     * with the same bytes (checked on SLPS-25174, ⚠ cause not fully
     * identified). A larger file would need the whole archive rebuilt. */
    if (off % 2048 != 0 || off >= a->size || (uint64_t)sectors * 2048 > next - off) {
        snprintf(err, err_size, "%s entry %u: %u bytes, the original's room is %llu bytes (a larger file is not supported)", archive, entry, size,
                 (unsigned long long)(off < next ? (next - off) / 2048 * 2048 : 0));
        return 0;
    }
    const uint32_t lsn = a->lsn + off / 2048;
    /* an entry replaced twice: the newer data wins (the older chunk dropped) */
    for (uint32_t i = 0; i < d->nchunk; ++i)
        if (d->chunk[i].sectors && d->chunk[i].arch == (uint32_t)(a - d->arch) && d->chunk[i].entry == entry) {
            free(d->chunk[i].data); /* kept in the array (sectors 0): Arch.toc points into it */
            d->chunk[i].data = NULL;
            d->chunk[i].sectors = 0;
            --d->replaced;
            break;
        }
    Chunk* c = new_chunk(d, lsn, sectors);
    if (!c) { snprintf(err, err_size, "out of memory"); return 0; }
    memcpy(c->data, data, size);
    c->arch = (uint32_t)(a - d->arch);
    c->entry = entry;
    wr32le(te, off);
    wr32le(te + 4, size);
    ++d->replaced;
    return 1;
}

int ps2_mod_disc_find(void* u, const char* path, uint32_t* lsn, uint32_t* size) {
    Ps2ModDisc* d = u;
    return d->find(d->user, path, lsn, size);
}

int ps2_mod_disc_read(void* u, uint32_t lsn, uint32_t count, uint8_t* out) {
    Ps2ModDisc* d = u;
    uint64_t end = (uint64_t)lsn + count;
    if (!d->read(d->user, lsn, count, out)) return 0;
    int hit = 0;
    for (uint32_t i = 0; i < d->nchunk; ++i) {
        const Chunk* c = &d->chunk[i];
        uint64_t s = c->lsn > lsn ? c->lsn : lsn, e = (uint64_t)c->lsn + c->sectors < end ? (uint64_t)c->lsn + c->sectors : end;
        if (s >= e) continue;
        memcpy(out + (size_t)(s - lsn) * 2048, c->data + (size_t)(s - c->lsn) * 2048, (size_t)(e - s) * 2048);
        hit = 1;
    }
    d->hits += (uint64_t)hit;
    return 1;
}

uint64_t ps2_mod_disc_hits(const Ps2ModDisc* d) { return d ? d->hits : 0; }
uint32_t ps2_mod_disc_replaced(const Ps2ModDisc* d) { return d ? d->replaced : 0; }
