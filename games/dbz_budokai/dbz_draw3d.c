/* FR : Calcul natif des sommets du programme de dessin 3D du jeu (lumières, perspective), et contrôle contre le microprogramme d'origine. */
/* See dbz_draw3d.h. What vu1_002c8064 computes (read from its code, see
 * docs/technical/NATIVE_DRAW_3D.md):
 *
 *   setup (MSCAL 0, at 0x1128): screen = M8..11 * M0..3 (kept in 44..47),
 *     normal = M4..7 * M0..3 (columns x, y, z; w column (0,0,0,1)),
 *     light = M16..19 with w lanes 0, 0, 0, 1.
 *   per batch (MSCAL 8 / MSCNT), quadword 0: x bit 0 = strip, y = count;
 *   vertex i: position 1+3i, normal 2+3i, texture coordinates 3+3i:
 *     c    = screen * p              q = 1 / c.w
 *     l    = max(normal * n, 0)      colour = min(M73 * (light * l), M66)
 *     out  = ST (uv * q), RGBA (truncated), XYZ (c * q * 16, truncated)
 *   to the GIF packet at top + 0xcd: tag, then ST, RGBAQ, XYZ2 per vertex.
 *   Triangles crossing the guard band are cut by the program into extra
 *   packets (ADC set on the original): the GPU does that cut itself. */
#include "dbz_draw3d.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void qw(const uint8_t* mem, uint32_t q, float out[4]) { memcpy(out, mem + 16u * (q & 0x3ffu), 16); }

/* columns c[0..3] applied to v, in the program's order (ACC = c0 x; += c1 y; ...) */
static void apply(const float c[4][4], const float v[4], float out[4]) {
    for (int k = 0; k < 4; ++k) out[k] = ((c[0][k] * v[0] + c[1][k] * v[1]) + c[2][k] * v[2]) + c[3][k] * v[3];
}

void dbz_draw3d_object(const uint8_t* mem, Dbz3dObject* o) {
    float a[4][4], d[4][4];
    for (int i = 0; i < 4; ++i) {
        qw(mem, 44u + (uint32_t)i, o->screen[i]);
        qw(mem, (uint32_t)i, a[i]);
        qw(mem, 4u + (uint32_t)i, d[i]);
        qw(mem, 16u + (uint32_t)i, o->light[i]);
    }
    for (int i = 0; i < 3; ++i) apply((const float(*)[4])d, a[i], o->normal[i]);
    o->normal[3][0] = o->normal[3][1] = o->normal[3][2] = 0.0f;
    o->normal[3][3] = 1.0f;
    o->light[0][3] = o->light[1][3] = o->light[2][3] = 0.0f;
    o->light[3][3] = 1.0f;
    qw(mem, 73u, o->material);
    qw(mem, 66u, o->limit);
}

/* float -> int32 truncated toward zero, saturated (FTOI0 / FTOI4) */
static int32_t ftoi(float f) {
    if (!(f == f)) return 0;
    if (f >= 2147483520.0f) return INT32_MAX;
    if (f <= -2147483648.0f) return INT32_MIN;
    return (int32_t)f;
}

int dbz_draw3d_batch(const uint8_t* mem, uint32_t top, const Dbz3dObject* o, Dbz3dVertex* out, int max, int* topology) {
    uint32_t head[4];
    memcpy(head, mem + 16u * (top & 0x3ffu), 16);
    const int n = (int)(head[1] & 0xffffu);
    if (n <= 0 || 1 + 3 * n > 0x3ff) return 0;
    if (topology) *topology = (head[0] & 1u) ? DBZ3D_STRIP : DBZ3D_LIST;
    for (int i = 0; i < n && i < max; ++i) {
        float p[4], nn[4], uv[4], c[4], l[4], col[4];
        qw(mem, top + 1u + 3u * (uint32_t)i, p);
        qw(mem, top + 2u + 3u * (uint32_t)i, nn);
        qw(mem, top + 3u + 3u * (uint32_t)i, uv);
        apply(o->screen, p, c);
        const float q = 1.0f / c[3];
        apply(o->normal, nn, l);
        for (int k = 0; k < 4; ++k) l[k] = l[k] > 0.0f ? l[k] : 0.0f;
        apply(o->light, l, col);
        Dbz3dVertex* v = &out[i];
        uint8_t* rgba = &v->r;
        for (int k = 0; k < 4; ++k) {
            float x = o->material[k] * col[k];
            if (x > o->limit[k]) x = o->limit[k];
            const int32_t iv = ftoi(x);
            rgba[k] = (uint8_t)iv; /* the GS keeps the low 8 bits of each packed colour word */
        }
        v->s = uv[0] * q;
        v->t = uv[1] * q;
        v->q = uv[2] * q;
        v->x = ftoi(c[0] * q * 16.0f);
        v->y = ftoi(c[1] * q * 16.0f);
        v->z = ftoi(c[2] * q * 16.0f);
        v->w = c[3];
    }
    return n;
}

