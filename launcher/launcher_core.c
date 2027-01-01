/* FR : Logique du lanceur sans fenêtre (chemins, .ini, packs), testée par tests/launcher. */
/* Launcher logic without any window (DEC-063). */
#include "launcher_core.h"

#include <ctype.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "formats/ps2_zip.h"

#if defined(__ANDROID__)
#include <sys/system_properties.h>
#include <sys/utsname.h>
#endif

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h> /* GlobalMemoryStatusEx (lc_ram_avail_mib) */
#endif

static void copy(char* out, size_t out_size, const char* s, size_t n) {
    if (!out_size) return;
    if (n >= out_size) n = out_size - 1;
    memcpy(out, s, n);
    out[n] = 0;
}

int lc_boot_name(const char* cnf, size_t cnf_size, char* out, size_t out_size) {
    size_t i = 0;
    while (i < cnf_size) {
        size_t end = i;
        while (end < cnf_size && cnf[end] != '\n' && cnf[end] != '\r') ++end;
        size_t j = i;
        while (j < end && (cnf[j] == ' ' || cnf[j] == '\t')) ++j;
        if (end - j >= 5 && strncmp(cnf + j, "BOOT2", 5) == 0) {
            const char* eq = memchr(cnf + j, '=', end - j);
            if (eq) {
                /* the name follows the last ':' or '\' and stops at ';' or a blank */
                const char* s = eq + 1;
                for (const char* p = eq + 1; p < cnf + end; ++p)
                    if (*p == ':' || *p == '\\' || *p == '/') s = p + 1;
                while (s < cnf + end && (*s == ' ' || *s == '\t')) ++s;
                const char* e = s;
                while (e < cnf + end && *e != ';' && *e != ' ' && *e != '\t') ++e;
                if (e > s) { copy(out, out_size, s, (size_t)(e - s)); return 1; }
            }
        }
        i = end + 1;
    }
    return 0;
}

void lc_stamp_write(const LcStamp* s, char* out, size_t out_size) {
    snprintf(out, out_size,
             "version=%s\niso=%s\niso_size=%" PRIu64 "\niso_mtime=%" PRId64 "\ntools_size=%" PRIu64 "\ntools_mtime=%" PRId64
             "\ncompiler=%s\ncpu=%s\n",
             s->version, s->iso, s->iso_size, s->iso_mtime, s->tools_size, s->tools_mtime, s->compiler, s->cpu);
}

/* value of "key=" at the start of a line, up to the end of the line */
static int value_of(const char* text, const char* key, char* out, size_t out_size) {
    size_t kl = strlen(key);
    for (const char* p = text; p && *p;) {
        if (strncmp(p, key, kl) == 0 && p[kl] == '=') {
            const char* v = p + kl + 1;
            const char* e = v;
            while (*e && *e != '\n' && *e != '\r') ++e;
            copy(out, out_size, v, (size_t)(e - v));
            return 1;
        }
        p = strchr(p, '\n');
        if (p) ++p;
    }
    return 0;
}

int lc_stamp_read(LcStamp* s, const char* text) {
    char b[64];
    memset(s, 0, sizeof *s);
    int ok = value_of(text, "version", s->version, sizeof s->version) && value_of(text, "iso", s->iso, sizeof s->iso) &&
             value_of(text, "compiler", s->compiler, sizeof s->compiler) && value_of(text, "cpu", s->cpu, sizeof s->cpu);
    if (ok && value_of(text, "iso_size", b, sizeof b)) s->iso_size = strtoull(b, NULL, 10); else ok = 0;
    if (ok && value_of(text, "iso_mtime", b, sizeof b)) s->iso_mtime = strtoll(b, NULL, 10); else ok = 0;
    if (ok && value_of(text, "tools_size", b, sizeof b)) s->tools_size = strtoull(b, NULL, 10); else ok = 0;
    if (ok && value_of(text, "tools_mtime", b, sizeof b)) s->tools_mtime = strtoll(b, NULL, 10); else ok = 0;
    return ok;
}

int lc_stamp_equal(const LcStamp* a, const LcStamp* b) {
    return strcmp(a->version, b->version) == 0 && strcmp(a->iso, b->iso) == 0 && a->iso_size == b->iso_size &&
           a->iso_mtime == b->iso_mtime && a->tools_size == b->tools_size && a->tools_mtime == b->tools_mtime &&
           strcmp(a->compiler, b->compiler) == 0 && strcmp(a->cpu, b->cpu) == 0;
}

