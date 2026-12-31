/* FR : Tests du programme de dessin 3D natif (DEC-153) : sommets, triangles rejetés et découpés, paquets GIF. */
/* dbz_draw3d_run on synthetic inputs: a list batch with a visible, a cut
 * and a rejected triangle; a strip batch; the starts it refuses. The game's
 * tags are the ones read from the running game (NATIVE_DRAW_3D.md). The
 * comparison with the real microprogram is in the game (PS2_NATIVE_VU=check). */
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "dbz_budokai/dbz_draw3d.h"

static int checks, failures;
static const Dbz3dProgram* prog = &dbz_draw3d_programs[DBZ3D_LIT];
#define CHECK(c) do { ++checks; if (!(c)) { ++failures; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

static uint8_t mem[16384];
static uint32_t vf[32][4];
static uint8_t out[16 * (1 + 3 * DBZ3D_BATCH_MAX + 4)];
static uint8_t got[16 * 4096];
static size_t got_n;
static size_t packets[16], packet_n;

static void emit(void* user, const uint8_t* q, size_t n) {
    (void)user;
    if (packet_n < 16) packets[packet_n++] = got_n;
    memcpy(got + 16u * got_n, q, 16u * n);
    got_n += n;
}

static void put(uint32_t q, uint32_t a, uint32_t b, uint32_t c, uint32_t d) {
    const uint32_t w[4] = {a, b, c, d};
    memcpy(mem + 16u * q, w, 16);
}
static void putf(uint32_t q, float a, float b, float c, float d) {
    const float w[4] = {a, b, c, d};
    memcpy(mem + 16u * q, w, 16);
}
static void reg(int r, float a, float b, float c, float d) {
    const float w[4] = {a, b, c, d};
    memcpy(vf[r], w, 16);
}
static uint32_t word(size_t qw, int k) {
    uint32_t w;
    memcpy(&w, got + 16u * qw + 4u * (unsigned)k, 4);
    return w;
}
static float fword(size_t qw, int k) {
    float f;
    memcpy(&f, got + 16u * qw + 4u * (unsigned)k, 4);
    return f;
}

/* screen = position (w 1), guard band x, y in [0, 2000], F back to the screen */
static void setup(void) {
    memset(mem, 0, sizeof mem);
    memset(vf, 0, sizeof vf);
    put(48, 0x8000u, 0x300dc000u, 0x412u, 0); /* triangle */
    put(49, 0x8000u, 0x300e4000u, 0x412u, 0); /* strip */
    put(50, 0x8000u, 0x300ec018u, 0x412u, 0x3f000000u); /* fan, Gouraud bit */
    putf(51, 1, 1, 1, 1);                            /* material */
    putf(54, 255, 255, 255, 255);                    /* limit */
    putf(36, 1, 0, 0, 0);
    putf(37, 0, 1, 0, 0);
    putf(38, 0, 0, 1, 0);
    putf(39, 1, 1, 0, 1.0f / 1000.0f);
    reg(1, 1, 0, 0, 0);
    reg(2, 0, 1, 0, 0);
    reg(3, 0, 0, 1, 0);
    reg(4, 0, 0, 0, 1);
    reg(8, 0, 0, 0, 1);       /* normal: w column only, so l = (0, 0, 0, 1) */
    reg(12, 100, 110, 120, 1); /* ambient */
    reg(13, 1, 0, 0, 0);
    reg(14, 0, 1, 0, 0);
    reg(15, 0, 0, 1, 0);
    reg(16, -1000, -1000, 0, 1000);
    got_n = packet_n = 0;
}

static void vertex(uint32_t top, int i, float x, float y, float z) {
    putf(top + 1u + 3u * (uint32_t)i, x, y, z, 1);
    putf(top + 2u + 3u * (uint32_t)i, 0, 0, 1, 1);
    putf(top + 3u + 3u * (uint32_t)i, 0.5f, 0.25f, 1, 0);
}