/* ---- comparison with the microprogram (diagnostics) ---------------------- */
static struct {
    uint64_t batches, vertices, behind, guard, exact, xy1, xy_far, z_far, rgba1, rgba_far, st_far, skipped;
    int32_t worst_xy, worst_z, worst_rgba;
    float worst_st;
} chk;

static int32_t iabs32(int32_t a) { return a < 0 ? -a : a; }

void dbz_draw3d_check(const uint8_t* mem, uint32_t top, uint32_t pc) {
    if (pc == 0) return; /* setup only */
    Dbz3dObject o;
    Dbz3dVertex v[0x160];
    int topo = 0;
    dbz_draw3d_object(mem, &o);
    const int n = dbz_draw3d_batch(mem, top, &o, v, 0x150, &topo);
    if (n <= 0 || n > 0x150) { ++chk.skipped; return; }
    ++chk.batches;
    const uint32_t gif = top + 0xcdu;
    for (int i = 0; i < n; ++i) {
        uint32_t st[4], rgba[4], xyz[4];
        memcpy(st, mem + 16u * ((gif + 1u + 3u * (uint32_t)i) & 0x3ffu), 16);
        memcpy(rgba, mem + 16u * ((gif + 2u + 3u * (uint32_t)i) & 0x3ffu), 16);
        memcpy(xyz, mem + 16u * ((gif + 3u + 3u * (uint32_t)i) & 0x3ffu), 16);
        ++chk.vertices;
        /* behind the eye, or past the GS coordinate range (the program cuts
         * those triangles itself; the GPU clips them): not compared */
        if (!(v[i].w > 1e-6f)) { ++chk.behind; continue; }
        if (v[i].x < 0 || v[i].x > 0xffff || v[i].y < 0 || v[i].y > 0xffff) { ++chk.guard; continue; }
        const int32_t dx = iabs32((int32_t)xyz[0] - v[i].x), dy = iabs32((int32_t)xyz[1] - v[i].y), dz = iabs32((int32_t)xyz[2] - v[i].z);
        const int32_t dxy = dx > dy ? dx : dy;
        int32_t dc = 0;
        const uint8_t* mine = &v[i].r;
        for (int k = 0; k < 4; ++k) {
            const int32_t d = iabs32((int32_t)(rgba[k] & 0xffu) - mine[k]);
            if (d > dc) dc = d;
        }
        float fs, ft, fq, ds;
        memcpy(&fs, &st[0], 4);
        memcpy(&ft, &st[1], 4);
        memcpy(&fq, &st[2], 4);
        ds = fabsf(fs - v[i].s);
        if (fabsf(ft - v[i].t) > ds) ds = fabsf(ft - v[i].t);
        const float rel = fabsf(fq - v[i].q) / (fabsf(fq) > 1e-30f ? fabsf(fq) : 1e-30f);
        if (rel > ds) ds = rel;
        if (dxy == 0 && dz == 0 && dc == 0 && ds == 0.0f) ++chk.exact;
        if (dxy == 1) ++chk.xy1;
        if (dxy > 1) ++chk.xy_far;
        if (dz > 16) ++chk.z_far;
        if (dc == 1) ++chk.rgba1;
        if (dc > 1) ++chk.rgba_far;
        if (ds > 1e-5f) ++chk.st_far;
        if (dxy > chk.worst_xy) chk.worst_xy = dxy;
        if (dz > chk.worst_z) chk.worst_z = dz;
        if (dc > chk.worst_rgba) chk.worst_rgba = dc;
        if (ds > chk.worst_st) chk.worst_st = ds;
    }
    if (chk.batches % 20000u == 0u)
        fprintf(stderr,
                "draw3d check: batches=%llu vertices=%llu behind=%llu outside=%llu exact=%llu xy_off1=%llu xy_far=%llu (worst %d/16 px) z_far=%llu (worst %d) "
                "rgba_off1=%llu rgba_far=%llu (worst %d) st_far=%llu (worst %.3g) skipped=%llu\n",
                (unsigned long long)chk.batches, (unsigned long long)chk.vertices, (unsigned long long)chk.behind,
                (unsigned long long)chk.guard, (unsigned long long)chk.exact,
                (unsigned long long)chk.xy1, (unsigned long long)chk.xy_far, chk.worst_xy, (unsigned long long)chk.z_far, chk.worst_z,
                (unsigned long long)chk.rgba1, (unsigned long long)chk.rgba_far, chk.worst_rgba, (unsigned long long)chk.st_far,
                (double)chk.worst_st, (unsigned long long)chk.skipped);
}

