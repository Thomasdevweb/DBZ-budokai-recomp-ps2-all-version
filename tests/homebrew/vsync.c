/* Phase 5.5 homebrew (written for this project): waiting for VSync with
 * the native kernel, the way console programs do.
 *
 *   - a VBLANK-start interrupt handler (INTC cause 2) counts fields and
 *     signals a semaphore (iSignalSema);
 *   - a drawing thread, more urgent than main, waits on that semaphore 30
 *     times; after each wait it uploads one 8-pixel column to GS local memory
 *     (DMA channel 2 chain, IMAGE transfer), so the final picture shows that
 *     every frame was drawn, once, in order;
 *   - a DMAC handler on channel 2 counts the completed transfers;
 *   - main also polls GS CSR.VSINT in a busy loop, then again with
 *     interrupts disabled (di: the handler is held, ei: it runs at once),
 *     sleeps until an alarm (SetAlarm, in HSYNC lines) wakes it, and checks
 *     the counts;
 *   - the DMAC handler must run right after the store that starts the
 *     transfer (completion is immediate), not at a later interrupt;
 *   - EE timers (5.18) measure the alarm's 1000 lines: timer 0 at bus clock
 *     / 256 (as SLPS-25174 sets it), timer 1 on H-BLANK, timer 2 at bus / 16
 *     cleared on COMP, timer 3 stopped with a written COUNT.
 * Exit status 0 only if every check passes (bits name the failed checks).
 *
 * Built with -DHOST, the same file writes the expected picture (PPM). */
typedef unsigned int u32;

#define W 256
#define H 224
#define FRAMES 30
#define STRIPE 8

static u32 colour(u32 frame, u32 y) {
    u32 r = (frame * 37u) & 255u, g = (frame * 91u + y) & 255u, b = (frame & 1u) ? 255u : 64u;
    if (y == 0 || y == H - 1) r = g = b = 255u;
    return r | g << 8 | b << 16 | 0x80u << 24;
}
static u32 pixel(u32 x, u32 y) { return x < FRAMES * STRIPE ? colour(x / STRIPE, y) : 0u; }

#ifdef HOST
#include <stdio.h>
int main(int argc, char** argv) {
    if (argc != 2) return 2;
    FILE* f = fopen(argv[1], "wb");
    if (!f) return 2;
    fprintf(f, "P6\n%d %d\n255\n", W, H);
    for (u32 y = 0; y < H; ++y)
        for (u32 x = 0; x < W; ++x) {
            u32 p = pixel(x, y);
            unsigned char rgb[3] = {(unsigned char)p, (unsigned char)(p >> 8), (unsigned char)(p >> 16)};
            fwrite(rgb, 1, 3, f);
        }
    return fclose(f) ? 1 : 0;
}
#else

#define REG(a) (*(volatile u32*)(a))
#define D2_CHCR 0xb000a000u
#define D2_MADR 0xb000a010u
#define D2_QWC 0xb000a020u
#define D2_TADR 0xb000a030u
#define GS_PMODE 0xb2000000u
#define GS_DISPFB1 0xb2000070u
#define GS_DISPLAY1 0xb2000080u
#define GS_CSR 0xb2001000u
#define SIO_TX 0xb000f180u
#define T_COUNT(n) (0xb0000000u + (n) * 0x800u)
#define T_MODE(n) (0xb0000010u + (n) * 0x800u)
#define T_COMP(n) (0xb0000020u + (n) * 0x800u)

/* freestanding: the compiler may call memcpy for structure initialisers (-Os) */
void* memcpy(void* d, const void* s, unsigned long n) {
    unsigned char* o = (unsigned char*)d;
    const unsigned char* i = (const unsigned char*)s;
    while (n--) *o++ = *i++;
    return d;
}

static void out(const char* s) { while (*s) *(volatile unsigned char*)SIO_TX = (unsigned char)*s++; }
static void out_dec(u32 v) {
    char b[12];
    int n = 0;
    do { b[n++] = (char)('0' + v % 10u); v /= 10u; } while (v);
    while (n) *(volatile unsigned char*)SIO_TX = (unsigned char)b[--n];
}