static void list_batch(void) {
    setup();
    const uint32_t top = 200;
    put(top, 0, 9, 0, 0);
    vertex(top, 0, 100, 100, 10); /* inside */
    vertex(top, 1, 200, 100, 10);
    vertex(top, 2, 100, 200, 10);
    vertex(top, 3, 1900, 100, 10); /* one vertex past x = 2000: cut */
    vertex(top, 4, 2100, 100, 10);
    vertex(top, 5, 1900, 300, 10);
    vertex(top, 6, 2100, 100, 10); /* all past x = 2000: not drawn */
    vertex(top, 7, 2200, 100, 10);
    vertex(top, 8, 2100, 300, 10);
    Dbz3dRunState st = {0, 0};
    const int r = dbz_draw3d_run(prog, mem, top, 0x40, (const uint32_t(*)[4])vf, &st, emit, NULL, out, sizeof out / 16);
    CHECK(r == 1);
    CHECK(st.tpc == 0x298u && st.vi13 == 3);
    /* PRIM reset, the fan (tag, 4 vertices, tag 72 and its 3 NOPs), the batch */
    CHECK(packet_n == 3);
    CHECK(packets[1] == 1 && packets[2] == 1 + 1 + 12 + 4);
    CHECK(got_n == 18 + 1 + 27);
    CHECK(word(0, 0) == 0x8000u && word(0, 1) == 0x300dc000u);
    CHECK(word(1, 0) == 4u && word(1, 1) == 0x300ec018u);
    const float fan_x[4] = {1900, 2000, 2000, 1900}, fan_y[4] = {100, 100, 200, 300};
    for (int i = 0; i < 4; ++i) {
        CHECK((int32_t)word(2 + 3u * (size_t)i + 2, 0) == (int32_t)(fan_x[i] * 16.0f));
        CHECK((int32_t)word(2 + 3u * (size_t)i + 2, 1) == (int32_t)(fan_y[i] * 16.0f));
        CHECK(word(2 + 3u * (size_t)i + 1, 0) == 100u && word(2 + 3u * (size_t)i + 1, 3) == 1u);
    }
    CHECK(word(14, 0) == 0x8001u && word(14, 2) == 0xfffu);
    CHECK(mem[16u * 155u] == 4u); /* the fan's count, where the program builds it */
    const size_t b = 18;
    CHECK(word(b, 0) == (9u | 0x8000u) && word(b, 1) == 0x300dc000u && word(b, 2) == 0x412u);
    CHECK(word(b + 3, 0) == 1600u && word(b + 3, 1) == 1600u && word(b + 3, 2) == 160u);
    CHECK(fabsf(fword(b + 1, 0) - 0.5f) < 1e-7f && fabsf(fword(b + 1, 1) - 0.25f) < 1e-7f);
    CHECK(word(b + 2, 0) == 100u && word(b + 2, 1) == 110u && word(b + 2, 2) == 120u && word(b + 2, 3) == 1u);
    for (int i = 0; i < 9; ++i) CHECK(((word(b + 3 + 3u * (size_t)i, 3) & 0x8000u) != 0) == (i == 5 || i == 8));
    /* the entry's stores */
    CHECK(!memcmp(mem + 16u * 73u, mem + 16u * 51u, 16) && !memcmp(mem + 16u * 66u, mem + 16u * 54u, 16));
    CHECK(!memcmp(mem + 16u * 74u, mem + 16u * 48u, 16));
}

static void strip_batch(void) {
    setup();
    const uint32_t top = 300;
    put(top, 1, 4, 0, 0);
    vertex(top, 0, 100, 100, 10);
    vertex(top, 1, 200, 100, 10);
    vertex(top, 2, 100, 200, 10);
    vertex(top, 3, 200, 200, 10);
    Dbz3dRunState st = {0, 0};
    CHECK(dbz_draw3d_run(prog, mem, top, 0x40, (const uint32_t(*)[4])vf, &st, emit, NULL, out, sizeof out / 16) == 1);
    CHECK(st.tpc == 0x510u);
    CHECK(packet_n == 1 && got_n == 1 + 12 + 4);
    CHECK(word(0, 0) == 4u && word(0, 1) == 0x300e4000u);
    CHECK(word(13, 0) == 0x8001u && word(13, 1) == 0x300dc000u && word(13, 2) == 0xfffu);
    for (int i = 0; i < 4; ++i) CHECK((word(3 + 3u * (size_t)i, 3) & 0x8000u) == 0);
    /* an MSCNT continuation keeps the strip */
    got_n = packet_n = 0;
    CHECK(dbz_draw3d_run(prog, mem, top, 0x510, (const uint32_t(*)[4])vf, &st, emit, NULL, out, sizeof out / 16) == 1);
    CHECK(word(0, 1) == 0x300e4000u && st.tpc == 0x510u);
}

/* DEC-182: fog from the depth, kept on a vertex whose triangle is not drawn;
 * colours of the vertices instead of lights */