/* ---- the whole program, natively (DEC-153) -------------------------------
 * Everything vu1_002c8064 does for one batch (entry 0x40 = MSCAL 8, or the
 * MSCNT continuations 0x298 = triangle list, 0x510 = strip), read from its
 * code (docs/technical/NATIVE_DRAW_3D.md §4 quinquies; a run ends one pair after
 * the E bit, so MSCNT continues there):
 *   - each vertex as dbz_draw3d_batch, plus its guard-band clip coordinates
 *     g = clip * p (vf13..16 = E*A);
 *   - a triangle (every third vertex of a list, every vertex from the third
 *     of a strip) with a vertex outside the guard band (|g.xyz| > |g.w|):
 *     all three outside one plane -> not drawn (ADC on its last vertex);
 *     else cut against the six planes (z-, z+, x-, x+, y-, y+) in g space,
 *     colour and texture coordinates interpolated linearly, sent as a fan
 *     (tag 155) after a PRIM reset (tag 74), and ADC on its last vertex;
 *   - the batch packet at the end: tag 74 (list: NLOOP | EOP; strip: NLOOP,
 *     then tag 72 with EOP and three NOPs).
 * Nothing is drawn here: the packets go to the GS like the program's. */

static int32_t gs_word(float f) { return ftoi(f); }

typedef struct PolyV {
    float g[4], col[4], uv[4];
} PolyV;

static unsigned guard_flags(const float g[4]) {
    const float w = fabsf(g[3]);
    unsigned f = 0;
    if (g[0] > w) f |= 1u;
    if (g[0] < -w) f |= 2u;
    if (g[1] > w) f |= 4u;
    if (g[1] < -w) f |= 8u;
    if (g[2] > w) f |= 16u;
    if (g[2] < -w) f |= 32u;
    return f;
}

/* edge a -> b cut by the plane (component k) = sign * w, as the program
 * (0xc98): t = |da / (db - da)|, values a + (b - a) * t */
static void cut(const PolyV* a, const PolyV* b, float sign, int k, PolyV* o) {
    const float da = a->g[k] - a->g[3] * sign, db = b->g[k] - b->g[3] * sign;
    const float den = db - da;
    float t = den != 0.0f ? fabsf(da / den) : 0.0f;
    if (!(t == t)) t = 0.0f;
    for (int i = 0; i < 4; ++i) {
        o->g[i] = (b->g[i] - a->g[i]) * t + a->g[i];
        o->col[i] = (b->col[i] - a->col[i]) * t + a->col[i];
        o->uv[i] = (b->uv[i] - a->uv[i]) * t + a->uv[i];
    }
}

