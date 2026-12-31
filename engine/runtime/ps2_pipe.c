/* FR : Files entre les fils EE -> VIF1/VU1 -> GS. */
/* See ps2_pipe.h. Two single-producer single-consumer byte rings:
 *   A: EE thread -> VIF1 worker (every record, in program order);
 *   B: VIF1 worker -> GS worker (GS-bound records relayed from A, PATH1
 *      XGKICK and VIF1 DIRECT packets produced while A records run).
 * A record never spans two producer calls that a reader could tell apart:
 * B records are closed at the end of each A record, so a B record belongs
 * to exactly one A record (its seq). */
#include "runtime/ps2_pipe.h"

#include "platform/ps2_thread.h"

#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

enum { OP_PAD = 0, OP_VIF_QW, OP_VIF_TAG, OP_VIF_REG, OP_VU_FBRST, OP_GIF, OP_PRIV, OP_GIF_RESET, OP_MARK, OP_READ };

typedef struct Rec {
    uint32_t op, size; /* size: payload bytes (padded to 16 in the ring) */
    uint64_t seq, a, b;
} Rec;
#define HDR ((size_t)sizeof(Rec))
#define RING_BYTES ((size_t)16u << 20)
#define REC_MAX ((size_t)256u << 10)  /* payload of an extended record */
#define HAND_OVER ((size_t)16u << 10) /* publish an open data record from this size on */

static size_t pad16(size_t n) { return (n + 15u) & ~(size_t)15u; }

typedef struct Ring {
    uint8_t* buf;
    size_t cap;
    _Atomic uint64_t head; /* consumer: bytes done */
    _Atomic uint64_t tail; /* producer: bytes published */
    uint64_t wpos;         /* producer: bytes written (>= tail) */
    Rec* open;             /* producer: last record, still extendable (unpublished) */
    Ps2Mutex m;
    Ps2Cond c;
    atomic_int cons_sleep, waiters, stop;
    uint64_t waits_full, records, bytes;
    uint64_t full_ns; /* producer: time waiting for room (DEC-173) */
    _Atomic uint64_t idle_ns; /* consumer: time waiting for records (DEC-115) */
} Ring;

static int ring_init(Ring* r) {
    memset(r, 0, sizeof *r);
    r->buf = (uint8_t*)malloc(RING_BYTES);
    if (!r->buf) return 0;
    r->cap = RING_BYTES;
    atomic_init(&r->head, 0);
    atomic_init(&r->tail, 0);
    atomic_init(&r->cons_sleep, 0);
    atomic_init(&r->waiters, 0);
    atomic_init(&r->stop, 0);
    ps2_mutex_init(&r->m);
    ps2_cond_init(&r->c);
    return 1;
}

static void ring_free(Ring* r) {
    if (!r->buf) return;
    ps2_cond_destroy(&r->c);
    ps2_mutex_destroy(&r->m);
    free(r->buf);
    r->buf = NULL;
}

static void wake(Ring* r) {
    ps2_mutex_lock(&r->m);
    ps2_cond_broadcast(&r->c);
    ps2_mutex_unlock(&r->m);
}

/* Producer: makes the written records visible to the consumer. */
static void ring_publish(Ring* r) {
    r->open = NULL;
    if (atomic_load(&r->tail) == r->wpos) return;
    atomic_store(&r->tail, r->wpos);
    if (atomic_load(&r->cons_sleep)) wake(r);
}

/* Waits until the consumer has done at least `done` bytes. Lock-free on
 * the fast path; the waiter count and the head store are sequentially
 * consistent, so either the consumer sees the waiter or the waiter sees
 * the new head (no lost wake-up). */
static void ring_wait_head(Ring* r, uint64_t done) {
    if (atomic_load(&r->head) >= done) return;
    ps2_mutex_lock(&r->m);
    atomic_fetch_add(&r->waiters, 1);
    while (atomic_load(&r->head) < done) ps2_cond_wait(&r->c, &r->m);
    atomic_fetch_sub(&r->waiters, 1);
    ps2_mutex_unlock(&r->m);
}

