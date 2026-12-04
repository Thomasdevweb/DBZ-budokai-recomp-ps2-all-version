/* FR : Recherche des mods (dossiers / .zip avec mod.json, anciens packs .zip) et ajout de leurs textures (DEC-101). */
/* See ps2_mods_scan.h. */
#include "platform/ps2_mods_scan.h"

#include <SDL3/SDL.h>
#include <stdlib.h>
#include <string.h>

#include "formats/ps2_zip.h"

#define MAX_MANIFEST ((size_t)1 << 20)

char* ps2_mods_read_text(const char* path, size_t max) {
    FILE* f = fopen(path, "rb");
    if (!f) return NULL;
    char* t = NULL;
    long sz;
    if (fseek(f, 0, SEEK_END) == 0 && (sz = ftell(f)) >= 0 && (size_t)sz <= max && fseek(f, 0, SEEK_SET) == 0) {
        t = malloc((size_t)sz + 1);
        if (t && fread(t, 1, (size_t)sz, f) != (size_t)sz) { free(t); t = NULL; }
        if (t) t[sz] = 0;
    }
    fclose(f);
    return t;
}

static int is_zip(const char* n) {
    size_t l = strlen(n);
    return l > 4 && n[l - 4] == '.' && (n[l - 3] | 0x20) == 'z' && (n[l - 2] | 0x20) == 'i' && (n[l - 1] | 0x20) == 'p';
}

/* "pack-" + the file name without .zip, lowercase, other characters as '-' */
static void legacy_id(const char* file, char* id, size_t n) {
    size_t k = (size_t)snprintf(id, n, "pack-");
    for (const char* c = file; *c && k + 1 < n && c < file + strlen(file) - 4; ++c) {
        char ch = *c >= 'A' && *c <= 'Z' ? (char)(*c + 32) : *c;
        id[k++] = (ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9') || ch == '.' || ch == '_' ? ch : '-';
    }
    id[k < n ? k : n - 1] = 0;
}

static int cmp_name(const void* a, const void* b) { return strcmp(*(char* const*)a, *(char* const*)b); }
static int cmp_mod(const void* a, const void* b) { return strcmp(((const Ps2Mod*)a)->id, ((const Ps2Mod*)b)->id); }

uint32_t ps2_mods_scan(const char* mods_dir, Ps2Mod* out, uint32_t max, const char* state_text, FILE* log) {
    int count = 0;
    char** names = SDL_GlobDirectory(mods_dir, "*", 0, &count); /* top level only: no '/' in the pattern */
    uint32_t n = 0;
    if (names && count > 1) qsort(names, (size_t)count, sizeof *names, cmp_name); /* the folder's order is not fixed */
    for (int i = 0; names && i < count && n < max; ++i) {
        const char* nm = names[i];
        if (strchr(nm, '/') || nm[0] == '.') continue;
        Ps2Mod* m = &out[n];
        memset(m, 0, sizeof *m);
        snprintf(m->root, sizeof m->root, "%s/%s", mods_dir, nm);
        SDL_PathInfo info;
        if (!SDL_GetPathInfo(m->root, &info)) continue;
        if (info.type == SDL_PATHTYPE_FILE && is_zip(nm)) m->zipped = 1;
        else if (info.type != SDL_PATHTYPE_DIRECTORY) continue;
        size_t sz = 0;
        uint8_t* text = ps2_mod_read(m, "mod.json", MAX_MANIFEST, &sz);
        char err[300];
        if (text) {
            int ok = ps2_mod_parse(m, (const char*)text, sz, err, sizeof err);
            free(text);
            if (!ok) {
                if (log) fprintf(log, "mods: %s: %s (ignored)\n", m->root, err);
                continue;
            }
        } else if (m->zipped) {
            legacy_id(nm, m->id, sizeof m->id);
            snprintf(m->name, sizeof m->name, "%.*s", (int)(strlen(nm) - 4), nm);
            snprintf(m->description, sizeof m->description, "Pack de textures (.zip sans mod.json)");
            m->legacy_pack = 1;
            m->scope = PS2_MOD_SCOPE_LAUNCHER;
        } else {
            continue; /* a folder without mod.json: not a mod */
        }
        int dup = 0;
        for (uint32_t k = 0; k < n; ++k) dup |= strcmp(out[k].id, m->id) == 0;
        if (dup) {
            if (log) fprintf(log, "mods: %s: id \"%s\" already used by another mod (ignored)\n", m->root, m->id);
            ps2_mod_free(m);
            continue;
        }
        m->enabled = state_text ? ps2_mods_state(state_text, m->id, m->enabled_by_default) : m->enabled_by_default;
        ++n;
    }
    SDL_free(names);
    qsort(out, n, sizeof *out, cmp_mod);
    return n;
}

static int is_png(const char* n) {
    size_t l = strlen(n);
    return l > 4 && n[l - 4] == '.' && (n[l - 3] | 0x20) == 'p' && (n[l - 2] | 0x20) == 'n' && (n[l - 1] | 0x20) == 'g';
}

uint32_t ps2_mods_add_textures(const Ps2Mod* mods, uint32_t n, Ps2TexPack* p, FILE* log) {
    uint32_t total = 0;
    char err[400];
    for (uint32_t k = 0; k < n; ++k) {
        const Ps2Mod* m = &mods[k];
        if (!m->enabled || (!m->legacy_pack && !m->textures[0])) continue;
        uint32_t added = 0;
        if (m->zipped) {
            added = ps2_texpack_add_zip(p, m->root, m->legacy_pack ? NULL : m->textures, err, sizeof err);
        } else {
            char dir[PS2_MOD_PATH_MAX + 260];
            snprintf(dir, sizeof dir, "%s/%s", m->root, m->textures);
            int count = 0;
            char** files = SDL_GlobDirectory(dir, NULL, 0, &count); /* every file, recursively */
            const char** keep = calloc(count > 0 ? (size_t)count : 1, sizeof *keep);
            uint32_t kn = 0;
            for (int i = 0; files && keep && i < count; ++i)
                if (is_png(files[i]) || strcmp(files[i], "textures.txt") == 0) keep[kn++] = files[i];
            if (keep) added = ps2_texpack_add_dir(p, dir, keep, kn, err, sizeof err);
            free(keep);
            SDL_free(files);
        }
        if (!added && log) fprintf(log, "mods: %s: %s\n", m->id, err);
        total += added;
    }
    return total;
}