enum { POLY_MAX = 16 };
/* diagnostics: vertices of the last batch inside the guard band (the comparison
 * tells visible differences from those of vertices never drawn) */
static uint8_t last_inside[DBZ3D_BATCH_MAX];

/* the triangle in p[0..2] cut by the six planes; returns the vertex count */
static int clip_poly(PolyV* p) {
    static const struct { unsigned bit; float sign; int k; } plane[6] = {
        {32u, -1.0f, 2}, {16u, 1.0f, 2}, {2u, -1.0f, 0}, {1u, 1.0f, 0}, {8u, -1.0f, 1}, {4u, 1.0f, 1}};
    PolyV tmp[POLY_MAX];
    PolyV* in = p;
    PolyV* out = tmp;
    int n = 3;
    for (int k = 0; k < 6; ++k) {
        int m = 0;
        for (int e = 0; e < n && m <= POLY_MAX - 2; ++e) {
            const PolyV* a = &in[e];
            const PolyV* b = &in[(e + 1) % n];
            const unsigned fa = guard_flags(a->g) & plane[k].bit, fb = guard_flags(b->g) & plane[k].bit;
            if (!fa) out[m++] = *a;
            if ((fa != 0) != (fb != 0)) cut(a, b, plane[k].sign, plane[k].k, &out[m++]);
        }
        n = m;
        PolyV* t = in;
        in = out;
        out = t;
        if (!n) return 0;
    }
    if (in != p) memcpy(p, in, (size_t)n * sizeof *p);
    return n;
}

static void put_qw(uint8_t* q, uint32_t a, uint32_t b, uint32_t c, uint32_t d) {
    const uint32_t w[4] = {a, b, c, d};
    memcpy(q, w, 16);
}
static uint32_t fbits(float f) {
    uint32_t u;
    memcpy(&u, &f, 4);
    return u;
}

/* tag fields: NLOOP / EOP in word 0, PRE / PRIM / FLG / NREG in word 1, REGS */
static int tag_nreg(const uint32_t t[4]) {
    const uint32_t n = t[1] >> 28;
    return n ? (int)n : 16;
}
static int tag_is_vertices(const uint32_t t[4]) { /* PACKED, ST RGBAQ XYZ2 */
    return ((t[1] >> 26) & 3u) == 0 && tag_nreg(t) == 3 && (t[2] & 0xfffu) == 0x412u;
}

/* last word of a vertex: the fog coefficient in bits 4..11 (XYZF2) */
static uint32_t fog_word(const float* fog, float w, float q) {
    if (!fog) return (uint32_t)gs_word(w * q * 16.0f);
    float x = (fog[3] - w) * fog[2];
    x = x < fog[0] ? x : fog[0];
    x = x > fog[1] ? x : fog[1];
    return (uint32_t)gs_word(x * 16.0f);
}

static void emit_fan(const PolyV* p, int n, const float f[4][4], const float* fog, const uint32_t t74[4], const uint32_t t155[4],
                     const uint32_t t72[4], Dbz3dEmit emit, void* user) {
    uint8_t buf[16 * (2 + 3 * POLY_MAX + 4)];
    put_qw(buf, t74[0], t74[1], t74[2], t74[3]);
    emit(user, buf, 1); /* PRIM back to the batch's type (resets the vertex queue) */
    uint8_t* q = buf;
    put_qw(q, (uint32_t)n & 0xffffu, t155[1], t155[2], t155[3]);
    q += 16;
    for (int i = 0; i < n; ++i, q += 48) {
        float c[4];
        apply(f, p[i].g, c);
        const float qq = 1.0f / c[3];
        put_qw(q, fbits(p[i].uv[0] * qq), fbits(p[i].uv[1] * qq), fbits(p[i].uv[2] * qq), 0);
        put_qw(q + 16, (uint32_t)gs_word(p[i].col[0]), (uint32_t)gs_word(p[i].col[1]), (uint32_t)gs_word(p[i].col[2]),
               (uint32_t)gs_word(p[i].col[3]));
        put_qw(q + 32, (uint32_t)gs_word(c[0] * qq * 16.0f), (uint32_t)gs_word(c[1] * qq * 16.0f),
               (uint32_t)gs_word(c[2] * qq * 16.0f), fog_word(fog, c[3], qq));
    }
    put_qw(q, t72[0], t72[1], t72[2], t72[3]);
    memset(q + 16, 0, 48); /* the three NOP registers of tag 72 */
    q += 64;
    emit(user, buf, (size_t)(q - buf) / 16u);
}