static long sys4(long n, long a0, long a1, long a2, long a3) {
    register long v1 __asm__("$3") = n;
    register long r4 __asm__("$4") = a0;
    register long r5 __asm__("$5") = a1;
    register long r6 __asm__("$6") = a2;
    register long r7 __asm__("$7") = a3;
    register long v0 __asm__("$2");
    __asm__ volatile("syscall" : "=r"(v0) : "r"(v1), "r"(r4), "r"(r5), "r"(r6), "r"(r7) : "memory");
    return v0;
}
/* libkernel numbers (ps2sdk syscallnr.h) */
#define AddIntcHandler(c, f, n, a) sys4(0x10, (c), (long)(f), (n), (long)(a))
#define AddDmacHandler(c, f, n, a) sys4(0x12, (c), (long)(f), (n), (long)(a))
#define EnableIntc(c) sys4(0x14, (c), 0, 0, 0)
#define EnableDmac(c) sys4(0x16, (c), 0, 0, 0)
#define CreateThread(p) sys4(0x20, (long)(p), 0, 0, 0)
#define StartThread(t, a) sys4(0x22, (t), (long)(a), 0, 0)
#define ChangeThreadPriority(t, p) sys4(0x29, (t), (p), 0, 0)
#define GetThreadId() sys4(0x2f, 0, 0, 0, 0)
#define SleepThread() sys4(0x32, 0, 0, 0, 0)
#define iWakeupThread(t) sys4(-0x34, (t), 0, 0, 0)
#define CreateSema(p) sys4(0x40, (long)(p), 0, 0, 0)
#define SignalSema(s) sys4(0x42, (s), 0, 0, 0)
#define iSignalSema(s) sys4(-0x43, (s), 0, 0, 0)
#define WaitSema(s) sys4(0x44, (s), 0, 0, 0)
#define SetAlarm(t, f, a) sys4(0xfc, (t), (long)(f), (long)(a), 0)
#define SetGsCrt(i, m, f) sys4(2, (i), (m), (f), 0)
#define FlushCache(m) sys4(100, (m), 0, 0, 0)

struct thread_param { int status; void* func; void* stack; int stack_size; void* gp; int init_prio, cur_prio; u32 attr, option; };
struct sema_param { int count, max_count, init_count, wait_threads; u32 attr, option; };

static volatile u32 vcount;      /* VBLANK starts seen by the handler */
static volatile u32 dma_done;    /* DMAC channel 2 completions */
static u32 dma_late;             /* transfers whose handler did not run right after completion */
static volatile int vsema, done_sema, main_tid;
static u32 frame_at[FRAMES];     /* vcount when the drawing thread woke for each frame */
static char order[8];
static volatile int norder;
static u32 stripe[STRIPE * H] __attribute__((aligned(16)));
static u32 chain[4 * 12] __attribute__((aligned(16)));
static unsigned char draw_stack[0x4000] __attribute__((aligned(16)));

static int vblank_handler(int cause) {
    (void)cause;
    ++vcount;
    iSignalSema(vsema);
    return 0;
}
static int dma_handler(int channel) {
    if (channel == 2) ++dma_done;
    return 0;
}
static void alarm_handler(int id, unsigned short time, void* common) {
    (void)id; (void)time; (void)common;
    iWakeupThread(main_tid);
}

static u32* qw(u32* p, u32 a, u32 b, u32 c, u32 d) { p[0] = a; p[1] = b; p[2] = c; p[3] = d; return p + 4; }

/* One column (frame f): IMAGE transfer of STRIPE x H pixels at x = f * STRIPE. */
static void upload(u32 f) {
    for (u32 y = 0; y < H; ++y)
        for (u32 x = 0; x < STRIPE; ++x) stripe[y * STRIPE + x] = colour(f, y);
    u32 nqw = STRIPE * H / 4;
    u32* p = chain;
    p = qw(p, 6 | 1u << 28, 0, 0, 0);                           /* DMAtag cnt */
    p = qw(p, 4, 0x10000000u, 0xe, 0);                          /* GIFtag A+D x4 */
    p = qw(p, 0, 0 | 4u << 16, 0x50, 0);                        /* BITBLTBUF: DBP 0, DBW 4, PSMCT32 */
    p = qw(p, 0, f * STRIPE, 0x51, 0);                          /* TRXPOS: destination (f * 8, 0) */
    p = qw(p, STRIPE, H, 0x52, 0);                              /* TRXREG */
    p = qw(p, 0, 0, 0x53, 0);                                   /* TRXDIR: host -> local */
    p = qw(p, nqw | 0x8000u, 0x08000000u, 0, 0);                /* GIFtag IMAGE, EOP */
    p = qw(p, nqw, (u32)(unsigned long)stripe & 0x1fffffffu, 0, 0); /* DMAtag refe (ID 0): data, end of chain */
    FlushCache(0);
    /* a few blocks after the service (whose event point would otherwise
     * deliver the DMAC interrupt): only the store below may do it */
    for (volatile u32 spin = 0; spin < 4; ++spin) {
    }
    REG(D2_QWC) = 0;
    REG(D2_TADR) = (u32)(unsigned long)chain & 0x1fffffffu;
    u32 d0 = dma_done;
    REG(D2_CHCR) = 0x105;
    while (REG(D2_CHCR) & 0x100) {
    }
    for (u32 spin = 0; dma_done == d0 && spin < 16; ++spin) {
    }
    if (dma_done == d0) ++dma_late;
}

static void draw_thread(void* arg) {
    (void)arg;
    order[norder++] = 'D';
    for (u32 f = 0; f < FRAMES; ++f) {
        WaitSema(vsema);
        frame_at[f] = vcount;
        upload(f);
    }
    SignalSema(done_sema);
}