void lc_host_cpu(char* out, size_t out_size) {
#if (defined(__x86_64__) || defined(__i386__)) && (defined(__GNUC__) || defined(__clang__))
    /* brand string (leaves 0x80000002..4) plus the feature words of leaves
     * 1 and 7: two processors with the same name but different features
     * (a virtual machine) still differ */
    unsigned r[12] = {0}, a, b, cx, d, f1 = 0, f7 = 0;
    __asm__("cpuid" : "=a"(a), "=b"(b), "=c"(cx), "=d"(d) : "a"(0x80000000u), "c"(0u));
    if (a >= 0x80000004u)
        for (unsigned i = 0; i < 3; ++i)
            __asm__("cpuid" : "=a"(r[4 * i]), "=b"(r[4 * i + 1]), "=c"(r[4 * i + 2]), "=d"(r[4 * i + 3]) : "a"(0x80000002u + i), "c"(0u));
    __asm__("cpuid" : "=a"(a), "=b"(b), "=c"(cx), "=d"(d) : "a"(0u), "c"(0u));
    unsigned max = a;
    __asm__("cpuid" : "=a"(a), "=b"(b), "=c"(f1), "=d"(d) : "a"(1u), "c"(0u));
    if (max >= 7) __asm__("cpuid" : "=a"(a), "=b"(f7), "=c"(cx), "=d"(d) : "a"(7u), "c"(0u));
    char brand[49];
    memcpy(brand, r, 48);
    brand[48] = 0;
    const char* s = brand;
    while (*s == ' ') ++s;
    char tmp[96];
    snprintf(tmp, sizeof tmp, "%s %08x %08x", *s ? s : "x86", f1, f7);
    for (char* p = tmp; *p; ++p) if (*p == '\n' || *p == '\r' || *p == '=') *p = ' ';
    copy(out, out_size, tmp, strlen(tmp));
#elif defined(__aarch64__) || defined(_M_ARM64)
    copy(out, out_size, "arm64", 5);
#else
    copy(out, out_size, "unknown", 7);
#endif
}

uint64_t lc_ram_avail_mib(void) {
#if defined(_WIN32)
    MEMORYSTATUSEX ms;
    ms.dwLength = sizeof ms;
    return GlobalMemoryStatusEx(&ms) ? (uint64_t)(ms.ullAvailPhys >> 20) : 0;
#elif defined(__linux__)
    FILE* f = fopen("/proc/meminfo", "r");
    if (!f) return 0;
    char line[256];
    uint64_t kb = 0;
    while (fgets(line, sizeof line, f))
        if (strncmp(line, "MemAvailable:", 13) == 0) {
            kb = strtoull(line + 13, NULL, 10);
            break;
        }
    fclose(f);
    return kb / 1024u;
#else
    return 0;
#endif
}

int lc_jobs_for_memory(int cpu_jobs, uint64_t avail_mib, uint64_t per_job_mib, uint64_t reserve_mib) {
    if (cpu_jobs < 1) cpu_jobs = 1;
    if (!avail_mib || !per_job_mib) return cpu_jobs;
    const uint64_t fit = avail_mib > reserve_mib ? (avail_mib - reserve_mib) / per_job_mib : 0;
    if (fit < 1) return 1;
    return fit < (uint64_t)cpu_jobs ? (int)fit : cpu_jobs;
}

int lc_android_old_zig(const char* kernel, int sdk) {
    int major = 0, minor = 0;
    if (sdk < 30 || !kernel || sscanf(kernel, "%d.%d", &major, &minor) != 2) return 1;
    return major < 4 || (major == 4 && minor < 19); /* 4.19: the oldest kernel Zig 0.14 is made for */
}

int lc_android_old_zig_here(void) {
#if defined(__ANDROID__)
    struct utsname u;
    char sdk[PROP_VALUE_MAX] = "";
    __system_property_get("ro.build.version.sdk", sdk);
    return lc_android_old_zig(uname(&u) == 0 ? u.release : NULL, atoi(sdk));
#else
    return 0;
#endif
}

int lc_memory_allows_job(int running, uint64_t avail_mib, uint64_t per_job_mib, uint64_t reserve_mib) {
    if (running <= 0 || !avail_mib) return 1;
    return avail_mib >= reserve_mib + per_job_mib;
}