/* DEC-182, read from the code of each (NATIVE_DRAW_3D.md, chapter 4 sexies) */
const Dbz3dProgram dbz_draw3d_programs[DBZ3D_PROGRAMS] = {
    {"lights", 4808u, UINT64_C(0xd45e3205854d043a), 0x298u, 0x510u, 1, 0},
    {"lights and fog", 4872u, UINT64_C(0x162fc2fea8324829), 0x2b8u, 0x540u, 1, 1},
    {"vertex colours and fog", 4752u, UINT64_C(0xa01fb4c780c1321c), 0x270u, 0x4c8u, 0, 1},
};

int dbz_draw3d_find(const uint8_t* code, uint32_t size) {
    if (!code) return -1;
    for (int p = 0; p < DBZ3D_PROGRAMS; ++p) {
        if (dbz_draw3d_programs[p].size != size) continue;
        uint64_t h = UINT64_C(14695981039346656037);
        for (uint32_t i = 0; i < size; ++i) h = (h ^ code[i]) * UINT64_C(1099511628211);
        if (h == dbz_draw3d_programs[p].fnv) return p;
    }
    return -1;
}

int dbz_draw3d_run(const Dbz3dProgram* prog, uint8_t* mem, uint32_t top, uint32_t pc, const uint32_t vf[32][4], Dbz3dRunState* st, Dbz3dEmit emit,
                   void* user, uint8_t* out, size_t out_qw) {
    if (pc != 0x40u && pc != prog->list_pc && pc != prog->strip_pc) return 0;
    uint32_t head[4];
    memcpy(head, mem + 16u * (top & 0x3ffu), 16);
    const int n = (int)(head[1] & 0xffffu);
    if (n <= 0 || n > DBZ3D_BATCH_MAX || out_qw < (size_t)(1 + 3 * n + 4)) return 0;
    const int strip = pc == 0x40u ? (int)(head[0] & 1u) : pc == prog->strip_pc;
    uint32_t t74[4], t72[4], t155[4], t48[4];
    memcpy(t48, mem + 16u * 48u, 16);
    if (pc == 0x40u) {
        memcpy(t74, mem + 16u * (strip ? 49u : 48u), 16);
        memcpy(t72, t48, 16);
        t72[0] = 0x8001u;
        t72[2] = 0xfffu;
        memcpy(t155, mem + 16u * 50u, 16);
    } else {
        memcpy(t74, mem + 16u * 74u, 16);
        memcpy(t72, mem + 16u * 72u, 16);
        memcpy(t155, mem + 16u * 155u, 16);
    }
    /* what the native packets assume of the game's tags, else the program runs */
    if (!tag_is_vertices(t74) || !tag_is_vertices(t155) || (t74[0] & 0xffffu) != 0x8000u || tag_nreg(t72) != 3 ||
        (t72[2] & 0xfffu) != 0xfffu || ((t72[1] >> 26) & 3u) != 0 || (t72[0] & 0xffffu) != 0x8001u)
        return 0;
    if (pc == 0x40u) { /* the entry's own stores (0x40..0xc0, 0x3a0 / 0x108) */
        memcpy(mem + 16u * 73u, mem + 16u * 51u, 16);
        if (prog->lit) memcpy(mem + 16u * 66u, mem + 16u * 54u, 16);
        if (prog->fog) memcpy(mem + 16u * 70u, mem + 16u * 52u, 16);
        memcpy(mem + 16u * 72u, t72, 16);
        memcpy(mem + 16u * 155u, t155, 16);
        memcpy(mem + 16u * 74u, t74, 16);
        st->vi13 = 3;
    }
    float screen[4][4], normal[4][4], light[4][4], clipm[4][4], f[4][4], material[4], limit[4], fogc[4];
    for (int i = 0; i < 4; ++i) {
        memcpy(screen[i], vf[1 + i], 16);
        memcpy(normal[i], vf[5 + i], 16);
        memcpy(light[i], vf[9 + i], 16);
        memcpy(clipm[i], vf[13 + i], 16);
        qw(mem, 36u + (uint32_t)i, f[i]);
    }
    qw(mem, 73u, material);
    qw(mem, 66u, limit);
    qw(mem, 70u, fogc);
    const float* const fog = prog->fog ? fogc : NULL;
    const int gouraud = (t155[1] & 8u) != 0;
    uint8_t* q = out;
    put_qw(q, strip ? (uint32_t)n & 0xffffu : ((uint32_t)n + 0x8000u) & 0xffffu, t74[1], t74[2], t74[3]);
    q += 16;
    PolyV tri[3]; /* the last three vertices: g, colour, texture coordinates */
    int vi5 = -2, vi6 = -2, vi13 = strip ? 0 : st->vi13;
    for (int i = 0; i < n; ++i, q += 48) {
        float p[4], nn[4], uv[4], c[4], g[4]; /* nn: normal, or colour */
        const uint32_t base = top + 1u + 3u * (uint32_t)i;
        qw(mem, base, p);
        qw(mem, base + 1u, nn);
        qw(mem, base + 2u, uv);
        apply((const float(*)[4])screen, p, c);
        apply((const float(*)[4])clipm, p, g);
        const float qq = 1.0f / c[3];
        int32_t rgba[4];
        if (prog->lit) {
            float l[4], col[4];
            apply((const float(*)[4])normal, nn, l);
            for (int k = 0; k < 4; ++k) l[k] = l[k] > 0.0f ? l[k] : 0.0f;
            apply((const float(*)[4])light, l, col);
            for (int k = 0; k < 4; ++k) {
                float x = material[k] * col[k];
                if (x > limit[k]) x = limit[k];
                rgba[k] = gs_word(x);
            }
        } else {
            for (int k = 0; k < 4; ++k) rgba[k] = gs_word(nn[k] * material[k]);
        }
        put_qw(q, fbits(uv[0] * qq), fbits(uv[1] * qq), fbits(uv[2] * qq), 0);
        put_qw(q + 16, (uint32_t)rgba[0], (uint32_t)rgba[1], (uint32_t)rgba[2], (uint32_t)rgba[3]);
        put_qw(q + 32, (uint32_t)gs_word(c[0] * qq * 16.0f), (uint32_t)gs_word(c[1] * qq * 16.0f),
               (uint32_t)gs_word(c[2] * qq * 16.0f), fog_word(fog, c[3], qq));
        tri[0] = tri[1];
        tri[1] = tri[2];
        memcpy(tri[2].g, g, 16);
        memcpy(tri[2].uv, uv, 16);
        for (int k = 0; k < 4; ++k) tri[2].col[k] = (float)rgba[k];
        /* the program's window of the last three "outside" results */
        const int out_now = guard_flags(g) != 0;
        last_inside[i] = (uint8_t)!out_now;
        const int vi4 = vi5 + vi6 + out_now;
        vi5 = vi6;
        vi6 = out_now;
        int test = vi4 > 0;
        if (!strip) {
            if (--vi13 != 0) test = 0;
            else vi13 = 3;
        }
        if (!test) continue;
        if (!(guard_flags(tri[0].g) & guard_flags(tri[1].g) & guard_flags(tri[2].g))) {
            PolyV poly[POLY_MAX];
            memcpy(poly, tri, sizeof tri);
            if (!gouraud)
                for (int k = 0; k < 2; ++k) memcpy(poly[k].col, tri[2].col, 16);
            const int m = clip_poly(poly);
            if (m) {
                emit_fan(poly, m, (const float(*)[4])f, fog, t74, t155, t72, emit, user);
                const uint32_t nl = (uint32_t)m;
                memcpy(mem + 16u * 155u, &nl, 4); /* the program builds the fan's tag there */
            }
        }
        uint32_t w3 = 0; /* ADC: this triangle is not drawn from the batch */
        if (fog) memcpy(&w3, q + 44, 4); /* the fog stays: the next triangles use this vertex */
        w3 = ((w3 & 0xffffu) + 0x8000u) & 0xffffu;
        memcpy(q + 44, &w3, 4);
    }
    if (strip) {
        put_qw(q, t72[0], t72[1], t72[2], t72[3]);
        memset(q + 16, 0, 48);
        q += 64;
    }
    if (!strip) st->vi13 = (uint16_t)vi13;
    st->tpc = strip ? prog->strip_pc : prog->list_pc;
    emit(user, out, (size_t)(q - out) / 16u);
    return 1;
}