/* Producer: room for `bytes` more bytes after wpos. */
static void ring_room(Ring* r, size_t bytes) {
    if (r->wpos + bytes - atomic_load(&r->head) <= r->cap) return;
    ++r->waits_full;
    ring_publish(r); /* the consumer must be able to make progress */
    const uint64_t t0 = ps2_now_ns();
    ring_wait_head(r, r->wpos + bytes - r->cap);
    r->full_ns += ps2_now_ns() - t0;
}

/* Producer: a new record with `bytes` of payload; returns its payload. */
static uint8_t* ring_new(Ring* r, uint32_t op, uint64_t seq, uint64_t a, uint64_t b, size_t bytes) {
    size_t need = HDR + pad16(bytes);
    size_t off = (size_t)(r->wpos % r->cap);
    if (off + need > r->cap) { /* no record across the end: pad to the start */
        size_t rest = r->cap - off;
        ring_room(r, rest + need);
        if (rest >= HDR) {
            Rec* p = (Rec*)(r->buf + off);
            p->op = OP_PAD;
            p->size = (uint32_t)(rest - HDR);
        }
        r->open = NULL;
        r->wpos += rest;
        off = 0;
    } else {
        ring_room(r, need);
    }
    Rec* h = (Rec*)(r->buf + off);
    h->op = op;
    h->size = (uint32_t)bytes;
    h->seq = seq;
    h->a = a;
    h->b = b;
    r->wpos += need;
    r->open = h;
    ++r->records;
    r->bytes += need;
    return (uint8_t*)(h + 1);
}

/* Producer: `bytes` (multiple of 16) of payload for an op that may extend
 * the open record. Returns where to write them. */
static uint8_t* ring_data(Ring* r, uint32_t op, uint64_t seq, uint64_t a, size_t bytes) {
    Rec* o = r->open;
    if (o && o->op == op && o->seq == seq && o->a == a && o->size + bytes <= REC_MAX &&
        (size_t)((uint8_t*)(o + 1) - r->buf) + o->size + bytes <= r->cap &&
        r->wpos + bytes - atomic_load(&r->head) <= r->cap) {
        uint8_t* p = (uint8_t*)(o + 1) + o->size;
        o->size += (uint32_t)bytes;
        r->wpos += bytes;
        r->bytes += bytes;
        return p;
    }
    return ring_new(r, op, seq, a, 0, bytes);
}

/* Consumer: next record, or NULL once stopped and empty. Pads skipped. */
static Rec* ring_next(Ring* r) {
    for (;;) {
        uint64_t h = atomic_load_explicit(&r->head, memory_order_relaxed);
        if (atomic_load(&r->tail) == h) {
            ps2_mutex_lock(&r->m);
            atomic_store(&r->cons_sleep, 1);
            const uint64_t t0 = ps2_now_ns();
            while (atomic_load(&r->tail) == h && !atomic_load(&r->stop)) ps2_cond_wait(&r->c, &r->m);
            atomic_fetch_add_explicit(&r->idle_ns, ps2_now_ns() - t0, memory_order_relaxed);
            atomic_store(&r->cons_sleep, 0);
            ps2_mutex_unlock(&r->m);
            if (atomic_load(&r->tail) == h) return NULL; /* stopped */
            continue;
        }
        size_t off = (size_t)(h % r->cap);
        size_t rest = r->cap - off;
        if (rest < HDR) { atomic_store(&r->head, h + rest); continue; } /* implicit pad */
        Rec* rec = (Rec*)(r->buf + off);
        if (rec->op == OP_PAD) { atomic_store(&r->head, h + HDR + rec->size); continue; }
        return rec;
    }
}

