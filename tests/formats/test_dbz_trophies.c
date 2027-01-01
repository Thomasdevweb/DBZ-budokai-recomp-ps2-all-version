/* FR : Teste le suivi des trophées sur une mémoire fabriquée (DEC-194). */
/* The watcher is included to reach its state: the analysed programs are not
 * in the repository, so the code check is bypassed here. */
#include "dbz_budokai/dbz_trophies.c"

static int fails;
#define CHECK(x) do { if (!(x)) { ++fails; fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #x); } } while (0)

static uint8_t* ram;
static int calls;
static void put32(uint32_t a, uint32_t v) { memcpy(ram + a, &v, 4); }
static void put64(uint32_t a, uint64_t v) { memcpy(ram + a, &v, 8); }
static void plain(Ps2Ctx* c) { (void)c; ++calls; }
static void pays(Ps2Ctx* c) { ++calls; put32((uint32_t)c->gpr[4][0] + 0x1c, 0x2290c0); }
static int count(void) { int n = 0; for (int i = 0; i < MAX_TROPHIES; ++i) n += got[i].have; return n; }
static void start(int i) {
    memset(ram, 0, PS2_RAM_SIZE);
    memset(got, 0, sizeof got);
    F = &follow[i];
    ticks = 0;
    dirty = 0;
}
static void tick(Ps2Ctx* c) { for (int i = 0; i < 30; ++i) dbz_trophies_vblank(c); }

int main(int argc, char** argv) {
    static Ps2Ctx c;
    ram = calloc(1, PS2_RAM_SIZE);
    if (!ram) return 2;
    c.ram = ram;
    CHECK(dbz_trophies_install(&c, NULL) == 0); /* an unknown program is not followed */
    dbz_trophies_vblank(&c);
    orig_cmd = plain;

    for (int b = 0; b < 3; ++b) { /* Budokai 1: PAL, US, JAP */
        start(b);
        if (F->opened) put32(F->opened, 1);
        tick(&c);
        CHECK(count() == 0); /* a new game gives nothing */
        c.gpr[5][0] = 0x700000;
        put32(0x70002c, 0x700100);
        put32(F->episode, 28);
        put32(0x700104, 0x1a);
        calls = 0;
        b1_command(&c);
        CHECK(count() == 0 && calls == 1);
        put32(0x700104, 0x21);
        b1_command(&c);
        CHECK(got[T1_EP28].have && count() == 1);
        put32(F->opened, 1u << 6);
        tick(&c);
        CHECK(got[T1_EP2].have && count() == 2);
        orig_prize = plain; /* the task is still waiting */
        c.gpr[4][0] = 0x700200;
        ram[F->level] = 2;
        b1_prize(&c);
        CHECK(!got[T1_CUP3].have);
        orig_prize = pays;
        b1_prize(&c);
        CHECK(got[T1_CUP3].have && !got[T1_CUP1].have);
        ram[F->fighters + 13] = 1;
        tick(&c);
        CHECK(!got[T1_FRIEZA].have);
        ram[F->fighters + 14] = 1;
        tick(&c);
        CHECK(got[T1_FRIEZA].have && !got[T1_SATAN].have);
        put32(F->satan, 1);
        tick(&c);
        CHECK(got[T1_SATAN].have && count() == 5);
    }
    for (int b = 3; b < 5; ++b) { /* Budokai 2: PAL, JAP */
        start(b);
        ram[F->chapter] = 0xff;
        put64(F->fighters, 0x1c0006d1ull); /* the fighters of a new game */
        tick(&c);
        CHECK(count() == 0);
        ram[F->chapter] = 4;
        put32(F->cups + 4, 3);
        tick(&c);
        CHECK(got[T2_STORY1].have && got[T2_STORY4].have && !got[T2_STORY8].have && got[T2_CUP2].have && count() == 3);
        put32(F->cups, 7);
        tick(&c);
        CHECK(got[T2_CUP1].have && got[T2_CUP10].have);
        if (F->stories) { put32(F->stories, 1); tick(&c); }
        else {
            c.gpr[4][0] = 0x700200;
            put32(0x700240, 1);
            b2_end(&c);
            CHECK(!got[T2_STORY_END].have);
            put32(0x700240, 0);
            b2_end(&c);
        }
        CHECK(got[T2_STORY_END].have);
        put64(F->fighters, ~0ull);
        ram[F->mode] = 1;
        tick(&c);
        CHECK(got[T2_ALL].have && got[T2_MODE].have);
    }
    for (int b = 5; b < 8; ++b) { /* Budokai 3: PAL, JAP, Collector's */
        start(b);
        put64(F->fighters, 0xc3c05ull); /* the fighters of a new game */
        tick(&c);
        CHECK(count() == 0);
        put32(F->worlds + 8, 1u << 4); /* 34: the third word */
        tick(&c);
        CHECK(got[T3_BROLY].have && count() == 1);
        put32(F->worlds + 4, 2u << 2); /* 17 */
        ram[F->cups + 3] = 1;
        tick(&c);
        CHECK(got[T3_UUB].have && got[T3_CELL].have && count() == 3);
        ram[F->mode] = 1;
        put64(F->fighters, ~0ull);
        tick(&c);
        CHECK(got[T3_ARENA].have && got[T3_FIERCE].have && count() == 11);
    }
    /* the file: written once, read back, a damaged line ignored */
    start(5);
    snprintf(path, sizeof path, "trophies-test.txt");
    (void)remove(path);
    ram[F->cups] = 1;
    tick(&c);
    CHECK(got[T3_CUP1].have && !dirty);
    FILE* f = fopen(path, "a");
    if (f) { fputs("garbage\nunknown_id 2027-01-01T00:00:00\n", f); fclose(f); }
    char w[24];
    snprintf(w, sizeof w, "%s", got[T3_CUP1].when);
    load();
    CHECK(f && got[T3_CUP1].have && count() == 1 && !strcmp(w, got[T3_CUP1].when) && strlen(w) == 19);
    ram[F->mode] = 1;
    tick(&c); /* replaces the file */
    load();
    CHECK(count() == 2);
    (void)remove(path);

    /* same ids as the launcher's list */
    if (argc > 1) {
        static char js[65536];
        f = fopen(argv[1], "rb");
        CHECK(f);
        if (f) { js[fread(js, 1, sizeof js - 1, f)] = 0; fclose(f); }
        for (int g = 1; g <= 3; ++g)
            for (int i = 0; dbz_trophies_id(g, i); ++i) {
                char q[64];
                snprintf(q, sizeof q, "\"%s\"", dbz_trophies_id(g, i));
                if (!strstr(js, q)) { ++fails; fprintf(stderr, "not in the launcher: %s\n", q); }
            }
    }
    free(ram);
    if (!fails) printf("trophies: ok\n");
    return fails != 0;
}