int main(void) {
    u32 fail = 0;
    SetGsCrt(0, 2, 0); /* non-interlaced NTSC */
    REG(GS_CSR) = 0x200;
    main_tid = (int)GetThreadId();
    ChangeThreadPriority(main_tid, 64);

    struct sema_param sp = {0, 1, 0, 0, 0, 0};
    vsema = (int)CreateSema(&sp);
    done_sema = (int)CreateSema(&sp);
    if (vsema <= 0 || done_sema <= 0) fail |= 1;
    if (AddIntcHandler(2, vblank_handler, 0, 0) <= 0) fail |= 1;
    if (AddDmacHandler(2, dma_handler, 0, 0) <= 0) fail |= 1;
    EnableIntc(2);
    EnableDmac(2);

    /* 1. busy polling of CSR.VSINT: the guest clock advances with the loop */
    REG(GS_CSR) = 8;
    u32 polls = 0, v0 = vcount;
    while (!(REG(GS_CSR) & 8)) ++polls;
    if (polls == 0 || vcount != v0 + 1) fail |= 2; /* the handler ran for the same VBLANK */

    /* 1b. same wait with interrupts disabled: the handler is held, then
     * delivered as soon as ei is executed (EE encodings of di / ei) */
    __asm__ volatile(".word 0x42000039" ::: "memory"); /* di */
    REG(GS_CSR) = 8;
    v0 = vcount;
    while (!(REG(GS_CSR) & 8)) {
    }
    u32 held = vcount - v0;
    __asm__ volatile(".word 0x42000038" ::: "memory"); /* ei */
    for (u32 spin = 0; vcount == v0 && spin < 16; ++spin) {
    }
    if (held != 0 || vcount != v0 + 1) fail |= 64;

    /* 2. alarm: about 1000 lines = 3.8 fields, measured by the timers */
    REG(T_COUNT(0)) = 0; REG(T_MODE(0)) = 0xc82;       /* bus / 256, count, clear both flags */
    REG(T_COUNT(1)) = 0; REG(T_MODE(1)) = 0x83;        /* H-BLANK */
    REG(T_COMP(2)) = 999; REG(T_COUNT(2)) = 0; REG(T_MODE(2)) = 0xc1; /* bus / 16, ZRET */
    REG(T_COUNT(3)) = 0x1234; REG(T_MODE(3)) = 0x2;    /* not counting */
    v0 = vcount;
    SetAlarm(1000, alarm_handler, 0);
    if (SleepThread() != main_tid) fail |= 4;
    u32 slept = vcount - v0;
    if (slept < 3 || slept > 4) fail |= 4;
    u32 t0 = REG(T_COUNT(0)), t1 = REG(T_COUNT(1)), t2 = REG(T_COUNT(2)), t3 = REG(T_COUNT(3));
    /* 1000 lines = 18 743 296 EE cycles (NTSC) = 36 607.99 ticks of bus / 256 */
    if (t0 < 36606 || t0 > 36612) fail |= 256;
    if (t1 < 1000 || t1 > 1001) fail |= 256;
    if (t2 > 999 || t3 != 0x1234) fail |= 256;
    if (REG(T_MODE(0)) != 0x82 || REG(T_MODE(1)) != 0x83 || REG(T_COMP(2)) != 999) fail |= 256;
    u32 a = REG(T_COUNT(0));
    for (volatile u32 spin = 0; spin < 2000; ++spin) {
    }
    if (REG(T_COUNT(0)) == a || REG(T_COUNT(3)) != 0x1234) fail |= 256; /* t0 runs on, t3 stays */

    /* 3. drawing thread (priority 10 < 64: runs as soon as it is ready) */
    struct thread_param tp = {0, (void*)draw_thread, draw_stack, sizeof draw_stack, 0, 10, 0, 0, 0};
    __asm__ volatile("move %0, $28" : "=r"(tp.gp));
    int t = (int)CreateThread(&tp);
    if (t <= 0) fail |= 8;
    StartThread(t, 0);
    order[norder++] = 'M'; /* after the thread started and blocked on its first WaitSema */
    WaitSema(done_sema);
    if (order[0] != 'D' || order[1] != 'M') fail |= 8;
    for (u32 f = 1; f < FRAMES; ++f)
        if (frame_at[f] != frame_at[0] + f) fail |= 16; /* one column per field, none skipped */
    if (dma_done != FRAMES) fail |= 32;
    if (dma_late) fail |= 128;

    REG(GS_PMODE) = 0xff25; REG(GS_PMODE + 4) = 0;
    REG(GS_DISPFB1) = 4u << 9; REG(GS_DISPFB1 + 4) = 0;
    REG(GS_DISPLAY1) = 9u << 23; REG(GS_DISPLAY1 + 4) = 2559 | 223u << 12;
    out("vsync: frames=");
    out_dec(FRAMES);
    out(" fields=");
    out_dec(vcount);
    out(" polls>0=");
    out_dec(polls > 0);
    out(" alarm_fields=");
    out_dec(slept);
    out(" t0=");
    out_dec(t0);
    out(" t1=");
    out_dec(t1);
    out(" dma=");
    out_dec(dma_done);
    out(" fail=");
    out_dec(fail);
    out("\n");
    return (int)fail;
}
#endif