void lc_settings_write(const LcSettings* s, char* out, size_t out_size) {
    snprintf(out, out_size, "iso=%s\nfolder=%s\npad=%s\npad_name=%s\npack=%s\nexport_textures=%d\n", s->iso, s->folder, s->pad,
             s->pad_name, s->pack, s->export_textures ? 1 : 0);
}

void lc_settings_read(LcSettings* s, const char* text) {
    memset(s, 0, sizeof *s);
    value_of(text, "iso", s->iso, sizeof s->iso);
    value_of(text, "folder", s->folder, sizeof s->folder);
    value_of(text, "pad", s->pad, sizeof s->pad);
    value_of(text, "pad_name", s->pad_name, sizeof s->pad_name);
    value_of(text, "pack", s->pack, sizeof s->pack);
    char b[16];
    s->export_textures = value_of(text, "export_textures", b, sizeof b) && b[0] == '1';
}

int lc_report_entry(const char* json, char* out9) {
    const char* p = strstr(json, "\"entry\"");
    if (!p) return 0;
    p = strchr(p + 7, '"');
    if (!p) return 0;
    ++p;
    for (int i = 0; i < 8; ++i)
        if (!isxdigit((unsigned char)p[i])) return 0;
    if (p[8] != '"') return 0;
    memcpy(out9, p, 8);
    out9[8] = 0;
    return 1;
}

/* the word after key in a line ending at end; "" if absent */
static void line_word(const char* line, const char* end, const char* key, int to_end, char* out, size_t n) {
    const size_t k = strlen(key);
    out[0] = 0;
    for (const char* p = line; p + k <= end; ++p) {
        if (strncmp(p, key, k) != 0 || (p > line && p[-1] != ' ')) continue;
        size_t i = 0;
        for (p += k; p < end && i + 1 < n && (to_end || *p != ' '); ++p)
            if ((unsigned char)*p >= 0x20) out[i++] = *p;
        out[i] = 0;
        return;
    }
}
static const char* shown_renderer(const char* s) {
    return !strcmp(s, "vulkan") ? "Vulkan" : !strcmp(s, "opengl") ? "OpenGL" : !strcmp(s, "direct3d11") ? "Direct3D 11" : !strcmp(s, "cpu") ? "processeur" : "";
}
int lc_run_status(const char* log, LcRunStatus* s) {
    memset(s, 0, sizeof *s);
    const char *line = NULL, *q = log;
    static const char tag[] = "runner: status ";
    while (q && (q = strstr(q, tag)) != NULL) {
        if (q == log || q[-1] == '\n') line = q;
        q += sizeof tag - 1;
    }
    if (!line) return 0;
    line += sizeof tag - 1;
    const char* end = line + strcspn(line, "\r\n");
    const char* dev = strstr(line, " device=");
    const char* keys_end = dev && dev < end ? dev : end;
    char r[16], a[16], p[16], soft[4];
    line_word(line, keys_end, "renderer=", 0, r, sizeof r);
    line_word(line, keys_end, "asked=", 0, a, sizeof a);
    line_word(line, keys_end, "profile=", 0, p, sizeof p);
    line_word(line, keys_end, "software=", 0, soft, sizeof soft);
    if (keys_end < end) line_word(keys_end + 1, end, "device=", 1, s->device, sizeof s->device);
    if (!*shown_renderer(r)) { s->device[0] = 0; return 0; }
    snprintf(s->renderer, sizeof s->renderer, "%s", shown_renderer(r));
    snprintf(s->asked, sizeof s->asked, "%s", shown_renderer(a));
    snprintf(s->profile, sizeof s->profile, "%s", !strcmp(p, "low") ? "modeste" : !strcmp(p, "medium") ? "moyen" : !strcmp(p, "high") ? "performant" : "");
    if (soft[0] == '1' && strcmp(a, "cpu") != 0) s->warning = LC_RUN_SOFTWARE; /* (the processor chosen by the player: no warning) */
    else if (s->asked[0] && strcmp(r, a) != 0) s->warning = LC_RUN_FALLBACK;
    return 1;
}

int lc_compiler(const char* zig_path, const char* cc_env, const char* prefix[2]) {
    if (zig_path && *zig_path) { prefix[0] = zig_path; prefix[1] = "cc"; return 2; }
    prefix[0] = cc_env && *cc_env ? cc_env : "cc";
    prefix[1] = NULL;
    return 1;
}