/* ---- native run compared with the program's packets (diagnostics) -------- */
typedef struct CmpPart { /* [0]: batch packets, [1]: cut fans */
    uint64_t qw, xy[3], z_far, rgba[3], fog[3], st_far, adc_diff, outside, xy_far_in, z_far_in, st_far_in;
    int32_t worst_xy, worst_xy_in, worst_rgba;
    double worst_z, worst_st, worst_z_in;
} CmpPart;
typedef struct Cmp {
    uint64_t runs, same_shape, shape_diff, fan_runs;
    CmpPart part[2];
    int printed;
} Cmp;
static Cmp cmps[DBZ3D_PROGRAMS];

static void cmp_vertex_reg(CmpPart* c, uint32_t reg, const uint32_t a[4], const uint32_t b[4], int inside) {
    ++c->qw;
    if (!inside && reg == 4u) ++c->outside;
    if (reg == 2u) { /* ST: s, t, q */
        for (int k = 0; k < 3; ++k) {
            float x, y;
            memcpy(&x, &a[k], 4);
            memcpy(&y, &b[k], 4);
            const double d = fabs((double)x - (double)y) / (fabs((double)x) > 1e-20 ? fabs((double)x) : 1e-20);
            if (d > 1e-4) { ++c->st_far; c->st_far_in += (uint64_t)(inside && k == 0); }
            if (d > c->worst_st) c->worst_st = d;
        }
    } else if (reg == 1u) { /* RGBAQ packed: four colour words */
        int32_t w = 0;
        for (int k = 0; k < 4; ++k) {
            const int32_t d = iabs32((int32_t)(a[k] & 0xffu) - (int32_t)(b[k] & 0xffu));
            if (d > w) w = d;
        }
        ++c->rgba[w == 0 ? 0 : w == 1 ? 1 : 2];
        if (w > c->worst_rgba) c->worst_rgba = w;
    } else if (reg == 4u || reg == 5u) { /* XYZ2 / XYZF2: x, y 12.4 (16 bits kept: wraps); z; ADC */
        const int32_t dx = iabs32((int32_t)(int16_t)(uint16_t)(a[0] - b[0]));
        const int32_t dy = iabs32((int32_t)(int16_t)(uint16_t)(a[1] - b[1]));
        const int32_t w = dx > dy ? dx : dy;
        ++c->xy[w == 0 ? 0 : w <= 2 ? 1 : 2];
        c->xy_far_in += (uint64_t)(w > 2 && inside);
        if (w > c->worst_xy) c->worst_xy = w;
        if (inside && w > c->worst_xy_in) c->worst_xy_in = w;
        const double dz = fabs((double)a[2] - (double)b[2]) / ((double)a[2] > 1.0 ? (double)a[2] : 1.0);
        if (dz > 1e-5) { ++c->z_far; c->z_far_in += (uint64_t)inside; }
        if (inside && dz > c->worst_z_in) c->worst_z_in = dz;
        if (dz > c->worst_z) c->worst_z = dz;
        if ((a[3] ^ b[3]) & 0x8000u) ++c->adc_diff;
        const int32_t df = iabs32((int32_t)((a[3] >> 4) & 0xffu) - (int32_t)((b[3] >> 4) & 0xffu));
        ++c->fog[df == 0 ? 0 : df == 1 ? 1 : 2];
    }
}

