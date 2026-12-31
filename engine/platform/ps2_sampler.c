/* FR : echantillonneur de profilage du processus hote (DEC-124). */
/* See ps2_sampler.h. */
#if defined(__linux__) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE
#endif
#include "platform/ps2_sampler.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* (thread, address) -> count, open addressing; filled by the sampler's
 * own thread only */
#define TAB_BITS 18u
#define TAB_SIZE (1u << TAB_BITS)
typedef struct {
    uint64_t pc;
    uint64_t from; /* caller of a C library function (ARM64), or 0 */
    uint32_t tid;
    uint32_t count;
} Slot;
static Slot* tab;
static uint64_t lost, taken;
static char out_path[1024];

static void count(uint32_t tid, uint64_t pc, uint64_t from) {
    uint64_t h = (pc ^ from << 20 ^ ((uint64_t)tid << 40)) * 0x9e3779b97f4a7c15ull;
    for (uint32_t i = 0, k = (uint32_t)(h >> (64 - TAB_BITS)); i < 64; ++i, k = (k + 1u) & (TAB_SIZE - 1u)) {
        Slot* s = &tab[k];
        if (s->count && (s->pc != pc || s->from != from || s->tid != tid)) continue;
        s->pc = pc;
        s->from = from;
        s->tid = tid;
        ++s->count;
        ++taken;
        return;
    }
    ++lost;
}

static void write_modules(FILE* f); /* per system, below */
static void write_threads(FILE* f);

static void dump(void) {
    char tmp[1040];
    snprintf(tmp, sizeof tmp, "%s.tmp", out_path);
    FILE* f = fopen(tmp, "w");
    if (!f) return;
#if defined(_WIN32)
    fprintf(f, "ps2-sampler 1 windows\n");
#else
    fprintf(f, "ps2-sampler 1 linux\n");
#endif
    fprintf(f, "taken %llu lost %llu\n", (unsigned long long)taken, (unsigned long long)lost);
    write_modules(f);
    write_threads(f);
    for (uint32_t i = 0; i < TAB_SIZE; ++i)
        if (tab[i].count) fprintf(f, "s %u %llx %u %llx\n", tab[i].tid, (unsigned long long)tab[i].pc, tab[i].count, (unsigned long long)tab[i].from);
    fclose(f);
    remove(out_path); /* Windows: rename does not replace */
    rename(tmp, out_path);
}

#if defined(__linux__)
/* Linux / Android: a CPU-time timer per thread (1 ms of the thread's own
 * running time) sends it SIGPROF: a waiting thread is never woken, its
 * waits are not cut short. The handler only stores the address. */
#include <dirent.h>
#include <dlfcn.h>
#include <errno.h>
#include <pthread.h>
#include <signal.h>
#include <stdatomic.h>
#include <sys/syscall.h>
#include <time.h>
#include <ucontext.h>
#include <unistd.h>

#ifndef sigev_notify_thread_id
#define sigev_notify_thread_id _sigev_un._tid
#endif

#define RING 65536u
static uint64_t ring_pc[RING], ring_from[RING];
static uint64_t libc_lo, libc_hi; /* its functions are mostly leaves: the link register is the caller */
static uint32_t ring_tid[RING];
static _Atomic uint32_t ring_head;
static uint32_t ring_tail;
static atomic_int running;
static pthread_t sampler;
static struct {
    pid_t tid;
    timer_t timer;
    char name[20];
} threads[256];
static int nthreads;

static void on_prof(int sig, siginfo_t* si, void* ucv) {
    (void)sig;
    (void)si;
    const int saved = errno;
    ucontext_t* uc = (ucontext_t*)ucv;
    uint64_t pc = 0, from = 0;
#if defined(__x86_64__)
    pc = (uint64_t)uc->uc_mcontext.gregs[REG_RIP];
#elif defined(__aarch64__)
    pc = (uint64_t)uc->uc_mcontext.pc;
    if (pc >= libc_lo && pc < libc_hi) from = (uint64_t)uc->uc_mcontext.regs[30];
#else
    (void)uc;
#endif
    const uint32_t i = atomic_fetch_add(&ring_head, 1u) & (RING - 1u);
    ring_pc[i] = pc;
    ring_from[i] = from;
    ring_tid[i] = (uint32_t)syscall(SYS_gettid);
    errno = saved;
}

static void drain(void) {
    const uint32_t h = atomic_load(&ring_head);
    if (h - ring_tail > RING) { lost += h - ring_tail - RING; ring_tail = h - RING; }
    for (; ring_tail != h; ++ring_tail) count(ring_tid[ring_tail & (RING - 1u)], ring_pc[ring_tail & (RING - 1u)], ring_from[ring_tail & (RING - 1u)]);
}