/* DEC-119: -march=native unless lc_use_generic_cpu was called (Zig's
 * detection of the processor stops on SIGILL under an ARM translator, as in
 * the Android emulator) / FR : processeur generique si la detection echoue */
static const char* cpu_flag = "-march=native";
static int cpu_generic;
void lc_use_generic_cpu(void) {
    cpu_generic = 1;
#if defined(__aarch64__) || defined(__ANDROID__)
    cpu_flag = "-mcpu=generic";
#else
    cpu_flag = "-march=x86-64";
#endif
}
int lc_generic_cpu(void) { return cpu_generic; }

int lc_compile_args(const char* const prefix[], int nprefix, const char* include_dir, const char* src, const char* obj,
                    char* storage, size_t storage_size, const char* argv[LC_MAX_ARGS]) {
    /* -fvisibility=hidden: only the tables marked PS2_EXPORT leave the
     * library, so calls between game functions stay direct (DEC-063).
     * -march=native (DEC-090): the module is built on the machine that runs
     * it (its processor is in the build stamp), so it may use AVX/AVX2
     * (VU vector float: -19 % on the VU1 thread). -ffp-contract=off: no
     * fused multiply-add, the float results stay those of the PS2 model. */
#ifdef _WIN32
    static const char* const flags[] = {"-std=c11", "-O2", "-w", "CPU", "-ffp-contract=off"}; /* PE: exports are the dllexport tables */
#elif defined(__ANDROID__)
    /* DEC-109: the bundled Zig on the phone; musl's headers (same types as
     * bionic on arm64: the runtime headers use stddef, stdint, string only) */
    static const char* const flags[] = {"-target", "aarch64-linux-musl", "-std=c11", "-O2", "-w", "CPU",
                                        "-ffp-contract=off", "-fPIC", "-fvisibility=hidden"};
#else
    static const char* const flags[] = {"-std=c11", "-O2", "-w", "CPU", "-ffp-contract=off", "-fPIC", "-fvisibility=hidden"};
#endif
    if (snprintf(storage, storage_size, "-I%s", include_dir) >= (int)storage_size) return 0;
    int n = 0;
    for (int i = 0; i < nprefix; ++i) argv[n++] = prefix[i];
    for (size_t i = 0; i < sizeof flags / sizeof flags[0]; ++i) argv[n++] = strcmp(flags[i], "CPU") == 0 ? cpu_flag : flags[i];
    argv[n++] = storage;
    argv[n++] = "-c";
    argv[n++] = src;
    argv[n++] = "-o";
    argv[n++] = obj;
    argv[n] = NULL;
    return n;
}

int lc_link_args(const char* const prefix[], int nprefix, const char* const objs[], int nobjs, const char* host_lib,
                 const char* out, const char* argv[], int max_args) {
#if defined(__ANDROID__)
    /* DEC-109: no C library of Zig's (bionic's, already in the process,
     * resolves memcpy and the like); host_lib = libps2game.so, needed by name */
    static const char* const extra[] = {"-target", "aarch64-linux-musl", "-nostdlib"};
#else
    static const char* const extra[1] = {NULL};
#endif
    const int nextra = (int)(sizeof extra / sizeof extra[0]) - (extra[0] == NULL);
    if (nprefix + nextra + nobjs + (host_lib ? 5 : 4) > max_args) return 0;
    int n = 0;
    for (int i = 0; i < nprefix; ++i) argv[n++] = prefix[i];
    for (int i = 0; i < nextra; ++i) argv[n++] = extra[i];
    argv[n++] = "-shared";
    for (int i = 0; i < nobjs; ++i) argv[n++] = objs[i];
    if (host_lib) argv[n++] = host_lib;
    argv[n++] = "-o";
    argv[n++] = out;
    argv[n] = NULL;
    return n;
}

static int ends_with(const char* name, const char* ext) {
    size_t n = strlen(name), e = strlen(ext);
    if (n <= e + 1 || name[n - e - 1] != '.') return 0;
    for (size_t i = 0; i < e; ++i)
        if (tolower((unsigned char)name[n - e + i]) != ext[i]) return 0;
    return 1;
}