/* Consumer: the record is done. */
static void ring_done(Ring* r, const Rec* rec) {
    uint64_t h = atomic_load_explicit(&r->head, memory_order_relaxed);
    atomic_store(&r->head, h + HDR + pad16(rec->size));
    if (atomic_load(&r->waiters)) wake(r);
}

/* Waits until everything published is done. */
static void ring_drain(Ring* r) { ring_wait_head(r, atomic_load(&r->tail)); }

typedef struct LogEntry { uint64_t seq; uint32_t bits; } LogEntry;

struct Ps2Pipe {
    Ps2Gs* gs;
    Ps2Vif1* vif1;
    Ring a, b;
    Ps2Thread ta, tb;
    int run_a, run_b;
    uint64_t seq; /* EE: seq of the last A record */
    /* VIF1 worker: GS tag state and SIGNAL/FINISH of everything relayed */
    Ps2GifScan scan;
    uint64_t cur_seq;
    /* VIF1 worker: changes of scan.events, after the A record of seq */
    LogEntry* log;
    size_t log_start, log_n, log_cap;
    uint32_t log_base, log_last;
    _Atomic uint64_t keep;
    void (*mark_fn)(void* user, Ps2Gs* gs, uint64_t arg);
    void* mark_user;
    uint64_t syncs, sync_vifs, sync_ns, sync_vif_ns;
    uint8_t* read_out; /* OP_READ: set by the EE before the record, read by the GS worker */
    size_t read_got;
    atomic_int read_done;
    Ps2PipeSource src[PS2_PIPE_SOURCES]; /* GS worker */
};

static void log_change(Ps2Pipe* p, uint64_t seq, uint32_t bits);

/* ---- VIF1 worker ---------------------------------------------------------- */
static size_t gif_out(void* user, const uint8_t* q, size_t n, int* ended) {
    Ps2Pipe* p = (Ps2Pipe*)user;
    size_t used = ps2_gif_scan(&p->scan, q, n);
    *ended = ps2_gif_scan_ended(&p->scan);
    const int32_t im = p->vif1->vu->run_image; /* PATH1 inside a run, else DIRECT */
    const uint64_t src = im < 0 ? 2u : im < PS2_PIPE_SOURCES - 3 ? 3u + (uint64_t)im : PS2_PIPE_SOURCES - 1u;
    memcpy(ring_data(&p->b, OP_GIF, p->cur_seq, src, 16u * used), q, 16u * used);
    if (p->b.open && p->b.open->size >= HAND_OVER) ring_publish(&p->b); /* the GS may start */
    return used;
}

static void relay(Ps2Pipe* p, const Rec* r) {
    if (r->op == OP_GIF) {
        const uint8_t* q = (const uint8_t*)(r + 1);
        size_t n = r->size / 16u;
        for (size_t i = 0; i < n;) i += ps2_gif_scan(&p->scan, q + 16u * i, n - i);
        memcpy(ring_data(&p->b, OP_GIF, r->seq, 1u, r->size), q, r->size);
        return;
    }
    if ((r->op == OP_PRIV && r->a == PS2_GSP_CSR && (r->b & 0x200u)) || r->op == OP_GIF_RESET) p->scan.active = 0;
    if (r->op == OP_PRIV && r->a == PS2_GSP_CSR) p->scan.events &= ~(uint32_t)r->b; /* as ps2_gs_csr_stream */
    ring_new(&p->b, r->op, r->seq, r->a, r->b, 0);
}

