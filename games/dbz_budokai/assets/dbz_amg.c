/* FR : Décodage borné de la géométrie #AMG (os, groupes, bandes, sommets, poids) ; chaque position et taille vérifiée. */
/* See dbz_amg.h. */
#include "dbz_budokai/assets/dbz_amg.h"

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint32_t rd32(const uint8_t* p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static uint64_t rd64(const uint8_t* p) { return (uint64_t)rd32(p) | (uint64_t)rd32(p + 4) << 32; }
static float rdf(const uint8_t* p) { uint32_t u = rd32(p); float f; memcpy(&f, &u, 4); return f; }
static void wrf(uint8_t* p, float f) {
    uint32_t u;
    memcpy(&u, &f, 4);
    p[0] = (uint8_t)u; p[1] = (uint8_t)(u >> 8); p[2] = (uint8_t)(u >> 16); p[3] = (uint8_t)(u >> 24);
}
static int in(size_t size, uint64_t off, uint64_t n) { return off <= size && n <= size - off; }

static void fail(char* err, size_t errsz, const char* fmt, ...) {
    if (!err || !errsz) return;
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(err, errsz, fmt, ap);
    va_end(ap);
}

/* growable arrays */
typedef struct { void* p; uint32_t n, cap; size_t el; } Vec;
static void* vec_push(Vec* v) {
    if (v->n == v->cap) {
        uint32_t c = v->cap ? v->cap * 2 : 64;
        void* q = realloc(v->p, (size_t)c * v->el);
        if (!q) return NULL;
        v->p = q;
        v->cap = c;
    }
    void* e = (char*)v->p + (size_t)v->n++ * v->el;
    memset(e, 0, v->el);
    return e;
}

/* 4x4 row-major, column vectors */
static void mat_mul(const float* a, const float* b, float* o) {
    float r[16];
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 4; ++j) r[i * 4 + j] = a[i * 4] * b[j] + a[i * 4 + 1] * b[4 + j] + a[i * 4 + 2] * b[8 + j] + a[i * 4 + 3] * b[12 + j];
    memcpy(o, r, sizeof r);
}
static void bone_local(const DbzAmgBone* b, float* m) {
    float x = b->q[0], y = b->q[1], z = b->q[2], w = b->q[3];
    float r[9] = {1 - 2 * (y * y + z * z), 2 * (x * y - z * w), 2 * (x * z + y * w),
                  2 * (x * y + z * w), 1 - 2 * (x * x + z * z), 2 * (y * z - x * w),
                  2 * (x * z - y * w), 2 * (y * z + x * w), 1 - 2 * (x * x + y * y)};
    for (int i = 0; i < 3; ++i) {
        for (int j = 0; j < 3; ++j) m[i * 4 + j] = r[i * 3 + j] * b->s[j];
        m[i * 4 + 3] = b->t[i];
    }
    m[12] = m[13] = m[14] = 0;
    m[15] = 1;
}
static void xform(const float* m, const float* p, float w, float* o) {
    float r[3];
    for (int i = 0; i < 3; ++i) r[i] = m[i * 4] * p[0] + m[i * 4 + 1] * p[1] + m[i * 4 + 2] * p[2] + m[i * 4 + 3] * w;
    memcpy(o, r, sizeof r);
}
/* inverse of an affine matrix; 0 if singular */
static int mat_inv_affine(const float* m, float* o) {
    double a = m[0], b = m[1], c = m[2], d = m[4], e = m[5], f = m[6], g = m[8], h = m[9], i = m[10];
    double det = a * (e * i - f * h) - b * (d * i - f * g) + c * (d * h - e * g);
    if (fabs(det) < 1e-20) return 0;
    double r[9] = {(e * i - f * h) / det, (c * h - b * i) / det, (b * f - c * e) / det,
                   (f * g - d * i) / det, (a * i - c * g) / det, (c * d - a * f) / det,
                   (d * h - e * g) / det, (b * g - a * h) / det, (a * e - b * d) / det};
    for (int k = 0; k < 3; ++k) {
        for (int j = 0; j < 3; ++j) o[k * 4 + j] = (float)r[k * 3 + j];
        o[k * 4 + 3] = (float)-(r[k * 3] * m[3] + r[k * 3 + 1] * m[7] + r[k * 3 + 2] * m[11]);
    }
    o[12] = o[13] = o[14] = 0;
    o[15] = 1;
    return 1;
}
static void normalize3(float* v) {
    float l = sqrtf(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
    if (l > 1e-20f) { v[0] /= l; v[1] /= l; v[2] /= l; }
}

/* the VIF1 stream of a group: one strip per UNPACK V4-32 */
static int walk_vif(const uint8_t* d, size_t size, uint32_t start, uint32_t end, DbzAmg* m, uint32_t gi,
                    DbzAmgGroup* g, Vec* strips, Vec* verts, char* err, size_t errsz) {
    uint32_t p = start;
    while (p + 4 <= end) {
        uint32_t code = rd32(d + p), cmd = (code >> 24) & 0x7f, num = (code >> 16) & 0xff, imm = code & 0xffff;
        p += 4;
        if (cmd >= 0x60) {
            uint32_t vn = (cmd >> 2) & 3, vl = cmd & 3, n = num ? num : 256;
            uint64_t bytes = (((uint64_t)(32u >> vl) * (vn + 1) * n + 31) / 32) * 4;
            if (!in(end, p, bytes)) { fail(err, errsz, "UNPACK beyond the packet at 0x%x", p); return 0; }
            if (vn != 3 || vl != 0) { fail(err, errsz, "UNPACK format 0x%02x at 0x%x not supported", cmd, p); return 0; }
            uint32_t mode = rd32(d + p), count = rd32(d + p + 4);
            if ((uint64_t)count * g->stride + 1 != n) {
                fail(err, errsz, "batch at 0x%x: %u vertices x %u quadwords do not fill %u", p, count, g->stride, n);
                return 0;
            }
            if (verts->n + (uint64_t)count > DBZ_AMG_MAX_VERTICES) { fail(err, errsz, "too many vertices"); return 0; }
            DbzAmgStrip* s = (DbzAmgStrip*)vec_push(strips);
            if (!s) { fail(err, errsz, "out of memory"); return 0; }
            s->group = gi;
            s->first = verts->n;
            s->count = count;
            s->mode = mode;
            s->offset = p;
            for (uint32_t k = 0; k < count; ++k) {
                uint32_t q = p + 16 + 16 * g->stride * k;
                DbzAmgVertex* v = (DbzAmgVertex*)vec_push(verts);
                if (!v) { fail(err, errsz, "out of memory"); return 0; }
                for (int c = 0; c < 3; ++c) v->pos[c] = rdf(d + q + 4 * c);
                v->rgba[0] = v->rgba[1] = v->rgba[2] = v->rgba[3] = 1.0f;
                uint32_t a = q + 16;
                if (g->flags & DBZ_AMG_HAS_NORMAL) {
                    for (int c = 0; c < 3; ++c) v->nrm[c] = rdf(d + a + 4 * c);
                    a += 16;
                } else if (g->flags & DBZ_AMG_HAS_COLOR) {
                    for (int c = 0; c < 4; ++c) v->rgba[c] = rdf(d + a + 4 * c);
                    a += 16;
                }
                if (g->flags & DBZ_AMG_HAS_UV) { v->uv[0] = rdf(d + a); v->uv[1] = rdf(d + a + 4); }
                v->offset = q;
                v->group = gi;
            }
            g->strip_count++;
            g->vertex_count += count;
            p += (uint32_t)bytes;
            continue;
        }
        switch (cmd) {
        case 0x00: case 0x01: case 0x02: case 0x03: case 0x04: case 0x05: case 0x06: case 0x07:
        case 0x10: case 0x11: case 0x13: case 0x14: case 0x15: case 0x17:
            break;
        case 0x20: p += 4; break;
        case 0x30: case 0x31: p += 16; break;
        case 0x4a: p += 8u * (num ? num : 256); break;
        case 0x50: case 0x51: p = (p + 15) & ~15u; p += 16u * (imm ? imm : 65536); break;
        default: fail(err, errsz, "VIF code 0x%08x at 0x%x not understood", code, p - 4); return 0;
        }
    }
    (void)m;
    (void)size;
    return 1;
}

static int cmp_u64(const void* a, const void* b) {
    uint64_t x = *(const uint64_t*)a, y = *(const uint64_t*)b;
    return x < y ? -1 : x > y;
}

int dbz_amg_decode(const uint8_t* d, size_t size, DbzAmg* out, char* err, size_t errsz) {
    memset(out, 0, sizeof *out);
    if (size < 0x20 || memcmp(d, "#AMG", 4) != 0) { fail(err, errsz, "no #AMG signature"); return 0; }
    if (size > 0x7fffffffu) { fail(err, errsz, "block too large"); return 0; }
    uint32_t nb = rd32(d + 0x10), rt = rd32(d + 0x14), names = rd32(d + 0x1c);
    if (nb == 0 || nb > DBZ_AMG_MAX_BONES || !in(size, rt, 0x50ull * nb)) { fail(err, errsz, "bone table out of the block (%u bones at 0x%x)", nb, rt); return 0; }
    DbzAmg m;
    memset(&m, 0, sizeof m);
    m.size = (uint32_t)size;
    m.textures_used = rd32(d + 0x18);
    m.bone_count = nb;
    m.bones = (DbzAmgBone*)calloc(nb, sizeof *m.bones);
    Vec groups = {NULL, 0, 0, sizeof(DbzAmgGroup)}, strips = {NULL, 0, 0, sizeof(DbzAmgStrip)};
    Vec verts = {NULL, 0, 0, sizeof(DbzAmgVertex)}, weights = {NULL, 0, 0, sizeof(DbzAmgWeight)};
    uint64_t* index = NULL;
    if (!m.bones) { fail(err, errsz, "out of memory"); return 0; }
    /* bones */
    for (uint32_t i = 0; i < nb; ++i) {
        DbzAmgBone* b = &m.bones[i];
        const uint8_t* r = d + rt + 0x50 * (size_t)i;
        for (int c = 0; c < 4; ++c) { b->q[c] = rdf(r + 4 * c); b->t[c] = rdf(r + 16 + 4 * c); b->s[c] = rdf(r + 32 + 4 * c); }
        b->flags = rd32(r + 0x30);
        b->data = rd32(r + 0x34);
        b->record = rt + 0x50 * i;
        uint32_t par = rd32(r + 0x40);
        b->parent = -1;
        if (par) {
            if (par < rt || (par - rt) % 0x50 || (par - rt) / 0x50 >= nb) { fail(err, errsz, "bone %u: parent 0x%x is not a record", i, par); goto bad; }
            b->parent = (int32_t)((par - rt) / 0x50);
        }
        if (names && in(size, names + 32ull * i, 32)) {
            size_t k = 0;
            for (; k < 32 && d[names + 32 * i + k]; ++k) {
                uint8_t ch = d[names + 32 * i + k];
                b->name[k] = ch >= 32 && ch < 127 ? (char)ch : '?';
            }
            b->name[k] = 0;
        }
    }
    /* world matrices (parents may come after their children: resolve with a depth limit) */
    {
        uint8_t* done = (uint8_t*)calloc(nb, 1);
        if (!done) { fail(err, errsz, "out of memory"); goto bad; }
        for (uint32_t pass = 0, left = nb; left && pass <= nb; ++pass)
            for (uint32_t i = 0; i < nb; ++i) {
                if (done[i]) continue;
                DbzAmgBone* b = &m.bones[i];
                float l[16];
                bone_local(b, l);
                if (b->parent < 0) memcpy(b->world, l, sizeof l);
                else if (done[b->parent]) mat_mul(m.bones[b->parent].world, l, b->world);
                else continue;
                done[i] = 1;
                --left;
            }
        for (uint32_t i = 0; i < nb; ++i)
            if (!done[i]) { free(done); fail(err, errsz, "bone %u: parent loop", i); goto bad; }
        free(done);
    }
    /* bone data: geometry */
    for (uint32_t i = 0; i < nb; ++i) {
        DbzAmgBone* b = &m.bones[i];
        if (!b->data) continue;
        if (!in(size, b->data, 16)) { fail(err, errsz, "bone %u: data 0x%x out of the block", i, b->data); goto bad; }
        b->node = rd32(d + b->data);
        uint32_t geo = rd32(d + b->data + 4);
        b->lists = rd32(d + b->data + 8);
        if (!geo) continue;
        if (!in(size, geo, 16)) { fail(err, errsz, "bone %u: geometry 0x%x out of the block", i, geo); goto bad; }
        uint32_t ng = rd32(d + geo), tab = rd32(d + geo + 4);
        if (ng > DBZ_AMG_MAX_GROUPS_PER_BONE || !in(size, (uint64_t)geo + tab, 4ull * ng)) { fail(err, errsz, "bone %u: group table out of the block", i); goto bad; }
        for (uint32_t k = 0; k < ng; ++k) {
            uint64_t go = (uint64_t)geo + rd32(d + geo + tab + 4 * k);
            if (!in(size, go, 0x50)) { fail(err, errsz, "bone %u group %u: out of the block", i, k); goto bad; }
            DbzAmgGroup* g = (DbzAmgGroup*)vec_push(&groups);
            if (!g) { fail(err, errsz, "out of memory"); goto bad; }
            const uint8_t* h = d + go;
            g->bone = i;
            g->offset = (uint32_t)go;
            g->flags = rd32(h);
            g->flags2 = rd32(h + 4);
            g->texture = rd32(h + 8);
            g->stride = 1 + ((g->flags & (DBZ_AMG_HAS_NORMAL | DBZ_AMG_HAS_COLOR)) ? 1 : 0) + ((g->flags & DBZ_AMG_HAS_UV) ? 1 : 0);
            for (int c = 0; c < 4; ++c) { g->sphere[c] = rdf(h + 16 + 4 * c); g->diffuse[c] = rdf(h + 32 + 4 * c); g->gs_color[c] = rdf(h + 48 + 4 * c); }
            g->first_strip = strips.n;
            g->first_vertex = verts.n;
            /* A+D registers up to the DMA tag "ret" */
            uint64_t p = go + 0x40;
            for (;;) {
                if (!in(size, p, 16)) { fail(err, errsz, "bone %u group %u: no DMA tag", i, k); goto bad; }
                uint64_t lo = rd64(d + p), hi = rd64(d + p + 8);
                if (((lo >> 28) & 7) == 6 && hi == 0 && (lo >> 32) == 0 && (lo & 0x8fff0000u) == 0 && (lo & 0xffff)) break; /* tag "ret", qwc > 0 */
                if (g->reg_count == 16) { fail(err, errsz, "bone %u group %u: no DMA tag after 16 registers", i, k); goto bad; }
                g->regs[g->reg_count][0] = lo;
                g->regs[g->reg_count][1] = hi;
                g->reg_count++;
                p += 16;
            }
            uint32_t qwc = rd32(d + p) & 0xffff;
            if (!in(size, p + 16, 16ull * qwc)) { fail(err, errsz, "bone %u group %u: packet of %u quadwords out of the block", i, k, qwc); goto bad; }
            uint32_t gi = groups.n - 1;
            if (!walk_vif(d, size, (uint32_t)p + 8, (uint32_t)(p + 16 + 16ull * qwc), &m, gi, g, &strips, &verts, err, errsz)) goto bad;
        }
    }
    /* weight lists */
    if (verts.n) {
        index = (uint64_t*)malloc(sizeof *index * verts.n);
        if (!index) { fail(err, errsz, "out of memory"); goto bad; }
        for (uint32_t v = 0; v < verts.n; ++v) index[v] = (uint64_t)((DbzAmgVertex*)verts.p)[v].offset << 32 | v;
        qsort(index, verts.n, sizeof *index, cmp_u64);
    }
    for (uint32_t i = 0; i < nb; ++i) {
        DbzAmgBone* b = &m.bones[i];
        if (!b->lists) continue;
        if (!in(size, b->lists, 16)) { fail(err, errsz, "bone %u: weight lists out of the block", i); goto bad; }
        uint32_t nl = rd32(d + b->lists + 12);
        if (!in(size, (uint64_t)b->lists + 16, 32ull * nl)) { fail(err, errsz, "bone %u: %u weight lists out of the block", i, nl); goto bad; }
        for (uint32_t l = 0; l < nl; ++l) {
            const uint8_t* e = d + b->lists + 16 + 32 * (size_t)l;
            float w = rdf(e);
            uint32_t cnt = rd32(e + 4), vo = rd32(e + 8);
            if (!in(size, vo, 32ull * cnt)) { fail(err, errsz, "bone %u list %u: vertices out of the block", i, l); goto bad; }
            for (uint32_t k = 0; k < cnt; ++k) {
                const uint8_t* x = d + vo + 32 * (size_t)k;
                uint32_t dst = rd32(x + 12);
                /* binary search of the vertex at this offset */
                uint32_t lo = 0, hi = verts.n, found = UINT32_MAX;
                while (lo < hi) {
                    uint32_t mid = lo + (hi - lo) / 2;
                    uint32_t mo = (uint32_t)(index[mid] >> 32);
                    if (mo < dst) lo = mid + 1;
                    else hi = mid;
                }
                if (lo < verts.n && (uint32_t)(index[lo] >> 32) == dst) found = (uint32_t)index[lo];
                if (found == UINT32_MAX) { m.weights_unmatched++; continue; }
                DbzAmgWeight* wt = (DbzAmgWeight*)vec_push(&weights);
                if (!wt) { fail(err, errsz, "out of memory"); goto bad; }
                wt->vertex = found;
                wt->bone = i;
                wt->weight = w;
                for (int c = 0; c < 3; ++c) { wt->pos[c] = rdf(x + 4 * c); wt->nrm[c] = rdf(x + 16 + 4 * c); }
                wt->offset = (uint32_t)(vo + 32 * k);
                ((DbzAmgVertex*)verts.p)[found].skinned = 1;
            }
        }
    }
    free(index);
    m.group_count = groups.n;
    m.groups = (DbzAmgGroup*)groups.p;
    m.strip_count = strips.n;
    m.strips = (DbzAmgStrip*)strips.p;
    m.vertex_count = verts.n;
    m.vertices = (DbzAmgVertex*)verts.p;
    m.weight_count = weights.n;
    m.weights = (DbzAmgWeight*)weights.p;
    *out = m;
    return 1;
bad:
    free(index);
    free(m.bones);
    free(groups.p);
    free(strips.p);
    free(verts.p);
    free(weights.p);
    memset(out, 0, sizeof *out);
    return 0;
}

void dbz_amg_free(DbzAmg* m) {
    if (!m) return;
    free(m->bones);
    free(m->groups);
    free(m->strips);
    free(m->vertices);
    free(m->weights);
    memset(m, 0, sizeof *m);
}

void dbz_amg_bind_pose(const DbzAmg* m, float* pos, float* nrm) {
    for (uint32_t i = 0; i < m->vertex_count; ++i) {
        const DbzAmgVertex* v = &m->vertices[i];
        const DbzAmgGroup* g = &m->groups[v->group];
        float p[3], n[3] = {0, 0, 0};
        if (v->skinned) {
            memcpy(p, v->pos, sizeof p);
            if (g->flags & DBZ_AMG_HAS_NORMAL) memcpy(n, v->nrm, sizeof n);
        } else {
            const float* w = m->bones[g->bone].world;
            xform(w, v->pos, 1, p);
            if (g->flags & DBZ_AMG_HAS_NORMAL) xform(w, v->nrm, 0, n);
        }
        normalize3(n);
        if (pos) memcpy(pos + 3 * (size_t)i, p, sizeof p);
        if (nrm) memcpy(nrm + 3 * (size_t)i, n, sizeof n);
    }
}

int dbz_amg_strip_triangle(const DbzAmg* m, const DbzAmgStrip* s, uint32_t k, uint32_t v[3]) {
    if (k + 2 >= s->count) return 0;
    uint32_t a = s->first + k, b = a + 1, c = a + 2;
    if (k & 1) { uint32_t t = a; a = b; b = t; }
    v[0] = a; v[1] = b; v[2] = c;
    const float *pa = m->vertices[a].pos, *pb = m->vertices[b].pos, *pc = m->vertices[c].pos;
    if (!memcmp(pa, pb, 12) || !memcmp(pb, pc, 12) || !memcmp(pa, pc, 12)) return 0;
    return 1;
}

int dbz_amg_set_vertex(uint8_t* d, size_t size, const DbzAmg* m, uint32_t i, const float pos[3], const float* nrm, const float* uv) {
    if (i >= m->vertex_count || size != m->size) return 0;
    const DbzAmgVertex* v = &m->vertices[i];
    const DbzAmgGroup* g = &m->groups[v->group];
    if (!in(size, v->offset, 16ull * g->stride)) return 0;
    float sp[3], sn[3] = {0, 0, 0};
    if (v->skinned) {
        memcpy(sp, pos, sizeof sp);
        if (nrm) memcpy(sn, nrm, sizeof sn);
    } else {
        float inv[16];
        if (!mat_inv_affine(m->bones[g->bone].world, inv)) return 0;
        xform(inv, pos, 1, sp);
        if (nrm) { xform(inv, nrm, 0, sn); normalize3(sn); }
    }
    for (int c = 0; c < 3; ++c) wrf(d + v->offset + 4 * c, sp[c]);
    uint32_t a = v->offset + 16;
    if (g->flags & DBZ_AMG_HAS_NORMAL) {
        if (nrm) for (int c = 0; c < 3; ++c) wrf(d + a + 4 * c, sn[c]);
        a += 16;
    } else if (g->flags & DBZ_AMG_HAS_COLOR) a += 16;
    if ((g->flags & DBZ_AMG_HAS_UV) && uv) { wrf(d + a, uv[0]); wrf(d + a + 4, uv[1]); }
    /* weight-list entries of this vertex */
    for (uint32_t k = 0; k < m->weight_count; ++k) {
        const DbzAmgWeight* w = &m->weights[k];
        if (w->vertex != i) continue;
        float inv[16], lp[3], ln[3];
        if (!in(size, w->offset, 32) || !mat_inv_affine(m->bones[w->bone].world, inv)) return 0;
        xform(inv, pos, 1, lp);
        for (int c = 0; c < 3; ++c) wrf(d + w->offset + 4 * c, lp[c]);
        if (nrm) {
            xform(inv, nrm, 0, ln);
            normalize3(ln);
            for (int c = 0; c < 3; ++c) wrf(d + w->offset + 16 + 4 * c, ln[c]);
        }
    }
    return 1;
}