int lc_entry_wanted(const char* name, int is_dir) { return lc_entry_wanted_ext(name, is_dir, "iso"); }
int lc_entry_wanted_ext(const char* name, int is_dir, const char* ext) {
    if (!name[0] || name[0] == '.') return 0;
    return is_dir || ends_with(name, ext);
}

/* the rule of ps2_texpack.c (DEC-073, DEC-085): "<16 hex>.png" or
 * "<16 hex><_ - space .><words>.png" */
static int texture_name(const char* b) {
    size_t n = strlen(b);
    if (n < 20 || !ends_with(b, "png") || b[n - 4] != '.') return 0;
    if (n > 20 && b[16] != '_' && b[16] != '-' && b[16] != ' ' && b[16] != '.') return 0;
    for (int k = 0; k < 16; ++k)
        if (!isxdigit((unsigned char)b[k])) return 0;
    return 1;
}

/* DEC-107: a picture named by its place on the disc, as DBZ Studio exports
 * the textures without a hash name: "e<entry>_0x<offset>_t<texture>.png",
 * then nothing or "_ - space ." and free words (rule of ps2_texpack.c
 * name_place; the folder, the archive's name, is checked by the game) */
static int place_name(const char* b) {
    size_t n = strlen(b);
    if (n < 4 || !ends_with(b, "png") || b[n - 4] != '.') return 0;
    static const char* const pre[3] = {"e", "_0x", "_t"};
    const char* c = b;
    for (int k = 0; k < 3; ++k) {
        size_t pl = strlen(pre[k]);
        if (strncmp(c, pre[k], pl) != 0) return 0;
        c += pl;
        int digits = 0;
        while (k == 1 ? isxdigit((unsigned char)*c) : isdigit((unsigned char)*c)) { ++c; ++digits; }
        if (digits == 0 || digits > 9) return 0;
    }
    return *c == '.' || *c == '_' || *c == '-' || *c == ' ';
}

static int pack_textures(Ps2Zip* z0) {
    Ps2Zip z = *z0;
    int n = 0;
    for (uint32_t i = 0; i < z.count; ++i) {
        const char* b = strrchr(z.entries[i].name, '/');
        b = b ? b + 1 : z.entries[i].name;
        if (z.entries[i].is_dir) continue;
        if (texture_name(b) || place_name(b)) {
            ++n;
        } else if (strcmp(z.entries[i].name, "textures.txt") == 0) {
            /* lines that start with a name (checked fully by the game) */
            uint8_t* t = ps2_zip_extract(&z, i, (size_t)4 << 20);
            size_t len = z.entries[i].size;
            for (size_t s = 0; t && s < len;) {
                while (s < len && (t[s] == ' ' || t[s] == '\t')) ++s;
                int hex = s + 16 < len;
                for (size_t k = 0; hex && k < 16; ++k) hex = isxdigit(t[s + k]) != 0;
                n += hex;
                while (s < len && t[s] != '\n') ++s;
                ++s;
            }
            free(t);
        }
    }
    return n;
}

int lc_pack_textures(const uint8_t* data, size_t size) {
    Ps2Zip z;
    if (!ps2_zip_open(&z, data, size)) return -1;
    int n = pack_textures(&z);
    ps2_zip_close(&z);
    return n;
}

int lc_pack_textures_file(const char* path, int* has_manifest) {
    Ps2Zip z;
    if (!ps2_zip_open_file(&z, path)) return -1;
    int n = pack_textures(&z);
    if (has_manifest) {
        *has_manifest = 0;
        for (uint32_t i = 0; i < z.count; ++i) *has_manifest |= !z.entries[i].is_dir && strcmp(z.entries[i].name, "mod.json") == 0;
    }
    ps2_zip_close(&z);
    return n;
}

int lc_pack_file_name(const char* path, char* out, size_t out_size) {
    const char* b = strrchr(path, '/');
    b = b ? b + 1 : path;
    size_t n = strlen(b);
    if (!ends_with(b, "zip") || n >= out_size || n > 200) return 0;
    for (size_t i = 0; i < n; ++i) {
        unsigned char c = (unsigned char)b[i];
        if (c < 0x20 || c == '\\' || c == ':' || c == '*' || c == '?' || c == '"' || c == '<' || c == '>' || c == '|') return 0;
    }
    if (b[0] == '.') return 0;
    memcpy(out, b, n + 1);
    return 1;
}

