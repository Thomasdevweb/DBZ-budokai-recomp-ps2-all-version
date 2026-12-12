/* Launcher logic (DEC-063): SYSTEM.CNF boot name, build stamp, settings,
 * report entry, compiler and command lines, picker entries and paths. */
#include "launcher_core.h"

#include <stdio.h>
#include <string.h>

static int checks, failures;
#define CHECK(x) do { ++checks; if (!(x)) { ++failures; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #x); } } while (0)
#define CHECK_STR(a, b) do { ++checks; if (strcmp((a), (b)) != 0) { ++failures; printf("FAIL %s:%d: \"%s\" != \"%s\"\n", __FILE__, __LINE__, (a), (b)); } } while (0)

static void boot_names(void) {
    char b[64];
    const char cnf[] = "BOOT2 = cdrom0:\\SLPS_251.74;1\r\nVER = 1.00\r\nVMODE = NTSC\r\n";
    CHECK(lc_boot_name(cnf, sizeof cnf - 1, b, sizeof b));
    CHECK_STR(b, "SLPS_251.74");
    CHECK(lc_is_supported(b));
    const char tight[] = "VER=1.00\nBOOT2=cdrom0:\\SLUS_123.45;1";
    CHECK(lc_boot_name(tight, sizeof tight - 1, b, sizeof b));
    CHECK_STR(b, "SLUS_123.45");
    CHECK(!lc_is_supported(b));
    CHECK(lc_is_supported("slps_251.74"));
    CHECK(!lc_is_supported("SLPS_251.7"));
    CHECK(!lc_is_supported("SLPS_251.745"));
    const char none[] = "BOOT = cdrom:\\PSX.EXE;1\n";
    CHECK(!lc_boot_name(none, sizeof none - 1, b, sizeof b));
    const char empty_name[] = "BOOT2 = cdrom0:\\;1\n";
    CHECK(!lc_boot_name(empty_name, sizeof empty_name - 1, b, sizeof b));
    /* no terminating zero inside the buffer: only cnf_size bytes are read */
    const char cut[] = "BOOT2 = cdrom0:\\SLPS_251.74;1";
    CHECK(lc_boot_name(cut, 22, b, sizeof b)); /* 16 bytes before the name */
    CHECK_STR(b, "SLPS_2");
    char small[6];
    CHECK(lc_boot_name(cnf, sizeof cnf - 1, small, sizeof small));
    CHECK_STR(small, "SLPS_");
}

static void stamps(void) {
    LcStamp a, b;
    memset(&a, 0, sizeof a);
    snprintf(a.version, sizeof a.version, "abc123");
    snprintf(a.iso, sizeof a.iso, "/home/deck/Dragon Ball Z (Japan).iso");
    a.iso_size = 4700000000ull;
    a.iso_mtime = -5;
    a.tools_size = 123456789;
    a.tools_mtime = 1764000000000000000ll;
    snprintf(a.compiler, sizeof a.compiler, "/opt/x/toolchain/zig/zig cc");
    lc_host_cpu(a.cpu, sizeof a.cpu);
    CHECK(a.cpu[0] != 0 && !strchr(a.cpu, '\n'));
    char t[4096];
    lc_stamp_write(&a, t, sizeof t);
    CHECK(lc_stamp_read(&b, t));
    CHECK(lc_stamp_equal(&a, &b));
    CHECK_STR(b.iso, a.iso);
    CHECK(b.iso_size == a.iso_size && b.iso_mtime == -5 && b.tools_mtime == a.tools_mtime);
    LcStamp c = a;
    c.iso_size += 1;
    CHECK(!lc_stamp_equal(&a, &c));
    c = a;
    c.tools_mtime += 1;
    CHECK(!lc_stamp_equal(&a, &c));
    c = a;
    snprintf(c.compiler, sizeof c.compiler, "cc");
    CHECK(!lc_stamp_equal(&a, &c));
    c = a;
    snprintf(c.version, sizeof c.version, "abc124");
    CHECK(!lc_stamp_equal(&a, &c));
    c = a; /* another processor: the module (-march=native) is rebuilt (DEC-090) */
    snprintf(c.cpu, sizeof c.cpu, "AMD Custom APU 0405 00000000 00000000");
    CHECK(!lc_stamp_equal(&a, &c));
    /* a missing key: not a valid stamp (cpu included: stamps written before DEC-090 rebuild) */
    CHECK(!lc_stamp_read(&b, "version=x\niso=/a\niso_size=1\niso_mtime=2\ntools_size=3\ncompiler=cc\n"));
    CHECK(!lc_stamp_read(&b, "version=x\niso=/a\niso_size=1\niso_mtime=2\ntools_size=3\ntools_mtime=4\ncompiler=cc\n"));
    CHECK(!lc_stamp_read(&b, ""));
    /* "iso=" must not match "iso_size=" or the reverse */
    CHECK(lc_stamp_read(&b, "iso_size=7\niso_mtime=8\ntools_size=9\ntools_mtime=10\ncompiler=cc\ncpu=x\nversion=v\niso=/x.iso\n"));
    CHECK_STR(b.iso, "/x.iso");
    CHECK(b.iso_size == 7 && b.tools_mtime == 10);
}