/* a timer on each thread not seen yet */
static void find_threads(pid_t self) {
    DIR* d = opendir("/proc/self/task");
    if (!d) return;
    struct dirent* e;
    while ((e = readdir(d)) != NULL) {
        const pid_t tid = (pid_t)atoi(e->d_name);
        if (tid <= 0 || tid == self) continue;
        int known = 0;
        for (int i = 0; i < nthreads; ++i) known |= threads[i].tid == tid;
        if (known || nthreads == (int)(sizeof threads / sizeof threads[0])) continue;
        /* the CPU clock of one thread of this process (Linux's encoding,
         * as pthread_getcpuclockid gives it for a pthread) */
        const clockid_t clk = (clockid_t)((~(unsigned)tid << 3) | 6u);
        struct sigevent sev;
        memset(&sev, 0, sizeof sev);
        sev.sigev_notify = SIGEV_THREAD_ID;
        sev.sigev_signo = SIGPROF;
        sev.sigev_notify_thread_id = tid;
        timer_t t;
        if (timer_create(clk, &sev, &t) != 0) continue;
        struct itimerspec it = {{0, 1000000}, {0, 1000000}};
        timer_settime(t, 0, &it, NULL);
        threads[nthreads].tid = tid;
        threads[nthreads].timer = t;
        threads[nthreads].name[0] = 0;
        char p[64];
        snprintf(p, sizeof p, "/proc/self/task/%d/comm", (int)tid);
        FILE* f = fopen(p, "r");
        if (f) {
            if (fgets(threads[nthreads].name, sizeof threads[nthreads].name, f)) threads[nthreads].name[strcspn(threads[nthreads].name, "\n ")] = 0;
            fclose(f);
        }
        ++nthreads;
    }
    closedir(d);
}

static void write_modules(FILE* f) {
    FILE* m = fopen("/proc/self/maps", "r");
    if (!m) return;
    char line[1200];
    while (fgets(line, sizeof line, m)) {
        char perms[8] = "";
        if (sscanf(line, "%*s %7s", perms) == 1 && strchr(perms, 'x')) fprintf(f, "map %s", line);
    }
    fclose(m);
}

static void write_threads(FILE* f) {
    for (int i = 0; i < nthreads; ++i) fprintf(f, "thread %d %s\n", (int)threads[i].tid, threads[i].name[0] ? threads[i].name : "?");
}

static void* sampler_main(void* arg) {
    (void)arg;
    const pid_t self = (pid_t)syscall(SYS_gettid);
    for (int tick = 1; atomic_load(&running); ++tick) {
        find_threads(self);
        struct timespec ts = {0, 100000000};
        nanosleep(&ts, NULL);
        drain();
        if (tick % 20 == 0) dump();
    }
    return NULL;
}

int ps2_sampler_start(const char* path) {
    if (tab || !path || !*path) return 0;
    tab = (Slot*)calloc(TAB_SIZE, sizeof *tab);
    if (!tab) return 0;
    snprintf(out_path, sizeof out_path, "%s", path);
    Dl_info li;
    if (dladdr((void*)(uintptr_t)&memcpy, &li) && li.dli_fbase) { /* code within 2 MiB of its base */
        libc_lo = (uint64_t)(uintptr_t)li.dli_fbase;
        libc_hi = libc_lo + 0x200000u;
    }
    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_sigaction = on_prof;
    sa.sa_flags = SA_SIGINFO | SA_RESTART;
    sigemptyset(&sa.sa_mask);
    if (sigaction(SIGPROF, &sa, NULL) != 0) return 0;
    atomic_store(&running, 1);
    if (pthread_create(&sampler, NULL, sampler_main, NULL) != 0) { atomic_store(&running, 0); return 0; }
    return 1;
}

void ps2_sampler_stop(void) {
    if (!tab || !atomic_load(&running)) return;
    atomic_store(&running, 0);
    pthread_join(sampler, NULL);
    for (int i = 0; i < nthreads; ++i) timer_delete(threads[i].timer);
    drain();
    dump();
}

#elif defined(_WIN32)
/* Windows: each thread that ran since the last look (its cycle count
 * moved) is suspended, its instruction address read, then resumed. Nothing
 * is allocated or locked while a thread is suspended (it may hold the
 * heap's lock). */
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <tlhelp32.h>
#ifndef PSAPI_VERSION
#define PSAPI_VERSION 2 /* K32* functions of kernel32: no psapi.dll */
#endif
#include <psapi.h>

static HANDLE sampler;
static volatile LONG running;
static struct {
    DWORD tid;
    HANDLE h;
    ULONG64 cycles;
} threads[256];
static int nthreads;