static void vif_worker(void* arg) {
    Ps2Pipe* p = (Ps2Pipe*)arg;
    ps2_thread_name("ps2 vif-vu1");
    for (;;) {
        Rec* r = ring_next(&p->a);
        if (!r) break;
        p->cur_seq = r->seq;
        const uint8_t* d = (const uint8_t*)(r + 1);
        switch (r->op) {
        case OP_VIF_QW:
            ps2_vif1_qwords(p->vif1, d, r->size / 16u);
            break;
        case OP_VIF_TAG:
            p->vif1->words_in += 2; /* lower half of the tag, ignored by the VIF */
            ps2_vif1_words(p->vif1, d, 2);
            break;
        case OP_VIF_REG: ps2_vif1_reg_write(p->vif1, (uint32_t)r->a, (uint32_t)r->b); break;
        case OP_VU_FBRST: p->vif1->vu->fbrst = (uint32_t)r->b; break;
        default: relay(p, r); break;
        }
        if (p->scan.events != p->log_last) { /* SIGNAL/FINISH as the GS will have them after this record */
            log_change(p, r->seq, p->scan.events);
            p->log_last = p->scan.events;
        }
        ring_publish(&p->b); /* before the A record is done: a drain of A then B sees it */
        ring_done(&p->a, r);
    }
    ring_publish(&p->b);
}

/* ---- SIGNAL/FINISH log (VIF1 worker) -------------------------------------- */
static void log_change(Ps2Pipe* p, uint64_t seq, uint32_t bits) {
    uint64_t keep = atomic_load_explicit(&p->keep, memory_order_acquire);
    while (p->log_n > p->log_start && p->log[p->log_start].seq <= keep) p->log_base = p->log[p->log_start++].bits;
    if (p->log_start == p->log_n) p->log_start = p->log_n = 0;
    if (p->log_n == p->log_cap) {
        if (p->log_start) {
            memmove(p->log, p->log + p->log_start, (p->log_n - p->log_start) * sizeof *p->log);
            p->log_n -= p->log_start;
            p->log_start = 0;
        } else {
            size_t cap = p->log_cap ? 2 * p->log_cap : 64;
            LogEntry* l = (LogEntry*)realloc(p->log, cap * sizeof *l);
            if (!l) abort(); /* cannot keep the interrupt history exact */
            p->log = l;
            p->log_cap = cap;
        }
    }
    p->log[p->log_n].seq = seq;
    p->log[p->log_n].bits = bits;
    ++p->log_n;
}

static void gs_worker(void* arg) {
    Ps2Pipe* p = (Ps2Pipe*)arg;
    ps2_thread_name("ps2 gs");
    Ps2Gs* gs = p->gs;
    for (;;) {
        Rec* r = ring_next(&p->b);
        if (!r) break;
        const uint64_t t0 = ps2_now_ns(), prims0 = gs->prims;
        Ps2PipeSource* src = &p->src[r->op == OP_GIF && r->a < PS2_PIPE_SOURCES ? r->a : 0];
        switch (r->op) {
        case OP_GIF: {
            const uint8_t* q = (const uint8_t*)(r + 1);
            size_t n = r->size / 16u;
            for (size_t i = 0; i < n;) i += ps2_gs_gif(gs, q + 16u * i, n - i);
            break;
        }
        case OP_PRIV:
            if (r->a == PS2_GSP_CSR) ps2_gs_csr_stream(gs, r->b);
            else ps2_gs_priv_write(gs, (uint32_t)r->a, r->b);
            break;
        case OP_GIF_RESET: gs->tag_active = 0; break;
        case OP_READ:
            p->read_got = ps2_gs_trx_read(gs, p->read_out, (size_t)r->a);
            atomic_store(&p->read_done, 1); /* ring_done below wakes the EE */
            break;
        case OP_MARK:
            if (p->mark_fn) p->mark_fn(p->mark_user, gs, r->a);
            break;
        default: break;
        }
        ++src->records;
        src->qwords += r->size / 16u;
        src->prims += gs->prims - prims0;
        src->ns += ps2_now_ns() - t0;
        ring_done(&p->b, r);
    }
}

