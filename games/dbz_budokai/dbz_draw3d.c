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