static int casecmp(const char* a, const char* b) {
    for (;; ++a, ++b) {
        int x = tolower((unsigned char)*a), y = tolower((unsigned char)*b);
        if (x != y || !x) return x - y;
    }
}

static int entry_cmp(const void* pa, const void* pb) {
    const LcEntry* a = (const LcEntry*)pa;
    const LcEntry* b = (const LcEntry*)pb;
    if (a->is_dir != b->is_dir) return b->is_dir - a->is_dir;
    int c = casecmp(a->name, b->name);
    return c ? c : strcmp(a->name, b->name);
}

void lc_entries_sort(LcEntry* e, int n) {
    if (n > 1) qsort(e, (size_t)n, sizeof *e, entry_cmp);
}

int lc_is_root(const char* path) {
    if (path[0] == '/' && !path[1]) return 1;
    return isalpha((unsigned char)path[0]) && path[1] == ':' && (!path[2] || (path[2] == '/' && !path[3]));
}

void lc_slashes(char* path) {
    for (; *path; ++path)
        if (*path == '\\') *path = '/';
}

void lc_parent(char* path) {
    if (lc_is_root(path)) return;
    size_t n = strlen(path);
    while (n > 1 && path[n - 1] == '/') path[--n] = 0;
    char* s = strrchr(path, '/');
    if (!s) { path[0] = 0; return; }
    if (s == path) path[1] = 0;
    else if (s == path + 2 && path[1] == ':') path[3] = 0; /* "C:/a" -> "C:/" */
    else *s = 0;
}

int lc_join(char* out, size_t out_size, const char* dir, const char* name) {
    size_t n = strlen(dir);
    const char* sep = n && dir[n - 1] == '/' ? "" : "/";
    return snprintf(out, out_size, "%s%s%s", dir, sep, name) < (int)out_size;
}

/* ---- display.ini keys (DEC-062, DEC-079) ---- */

/* line [b, e) holds "key = ..." (spaces around, before any comment)? value start in *v */
static int ini_line_is(const char* b, const char* e, const char* key, const char** v) {
    while (b < e && (*b == ' ' || *b == '\t')) ++b;
    size_t k = strlen(key);
    if ((size_t)(e - b) < k || strncmp(b, key, k) != 0) return 0;
    b += k;
    while (b < e && (*b == ' ' || *b == '\t')) ++b;
    if (b >= e || *b != '=') return 0;
    ++b;
    while (b < e && (*b == ' ' || *b == '\t')) ++b;
    *v = b;
    return 1;
}

int lc_ini_get(const char* text, const char* key, char* out, size_t out_size) {
    for (const char* b = text; b && *b;) {
        const char* e = strchr(b, '\n');
        if (!e) e = b + strlen(b);
        const char* v;
        if (ini_line_is(b, e, key, &v)) {
            const char* ve = v;
            while (ve < e && *ve != '#' && *ve != ';' && *ve != '\r' && *ve != ' ' && *ve != '\t') ++ve;
            if (!out_size) return 1;
            size_t n = (size_t)(ve - v) < out_size - 1 ? (size_t)(ve - v) : out_size - 1;
            memcpy(out, v, n);
            out[n] = 0;
            return 1;
        }
        b = *e ? e + 1 : e;
    }
    return 0;
}

int lc_ini_set(const char* text, const char* key, const char* value, char* out, size_t out_size) {
    size_t o = 0;
    int done = 0;
    if (!out_size) return 0;
    out[0] = 0;
#define LC_PUT(s, n) do { if (o + (n) >= out_size) return 0; memcpy(out + o, (s), (n)); o += (n); out[o] = 0; } while (0)
    for (const char* b = text ? text : ""; *b;) {
        const char* e = strchr(b, '\n');
        const char* next = e ? e + 1 : b + strlen(b);
        if (!e) e = next;
        const char* v;
        if (!done && ini_line_is(b, e, key, &v)) {
            LC_PUT(key, strlen(key));
            LC_PUT(" = ", 3);
            LC_PUT(value, strlen(value));
            LC_PUT("\n", 1);
            done = 1;
        } else {
            LC_PUT(b, (size_t)(e - b));
            LC_PUT("\n", 1);
        }
        b = next;
    }
    if (!done) {
        LC_PUT(key, strlen(key));
        LC_PUT(" = ", 3);
        LC_PUT(value, strlen(value));
        LC_PUT("\n", 1);
    }
#undef LC_PUT
    return 1;
}