static void fog_batch(int which) {
    setup();
    prog = &dbz_draw3d_programs[which];
    const uint32_t top = 200;
    putf(52, 255, 10, 100, 2); /* most, least, factor, end */
    put(top, 0, 3, 0, 0);
    vertex(top, 0, 100, 100, 10);
    vertex(top, 1, 2100, 100, 10); /* past x = 2000: cut */
    vertex(top, 2, 100, 200, 10);
    for (uint32_t i = 0; i < 3; ++i) putf(top + 2u + 3u * i, 0.5f, 0.25f, 1, 2);
    if (which == DBZ3D_COLOUR_FOG) putf(51, 100, 100, 100, 32);
    Dbz3dRunState st = {0, 0};
    CHECK(dbz_draw3d_run(prog, mem, top, 0x40, (const uint32_t(*)[4])vf, &st, emit, NULL, out, sizeof out / 16) == 1);
    CHECK(st.tpc == prog->list_pc);
    CHECK(packet_n == 3);
    const size_t b = packets[2];
    CHECK(word(b + 3, 3) == 100u * 16u); /* w 1: (2 - 1) * 100 */
    CHECK(word(b + 9, 3) == (100u * 16u | 0x8000u));
    CHECK(word(2 + 2, 3) == 100u * 16u); /* the cut piece too: w back to 1 */
    CHECK(!memcmp(mem + 16u * 70u, mem + 16u * 52u, 16));
    if (which == DBZ3D_COLOUR_FOG) {
        CHECK(word(b + 2, 0) == 50u && word(b + 2, 1) == 25u && word(b + 2, 2) == 100u && word(b + 2, 3) == 64u);
        CHECK(mem[16u * 66u + 3] == 0); /* no colour limit in this one */
    }
    /* limits of the fog: far behind the end, and before it */
    putf(52, 80, 10, 100, 2);
    got_n = packet_n = 0;
    dbz_draw3d_run(prog, mem, top, 0x40, (const uint32_t(*)[4])vf, &st, emit, NULL, out, sizeof out / 16);
    CHECK(word(packets[2] + 3, 3) == 80u * 16u);
    putf(52, 80, 10, 100, 0);
    got_n = packet_n = 0;
    dbz_draw3d_run(prog, mem, top, 0x40, (const uint32_t(*)[4])vf, &st, emit, NULL, out, sizeof out / 16);
    CHECK(word(packets[2] + 3, 3) == 10u * 16u);
    /* another program's continuation is refused */
    CHECK(dbz_draw3d_run(prog, mem, top, 0x298, (const uint32_t(*)[4])vf, &st, emit, NULL, out, sizeof out / 16) == 0);
    prog = &dbz_draw3d_programs[DBZ3D_LIT];
}

static void refused(void) {
    setup();
    Dbz3dRunState st = {0x123, 7};
    put(200, 0, 3, 0, 0);
    CHECK(dbz_draw3d_run(prog, mem, 200, 0x0, (const uint32_t(*)[4])vf, &st, emit, NULL, out, sizeof out / 16) == 0); /* setup */
    put(200, 0, 0, 0, 0);
    CHECK(dbz_draw3d_run(prog, mem, 200, 0x40, (const uint32_t(*)[4])vf, &st, emit, NULL, out, sizeof out / 16) == 0); /* empty */
    put(200, 0, DBZ3D_BATCH_MAX + 1, 0, 0);
    CHECK(dbz_draw3d_run(prog, mem, 200, 0x40, (const uint32_t(*)[4])vf, &st, emit, NULL, out, sizeof out / 16) == 0); /* too long */
    put(200, 0, 3, 0, 0);
    put(48, 0x8000u, 0x300dc000u, 0x421u, 0); /* other registers */
    CHECK(dbz_draw3d_run(prog, mem, 200, 0x40, (const uint32_t(*)[4])vf, &st, emit, NULL, out, sizeof out / 16) == 0);
    CHECK(got_n == 0 && st.tpc == 0x123u && st.vi13 == 7);
    CHECK(mem[16u * 73u] == 0); /* nothing stored */
}

int main(void) {
    {   /* DEC-181: only the analysed code is taken for the model program */
        static uint8_t code[4808];
        CHECK(dbz_draw3d_find(NULL, 4808) == -1);
        CHECK(dbz_draw3d_find(code, 4808) == -1);
        CHECK(dbz_draw3d_find(code, 4800) == -1);
    }
    list_batch();
    strip_batch();
    fog_batch(DBZ3D_LIT_FOG);
    fog_batch(DBZ3D_COLOUR_FOG);
    refused();
    printf("dbz draw3d: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