void dbz_draw3d_compare(int program, const uint8_t* prog, size_t np, const uint8_t* nat, size_t nn) {
    Cmp* const cm = &cmps[program];
    ++cm->runs;
    size_t i = 0, j = 0;
    int fans = 0;
    while (i < np && j < nn) {
        uint32_t ta[4], tb[4];
        memcpy(ta, prog + 16u * i, 16);
        memcpy(tb, nat + 16u * j, 16);
        if (ta[0] != tb[0] || ta[1] != tb[1] || ta[2] != tb[2]) break;
        const int fan = ((ta[1] >> 15) & 7u) == 5u;
        fans |= fan;
        const uint32_t nloop = ta[0] & 0x7fffu, nreg = (ta[1] >> 28) ? (ta[1] >> 28) : 16u;
        const uint64_t regs = (uint64_t)ta[2] | (uint64_t)ta[3] << 32;
        ++i;
        ++j;
        for (uint32_t l = 0; l < nloop; ++l)
            for (uint32_t r = 0; r < nreg; ++r, ++i, ++j) {
                if (i >= np || j >= nn) goto done;
                uint32_t a[4], b[4];
                memcpy(a, prog + 16u * i, 16);
                memcpy(b, nat + 16u * j, 16);
                const int inside = fan || l >= DBZ3D_BATCH_MAX || last_inside[l]; /* fans: all inside */
                cmp_vertex_reg(&cm->part[fan], (uint32_t)(regs >> (4u * r)) & 0xfu, a, b, inside);
            }
    }
done:
    if (fans) ++cm->fan_runs;
    if (i == np && j == nn) ++cm->same_shape;
    else {
        ++cm->shape_diff;
        if (cm->printed < 8) {
            ++cm->printed;
            fprintf(stderr, "native vu: packets differ at qw %zu / %zu (program %zu qw, native %zu qw)\n", i, j, np, nn);
        }
    }
    if (cm->runs % 200000u == 0u) dbz_draw3d_compare_report();
}