/* ---- EE side -------------------------------------------------------------- */
Ps2Pipe* ps2_pipe_create(Ps2Gs* gs, Ps2Vif1* vif1) {
    Ps2Pipe* p = (Ps2Pipe*)calloc(1, sizeof *p);
    if (!p) return NULL;
    p->gs = gs;
    p->vif1 = vif1;
    atomic_init(&p->keep, 0);
    /* the scan mirrors the GS tag state as it is now */
    p->scan.active = gs->tag_active;
    p->scan.eop = gs->tag_eop;
    p->scan.flg = gs->tag_flg;
    p->scan.nreg = gs->tag_nreg;
    p->scan.loops_left = gs->loops_left;
    p->scan.reg_index = gs->reg_index;
    p->scan.regs_left = gs->regs_left;
    p->scan.regs = gs->tag_regs;
    p->scan.events = gs->csr_events & 3u;
    p->log_base = p->log_last = gs->csr_events & 3u;
    if (!ring_init(&p->a) || !ring_init(&p->b)) { ring_free(&p->a); ring_free(&p->b); free(p); return NULL; }
    if (vif1) {
        vif1->gif_out = gif_out;
        vif1->gif_user = p;
        vif1->vu->gif_out = gif_out;
        vif1->vu->gif_user = p;
    }
    p->run_a = ps2_thread_start(&p->ta, vif_worker, p);
    p->run_b = p->run_a && ps2_thread_start(&p->tb, gs_worker, p);
    if (!p->run_b) {
        atomic_store(&p->a.stop, 1);
        wake(&p->a);
        if (p->run_a) ps2_thread_join(p->ta);
        if (vif1) { vif1->gif_out = NULL; vif1->vu->gif_out = NULL; }
        ring_free(&p->a);
        ring_free(&p->b);
        free(p);
        return NULL;
    }
    return p;
}

void ps2_pipe_destroy(Ps2Pipe* p) {
    if (!p) return;
    ring_publish(&p->a);
    atomic_store(&p->a.stop, 1);
    wake(&p->a);
    ps2_thread_join(p->ta); /* the VIF1 worker finishes A first */
    atomic_store(&p->b.stop, 1);
    wake(&p->b);
    ps2_thread_join(p->tb);
    if (p->vif1) {
        p->vif1->gif_out = NULL;
        p->vif1->vu->gif_out = NULL;
    }
    ring_free(&p->a);
    ring_free(&p->b);
    free(p->log);
    free(p);
}

void ps2_pipe_on_mark(Ps2Pipe* p, void (*fn)(void* user, Ps2Gs* gs, uint64_t arg), void* user) {
    p->mark_fn = fn;
    p->mark_user = user;
}

static uint8_t* data_a(Ps2Pipe* p, uint32_t op, size_t bytes) {
    Rec* o = p->a.open;
    if (!(o && o->op == op)) ++p->seq;
    uint8_t* d = ring_data(&p->a, op, p->seq, 0, bytes);
    return d;
}

static void after_data(Ps2Pipe* p) {
    if (p->a.open && p->a.open->size >= HAND_OVER) ring_publish(&p->a);
}

void ps2_pipe_vif_qwords(Ps2Pipe* p, const uint8_t* q, size_t n) {
    memcpy(data_a(p, OP_VIF_QW, 16u * n), q, 16u * n);
    after_data(p);
}

void ps2_pipe_gif(Ps2Pipe* p, const uint8_t* q, size_t n) {
    memcpy(data_a(p, OP_GIF, 16u * n), q, 16u * n);
    after_data(p);
}

static void small(Ps2Pipe* p, uint32_t op, uint64_t a, uint64_t b, const void* d, size_t bytes) {
    uint8_t* x = ring_new(&p->a, op, ++p->seq, a, b, bytes);
    if (bytes) memcpy(x, d, bytes);
    p->a.open = NULL; /* never extended */
}