static void settings(void) {
    LcSettings s, r;
    memset(&s, 0, sizeof s);
    snprintf(s.iso, sizeof s.iso, "/run/media/mmcblk0p1/jeux/DBZ.iso");
    snprintf(s.folder, sizeof s.folder, "/run/media/mmcblk0p1/jeux");
    snprintf(s.pad, sizeof s.pad, "030000004c050000cc09000011810000");
    snprintf(s.pad_name, sizeof s.pad_name, "PS4 Controller");
    char t[3000];
    lc_settings_write(&s, t, sizeof t);
    lc_settings_read(&r, t);
    CHECK_STR(r.iso, s.iso);
    CHECK_STR(r.folder, s.folder);
    CHECK_STR(r.pad, s.pad);
    CHECK_STR(r.pad_name, s.pad_name);
    lc_settings_read(&r, "folder=/a\r\n");
    CHECK_STR(r.iso, "");
    CHECK_STR(r.folder, "/a");
    CHECK_STR(r.pad, ""); /* older launcher.ini: the last gamepad used */
    lc_settings_read(&r, "pad_name=X\npad=0300\n");
    CHECK_STR(r.pad, "0300");
    CHECK_STR(r.pad_name, "X");
}

static void packs(void) {
    LcSettings s, r;
    memset(&s, 0, sizeof s);
    snprintf(s.pack, sizeof s.pack, "HD Goku.zip");
    s.export_textures = 1;
    char t[3000];
    lc_settings_write(&s, t, sizeof t);
    lc_settings_read(&r, t);
    CHECK_STR(r.pack, "HD Goku.zip");
    CHECK(r.export_textures == 1);
    lc_settings_read(&r, "iso=/a.iso\n");
    CHECK(r.export_textures == 0 && r.pack[0] == 0); /* older launcher.ini: original textures */
    /* DEC-101: the HD textures of DEC-096 are no longer a launcher setting:
     * an older launcher.ini with them still reads, and they are not written back */
    lc_settings_read(&r, "iso=/a.iso\nupscale=6\nupscale_style=digital\nexport_textures=1\n");
    CHECK_STR(r.iso, "/a.iso");
    CHECK(r.export_textures == 1);
    lc_settings_write(&r, t, sizeof t);
    CHECK(strstr(t, "upscale") == NULL);
    CHECK(lc_entry_wanted_ext("Pack.ZIP", 0, "zip"));
    CHECK(!lc_entry_wanted_ext("Pack.iso", 0, "zip"));
    CHECK(!lc_entry_wanted_ext(".zip", 0, "zip"));
    CHECK(lc_entry_wanted("jeu.iso", 0) && !lc_entry_wanted("jeu.zip", 0));
    char n[256];
    CHECK(lc_pack_file_name("/home/x/Mods/HD Goku.zip", n, sizeof n));
    CHECK_STR(n, "HD Goku.zip");
    CHECK(!lc_pack_file_name("/home/x/pack.rar", n, sizeof n));
    CHECK(!lc_pack_file_name("/home/x/a:b.zip", n, sizeof n));
    CHECK(!lc_pack_file_name("/home/x/.zip", n, sizeof n));
    /* an archive with one texture name and other files (stored entries) */
    /* DEC-085: words after the name; no separator is not a name; an empty
     * textures.txt names nothing */
    static const char* const names[] = {"textures/0123456789abcdef.png", "readme.txt", "x/0123456789abcdeg.png",
                                        "a/0123456789abcdef_goku face.PNG", "0123456789abcdefx.png", "textures.txt",
                                        /* DEC-107: names by place on the disc (2 counted) */
                                        "DATA_JP/e0012_0x40_t3.png", "DATA_JP/e12_0xzz_t3.png", "e1_0xA0_t0_goku.PNG",
                                        "DATA_JP/e1_0x10_t2x.png"};
    enum { N = 10 };
    static uint8_t z[2048];
    size_t o = 0, off[N], cd;
    for (int i = 0; i < N; ++i) {
        size_t nl = strlen(names[i]);
        off[i] = o;
        static const uint8_t lh[30] = {0x50, 0x4b, 3, 4, 20};
        memcpy(z + o, lh, 30);
        z[o + 26] = (uint8_t)nl;
        o += 30;
        memcpy(z + o, names[i], nl);
        o += nl;
    }
    cd = o;
    for (int i = 0; i < N; ++i) {
        size_t nl = strlen(names[i]);
        static const uint8_t ch[46] = {0x50, 0x4b, 1, 2, 20, 0, 20};
        memcpy(z + o, ch, 46);
        z[o + 28] = (uint8_t)nl;
        z[o + 42] = (uint8_t)off[i];
        z[o + 43] = (uint8_t)(off[i] >> 8);
        o += 46;
        memcpy(z + o, names[i], nl);
        o += nl;
    }
    static const uint8_t eo[22] = {0x50, 0x4b, 5, 6, 0, 0, 0, 0, N, 0, N, 0};
    memcpy(z + o, eo, 22);
    z[o + 12] = (uint8_t)(o - cd);
    z[o + 13] = (uint8_t)((o - cd) >> 8);
    z[o + 16] = (uint8_t)cd;
    z[o + 17] = (uint8_t)(cd >> 8);
    o += 22;
    CHECK(lc_pack_textures(z, o) == 4);
    CHECK(lc_pack_textures(z, 10) == -1);
    /* DEC-104: the same archive checked on disk, without reading it whole */
    const char* path = "test_launcher_pack.tmp";
    FILE* f = fopen(path, "wb");
    CHECK(f && fwrite(z, 1, o, f) == o);
    if (f) fclose(f);
    int manifest = -1;
    CHECK(lc_pack_textures_file(path, &manifest) == 4);
    CHECK(manifest == 0);
    CHECK(lc_pack_textures_file("no_such_pack.zip", NULL) == -1);
    remove(path);
}