void dbz_draw3d_compare_report(void) {
    for (int p = 0; p < DBZ3D_PROGRAMS; ++p) {
        const Cmp* const cm = &cmps[p];
        if (!cm->runs) continue;
    fprintf(stderr, "native vu check, %s: runs=%llu same_shape=%llu shape_diff=%llu runs_with_cuts=%llu\n", dbz_draw3d_programs[p].what, (unsigned long long)cm->runs,
            (unsigned long long)cm->same_shape, (unsigned long long)cm->shape_diff, (unsigned long long)cm->fan_runs);
    for (int f = 0; f < 2; ++f) {
        const CmpPart* c = &cm->part[f];
        fprintf(stderr,
                "native vu check %s: qwords=%llu xy exact/<=2/far=%llu/%llu/%llu (worst %d/16 px) rgba exact/1/far=%llu/%llu/%llu "
                "(worst %d) fog exact/1/far=%llu/%llu/%llu z_far=%llu (worst %.3g) st_far=%llu (worst %.3g) adc_diff=%llu; outside the guard band: %llu vertices; far and inside: xy=%llu (worst %d/16 px) z=%llu (worst %.3g) st=%llu\n",
                f ? "cut fans" : "batches", (unsigned long long)c->qw, (unsigned long long)c->xy[0], (unsigned long long)c->xy[1],
                (unsigned long long)c->xy[2], c->worst_xy, (unsigned long long)c->rgba[0], (unsigned long long)c->rgba[1],
                (unsigned long long)c->rgba[2], c->worst_rgba, (unsigned long long)c->fog[0], (unsigned long long)c->fog[1],
                (unsigned long long)c->fog[2], (unsigned long long)c->z_far, c->worst_z,
                (unsigned long long)c->st_far, c->worst_st, (unsigned long long)c->adc_diff, (unsigned long long)c->outside,
                (unsigned long long)c->xy_far_in, c->worst_xy_in, (unsigned long long)c->z_far_in, c->worst_z_in, (unsigned long long)c->st_far_in);
    }
}
}