void ps2_pipe_vif_tag(Ps2Pipe* p, const uint8_t* upper8) { small(p, OP_VIF_TAG, 0, 0, upper8, 8); }
void ps2_pipe_vif_reg(Ps2Pipe* p, uint32_t off, uint32_t v) { small(p, OP_VIF_REG, off, v, NULL, 0); }
void ps2_pipe_vu_fbrst(Ps2Pipe* p, uint32_t v) { small(p, OP_VU_FBRST, 0, v, NULL, 0); }
void ps2_pipe_gs_priv(Ps2Pipe* p, uint32_t off, uint64_t v) { small(p, OP_PRIV, off, v, NULL, 0); }
void ps2_pipe_gif_reset(Ps2Pipe* p) { small(p, OP_GIF_RESET, 0, 0, NULL, 0); }

void ps2_pipe_mark(Ps2Pipe* p, uint64_t arg) {
    small(p, OP_MARK, arg, 0, NULL, 0);
    ring_publish(&p->a);
}

void ps2_pipe_read(Ps2Pipe* p, uint8_t* out, uint32_t qwords) {
    p->read_out = out;
    atomic_store(&p->read_done, 0);
    small(p, OP_READ, qwords, 0, NULL, 0);
    ring_publish(&p->a);
}

size_t ps2_pipe_read_wait(Ps2Pipe* p) {
    if (!atomic_load(&p->read_done)) {
        const uint64_t t0 = ps2_now_ns();
        ring_publish(&p->a);
        Ring* b = &p->b;
        ps2_mutex_lock(&b->m);
        atomic_fetch_add(&b->waiters, 1);
        while (!atomic_load(&p->read_done)) ps2_cond_wait(&b->c, &b->m);
        atomic_fetch_sub(&b->waiters, 1);
        ps2_mutex_unlock(&b->m);
        p->sync_ns += ps2_now_ns() - t0;
    }
    return p->read_got;
}

void ps2_pipe_flush(Ps2Pipe* p) { ring_publish(&p->a); }

void ps2_pipe_sync_vif(Ps2Pipe* p) {
    ring_publish(&p->a);
    ++p->sync_vifs;
    const uint64_t t0 = ps2_now_ns();
    ring_drain(&p->a);
    p->sync_vif_ns += ps2_now_ns() - t0;
}

void ps2_pipe_sync(Ps2Pipe* p) {
    ring_publish(&p->a);
    ++p->syncs;
    const uint64_t t0 = ps2_now_ns();
    ring_drain(&p->a);
    ring_drain(&p->b);
    p->sync_ns += ps2_now_ns() - t0;
}

uint64_t ps2_pipe_position(Ps2Pipe* p) {
    ring_publish(&p->a);
    return p->seq;
}

uint32_t ps2_pipe_stream_at(const Ps2Pipe* p, uint64_t pos) {
    uint32_t v = p->log_base;
    for (size_t i = p->log_start; i < p->log_n && p->log[i].seq <= pos; ++i) v = p->log[i].bits;
    return v;
}

uint32_t ps2_pipe_stream_now(const Ps2Pipe* p) { return p->scan.events; }

void ps2_pipe_keep(Ps2Pipe* p, uint64_t pos) { atomic_store_explicit(&p->keep, pos, memory_order_release); }

void ps2_pipe_idle_ns(Ps2Pipe* p, uint64_t* vif, uint64_t* gs) {
    *vif = atomic_load_explicit(&p->a.idle_ns, memory_order_relaxed);
    *gs = atomic_load_explicit(&p->b.idle_ns, memory_order_relaxed);
}

const Ps2PipeSource* ps2_pipe_sources(const Ps2Pipe* p) { return p->src; }

Ps2PipeStats ps2_pipe_stats(const Ps2Pipe* p) {
    Ps2PipeStats s;
    s.records = p->a.records;
    s.syncs = p->syncs;
    s.sync_ns = p->sync_ns;
    s.sync_vif = p->sync_vifs;
    s.sync_vif_ns = p->sync_vif_ns;
    s.full_ns = p->a.full_ns;
    s.waits_full = p->a.waits_full;
    s.bytes = p->a.bytes;
    return s;
}