static void report(void) {
    char e[9];
    CHECK(lc_report_entry("{\"input\":\"x\",\"entry\":\"00100008\",\"functions\":4536}", e));
    CHECK_STR(e, "00100008");
    CHECK(lc_report_entry("{\n  \"entry\" : \"0010aBcD\"\n}", e));
    CHECK_STR(e, "0010aBcD");
    CHECK(!lc_report_entry("{\"entry\":\"0010000\"}", e));
    CHECK(!lc_report_entry("{\"entry\":\"001000089\"}", e));
    CHECK(!lc_report_entry("{\"entry\":\"0010000g\"}", e));
    CHECK(!lc_report_entry("{}", e));
}

static void commands(void) {
    const char* pre[2];
    CHECK(lc_compiler("/p/toolchain/zig/zig", "gcc", pre) == 2);
    CHECK_STR(pre[0], "/p/toolchain/zig/zig");
    CHECK_STR(pre[1], "cc");
    CHECK(lc_compiler("", "gcc", pre) == 1);
    CHECK_STR(pre[0], "gcc");
    CHECK(lc_compiler(NULL, NULL, pre) == 1);
    CHECK_STR(pre[0], "cc");
    CHECK(lc_compiler(NULL, "", pre) == 1);
    CHECK_STR(pre[0], "cc");

    const char* zig[2] = {"zig", "cc"};
    char st[64];
    const char* argv[LC_MAX_ARGS];
    int n = lc_compile_args(zig, 2, "/pkg/include", "m.0.c", "m.0.c.o", st, sizeof st, argv);
#ifdef _WIN32
    const char* want[] = {"zig", "cc", "-std=c11", "-O2", "-w", "-march=native", "-ffp-contract=off", "-I/pkg/include", "-c",
                          "m.0.c", "-o", "m.0.c.o"};
#else
    const char* want[] = {"zig", "cc", "-std=c11", "-O2", "-w", "-march=native", "-ffp-contract=off", "-fPIC",
                          "-fvisibility=hidden", "-I/pkg/include", "-c", "m.0.c", "-o", "m.0.c.o"};
#endif
    const int nwant = (int)(sizeof want / sizeof want[0]);
    CHECK(n == nwant);
    for (int i = 0; i < nwant && i < n; ++i) CHECK_STR(argv[i], want[i]);
    CHECK(argv[n] == NULL);
    char tiny[8];
    CHECK(lc_compile_args(zig, 2, "/pkg/include", "a", "b", tiny, sizeof tiny, argv) == 0);
    /* DEC-119: after a failed -march=native, a generic processor; the rest unchanged */
    CHECK(lc_generic_cpu() == 0);
    lc_use_generic_cpu();
    CHECK(lc_generic_cpu() == 1);
    CHECK(lc_compile_args(zig, 2, "/pkg/include", "m.0.c", "m.0.c.o", st, sizeof st, argv) == nwant);
    CHECK_STR(argv[5], "-march=x86-64");
    CHECK_STR(argv[4], "-w");
    CHECK_STR(argv[6], "-ffp-contract=off");

    const char* objs[] = {"a.o", "b.o", "c.o"};
    const char* largv[16];
    n = lc_link_args(zig, 2, objs, 3, NULL, "game.so", largv, 16);
    const char* lwant[] = {"zig", "cc", "-shared", "a.o", "b.o", "c.o", "-o", "game.so"};
    CHECK(n == 8);
    for (int i = 0; i < 8 && i < n; ++i) CHECK_STR(largv[i], lwant[i]);
    CHECK(largv[n] == NULL);
    CHECK(lc_link_args(zig, 2, objs, 3, NULL, "game.so", largv, 8) == 0); /* no room for the NULL */
    CHECK(lc_link_args(zig, 2, objs, 3, NULL, "game.so", largv, 9) == 8);
    /* Windows: the import library of ps2-game.exe follows the objects */
    n = lc_link_args(zig, 2, objs, 3, "bin/ps2-game.dll.a", "game.dll", largv, 16);
    const char* wwant[] = {"zig", "cc", "-shared", "a.o", "b.o", "c.o", "bin/ps2-game.dll.a", "-o", "game.dll"};
    CHECK(n == 9);
    for (int i = 0; i < 9 && i < n; ++i) CHECK_STR(largv[i], wwant[i]);
    CHECK(largv[n] == NULL);
    CHECK(lc_link_args(zig, 2, objs, 3, "x.a", "game.dll", largv, 9) == 0);
    CHECK(lc_link_args(zig, 2, objs, 3, "x.a", "game.dll", largv, 10) == 9);
}