static void find_threads(DWORD self) {
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    if (snap == INVALID_HANDLE_VALUE) return;
    THREADENTRY32 te;
    te.dwSize = sizeof te;
    const DWORD pid = GetCurrentProcessId();
    for (BOOL ok = Thread32First(snap, &te); ok; ok = Thread32Next(snap, &te)) {
        if (te.th32OwnerProcessID != pid || te.th32ThreadID == self) continue;
        int known = 0;
        for (int i = 0; i < nthreads; ++i) known |= threads[i].tid == te.th32ThreadID;
        if (known || nthreads == (int)(sizeof threads / sizeof threads[0])) continue;
        HANDLE h = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION, FALSE, te.th32ThreadID);
        if (!h) continue;
        threads[nthreads].tid = te.th32ThreadID;
        threads[nthreads].h = h;
        threads[nthreads].cycles = 0;
        ++nthreads;
    }
    CloseHandle(snap);
}

static void sample_all(void) {
    for (int i = 0; i < nthreads; ++i) {
        ULONG64 cyc = 0;
        /* waiting: not counted. Reading a thread's context runs a little
         * of the system's code in that thread (measured: every thread of a
         * run counted at every look), so a thread counts as running only
         * past 100,000 cycles (about 0.05 ms) since the last look */
        if (!QueryThreadCycleTime(threads[i].h, &cyc) || cyc - threads[i].cycles < 100000u) continue;
        threads[i].cycles = cyc;
        if (SuspendThread(threads[i].h) == (DWORD)-1) continue;
        CONTEXT ctx;
        memset(&ctx, 0, sizeof ctx);
        ctx.ContextFlags = CONTEXT_CONTROL;
        uint64_t pc = 0;
        if (GetThreadContext(threads[i].h, &ctx)) {
#if defined(_M_ARM64) || defined(__aarch64__)
            pc = (uint64_t)ctx.Pc;
#else
            pc = (uint64_t)ctx.Rip;
#endif
        }
        ResumeThread(threads[i].h);
        QueryThreadCycleTime(threads[i].h, &threads[i].cycles); /* the look itself not counted */
        if (pc) count((uint32_t)threads[i].tid, pc, 0);
    }
}

static void write_modules(FILE* f) {
    HMODULE mods[512];
    DWORD need = 0;
    if (!K32EnumProcessModules(GetCurrentProcess(), mods, sizeof mods, &need)) return;
    const DWORD n = need / sizeof mods[0] < 512 ? need / sizeof mods[0] : 512;
    for (DWORD i = 0; i < n; ++i) {
        MODULEINFO mi;
        char name[MAX_PATH];
        if (!K32GetModuleInformation(GetCurrentProcess(), mods[i], &mi, sizeof mi)) continue;
        if (!GetModuleFileNameA(mods[i], name, sizeof name)) continue;
        fprintf(f, "module %llx %lx %s\n", (unsigned long long)(uintptr_t)mi.lpBaseOfDll, (unsigned long)mi.SizeOfImage, name);
    }
}

static void write_threads(FILE* f) {
    for (int i = 0; i < nthreads; ++i) fprintf(f, "thread %lu ?\n", (unsigned long)threads[i].tid);
}

static DWORD WINAPI sampler_main(LPVOID arg) {
    (void)arg;
    const DWORD self = GetCurrentThreadId();
    /* 1 ms waits (the default timer ticks every 15.6 ms) */
    HANDLE timer = CreateWaitableTimerExW(NULL, NULL, 0x00000002 /* CREATE_WAITABLE_TIMER_HIGH_RESOLUTION */, TIMER_ALL_ACCESS);
    if (!timer) timer = CreateWaitableTimerW(NULL, FALSE, NULL);
    for (int tick = 0; InterlockedCompareExchange(&running, 1, 1); ++tick) {
        if (tick % 100 == 0) find_threads(self);
        sample_all();
        if (tick % 2000 == 1999) dump();
        LARGE_INTEGER due;
        due.QuadPart = -10000; /* 1 ms, relative */
        if (timer && SetWaitableTimer(timer, &due, 0, NULL, NULL, FALSE)) WaitForSingleObject(timer, 10);
        else Sleep(1);
    }
    if (timer) CloseHandle(timer);
    return 0;
}

int ps2_sampler_start(const char* path) {
    if (tab || !path || !*path) return 0;
    tab = (Slot*)calloc(TAB_SIZE, sizeof *tab);
    if (!tab) return 0;
    snprintf(out_path, sizeof out_path, "%s", path);
    InterlockedExchange(&running, 1);
    sampler = CreateThread(NULL, 0, sampler_main, NULL, 0, NULL);
    if (!sampler) { InterlockedExchange(&running, 0); return 0; }
    return 1;
}

void ps2_sampler_stop(void) {
    if (!tab || !sampler) return;
    InterlockedExchange(&running, 0);
    WaitForSingleObject(sampler, INFINITE);
    CloseHandle(sampler);
    sampler = NULL;
    for (int i = 0; i < nthreads; ++i) CloseHandle(threads[i].h);
    dump();
}

#else
static void write_modules(FILE* f) { (void)f; }
static void write_threads(FILE* f) { (void)f; }
int ps2_sampler_start(const char* path) {
    (void)path;
    (void)count;
    (void)dump;
    return 0;
}
void ps2_sampler_stop(void) {}
#endif