static void picker(void) {
    CHECK(lc_entry_wanted("jeux", 1));
    CHECK(lc_entry_wanted("DBZ.iso", 0));
    CHECK(lc_entry_wanted("DBZ.ISO", 0));
    CHECK(lc_entry_wanted("a.IsO", 0));
    CHECK(!lc_entry_wanted(".iso", 0));
    CHECK(!lc_entry_wanted(".cache", 1));
    CHECK(!lc_entry_wanted("notes.txt", 0));
    CHECK(!lc_entry_wanted("iso", 0));
    CHECK(!lc_entry_wanted("", 1));
    LcEntry e[5] = {{"b.iso", 0}, {"Zeta", 1}, {"A.iso", 0}, {"alpha", 1}, {"a.iso", 0}};
    lc_entries_sort(e, 5);
    CHECK_STR(e[0].name, "alpha");
    CHECK_STR(e[1].name, "Zeta");
    CHECK_STR(e[2].name, "A.iso"); /* same letters: byte order decides */
    CHECK_STR(e[3].name, "a.iso");
    CHECK_STR(e[4].name, "b.iso");
    char p[64];
    snprintf(p, sizeof p, "/home/deck/jeux");
    lc_parent(p);
    CHECK_STR(p, "/home/deck");
    lc_parent(p);
    lc_parent(p);
    CHECK_STR(p, "/");
    lc_parent(p);
    CHECK_STR(p, "/");
    snprintf(p, sizeof p, "/run/media/");
    lc_parent(p);
    CHECK_STR(p, "/run");
    /* Windows drive roots (paths turned to '/' by lc_slashes) */
    snprintf(p, sizeof p, "C:\\Users\\Joueur\\Jeux\\");
    lc_slashes(p);
    CHECK_STR(p, "C:/Users/Joueur/Jeux/");
    lc_parent(p);
    CHECK_STR(p, "C:/Users/Joueur");
    lc_parent(p);
    lc_parent(p);
    CHECK_STR(p, "C:/");
    lc_parent(p);
    CHECK_STR(p, "C:/");
    CHECK(lc_is_root("C:/") && lc_is_root("d:") && lc_is_root("/"));
    CHECK(!lc_is_root("C:/a") && !lc_is_root("/a") && !lc_is_root("") && !lc_is_root("1:/"));
    snprintf(p, sizeof p, "E:/iso");
    lc_parent(p);
    CHECK_STR(p, "E:/");
    char j[16];
    CHECK(lc_join(j, sizeof j, "/a", "b.iso"));
    CHECK_STR(j, "/a/b.iso");
    CHECK(lc_join(j, sizeof j, "/", "b"));
    CHECK_STR(j, "/b");
    CHECK(!lc_join(j, sizeof j, "/very/long/folder", "name.iso"));
}

/* DEC-079: the renderer line of display.ini, other lines kept */
static void display_ini(void) {
    char v[32], out[256];
    const char* t = "window = 1440x1080\nfullscreen = 0\n  renderer=opengl ; chosen\nfps = 60\n";
    CHECK(lc_ini_get(t, "renderer", v, sizeof v));
    CHECK_STR(v, "opengl");
    CHECK(lc_ini_get(t, "fullscreen", v, sizeof v));
    CHECK_STR(v, "0");
    CHECK(!lc_ini_get(t, "render", v, sizeof v)); /* whole key only */
    CHECK(!lc_ini_get("", "renderer", v, sizeof v));
    CHECK(lc_ini_set(t, "renderer", "vulkan", out, sizeof out));
    CHECK_STR(out, "window = 1440x1080\nfullscreen = 0\nrenderer = vulkan\nfps = 60\n");
    CHECK(lc_ini_set("window = 800x600", "renderer", "cpu", out, sizeof out)); /* added, last line without newline */
    CHECK_STR(out, "window = 800x600\nrenderer = cpu\n");
    CHECK(lc_ini_set(NULL, "renderer", "auto", out, sizeof out));
    CHECK_STR(out, "renderer = auto\n");
    CHECK(!lc_ini_set(t, "renderer", "vulkan", out, 20)); /* too small */
}

/* memory audit 2026-12-12: compilations from the available memory */
static void memory_jobs(void) {
    /* the laptop of the audit: ~2.2 GiB available, 7 threads -> 3 jobs (measured: 3 at once left 1.59 GiB) */
    CHECK(lc_jobs_for_memory(7, 2218, LC_COMPILE_JOB_MIB, LC_RAM_RESERVE_MIB) == 3);
    CHECK(lc_jobs_for_memory(7, 500, 450, 768) == 1);   /* less than the reserve: still one */
    CHECK(lc_jobs_for_memory(7, 1218, 450, 768) == 1);  /* exactly one fits */
    CHECK(lc_jobs_for_memory(7, 60000, 450, 768) == 7); /* big machine: the processor decides */
    CHECK(lc_jobs_for_memory(7, 0, 450, 768) == 7);     /* unknown memory: unchanged */
    CHECK(lc_jobs_for_memory(0, 60000, 450, 768) == 1);
    CHECK(lc_jobs_for_memory(4, 5000, 0, 768) == 4);
    CHECK(lc_memory_allows_job(0, 10, 450, 768));       /* the first job always starts */
    CHECK(!lc_memory_allows_job(1, 1217, 450, 768));
    CHECK(lc_memory_allows_job(1, 1218, 450, 768));
    CHECK(lc_memory_allows_job(3, 0, 450, 768));        /* unknown: not held back */
    CHECK(lc_ram_avail_mib() > 0);                      /* Windows / Linux: always readable */
}

int main(void) {
    display_ini();
    boot_names();
    stamps();
    settings();
    packs();
    report();
    commands();
    picker();
    memory_jobs();
    printf("launcher: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
