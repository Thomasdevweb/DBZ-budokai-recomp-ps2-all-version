/* Diagnostic log (DEC-147): see ps2_debug.h. */
#if !defined(_WIN32) && !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L /* strict C (Linux): localtime_r, strnlen, clock_gettime clocks, sigaction */
#endif
#include "platform/ps2_debug.h"

#include "platform/ps2_thread.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#ifdef __ANDROID__
#include <android/log.h>
#include <jni.h>
#endif
#ifdef _WIN32
#include <direct.h>
#include <windows.h>
#include <psapi.h>
#include <tlhelp32.h>
#include <dbghelp.h> /* types only: MiniDumpWriteDump is looked up */
#else
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

int ps2_debug_mode_ = PS2_DBG_OFF;
int ps2_debug_min_level_ = PS2_LOG_LEVELS;

enum { SLOTS = 2048, TEXT = 368, HISTORY = 128, INFOS = 24, PATH = 1024 };

enum { LIVE = 0xff }; /* slot channel of a live.csv line */
typedef struct Slot {
    uint8_t channel, level;
    char text[TEXT];
} Slot;

static const char* const level_name[PS2_LOG_LEVELS] = {"TRACE", "DEBUG", "INFO", "WARNING", "ERROR", "CRITICAL"};
static const char* const channel_name[PS2_LOG_CHANNELS] = {"general", "graphics", "audio", "memory", "performance"};
static const char* const channel_file[PS2_LOG_CHANNELS] = {NULL, "graphics.log", "audio.log", "memory.log", "performance.log"};

static struct {
    Ps2Mutex lock;
    Ps2Cond wake;
    Ps2Thread writer;
    Slot* ring;
    uint32_t head, count; /* head: oldest queued slot */
    int quit, running;
    FILE* all;
    FILE* live;
    FILE* channel[PS2_LOG_CHANNELS];
    int mode; /* mode chosen at start (ps2_debug_set_mode returns to it) */
    char dir[PATH];
    uint64_t start_ns;
    Ps2DebugCounts counts;
    char info_key[INFOS][48], info_value[INFOS][160];
    int infos;
    /* frame report summary */
    uint64_t periods, late, stalls, black, gaps;
    double fps_min, fps_sum, rss_peak, private_peak;
} g;

/* Last lines for the crash handler: written under the lock, read without it. */
static char history[HISTORY][TEXT];
static volatile uint32_t history_next;
static char crash_path[PATH + 16];

/* ---- time and folders ------------------------------------------------------ */
static void wall_clock(char* out, size_t n) {
    struct tm tm;
    long ms;
#ifdef _WIN32
    SYSTEMTIME st;
    GetLocalTime(&st);
    snprintf(out, n, "%04u-%02u-%02u %02u:%02u:%02u.%03u", st.wYear % 10000u, st.wMonth % 100u, st.wDay % 100u,
             st.wHour % 100u, st.wMinute % 100u, st.wSecond % 100u, st.wMilliseconds % 1000u);
    (void)tm;
    (void)ms;
#else
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    time_t t = ts.tv_sec;
    localtime_r(&t, &tm);
    ms = ts.tv_nsec / 1000000;
    snprintf(out, n, "%04d-%02d-%02d %02d:%02d:%02d.%03ld", tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday, tm.tm_hour,
             tm.tm_min, tm.tm_sec, ms);
#endif
}

static int make_dir(const char* d) {
#ifdef _WIN32
    if (_mkdir(d) == 0) return 0;
    DWORD a = GetFileAttributesA(d);
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY) ? 0 : -1;
#else
    if (mkdir(d, 0755) == 0 || errno == EEXIST) return 0;
    return -1;
#endif
}

static FILE* open_in(const char* name, const char* mode) {
    char p[PATH + 64];
    snprintf(p, sizeof p, "%s/%s", g.dir, name);
    return fopen(p, mode);
}

static const char* base_name(const char* f) {
    const char* b = f;
    for (const char* s = f; *s; ++s)
        if (*s == '/' || *s == '\\') b = s + 1;
    return b;
}

/* ---- crash handler --------------------------------------------------------- */
#ifdef _WIN32
/* ISSUE-148: the call stacks of the threads at the fault, written into
 * crash.log after the last messages (static: no allocation in the handler) */
static char stacks[48 * 1024];
static size_t stacks_n;
#endif
static void write_crash(const char* what) {
    if (!crash_path[0]) return;
#ifdef _WIN32
    FILE* f = fopen(crash_path, "w");
    if (!f) return;
    fprintf(f, "crash: %s\nlast messages (oldest first):\n", what);
    const uint32_t next = history_next;
    for (uint32_t i = 0; i < HISTORY; ++i) {
        const char* l = history[(next + i) % HISTORY];
        if (l[0]) fprintf(f, "%s\n", l);
    }
    if (stacks_n) fprintf(f, "threads (module+offset, innermost first):\n%s", stacks);
    fclose(f);
#else
    /* signal context: open/write only */
    int fd = open(crash_path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) return;
    ssize_t r = write(fd, "crash: ", 7);
    r = write(fd, what, strlen(what));
    r = write(fd, "\nlast messages (oldest first):\n", 31);
    const uint32_t next = history_next;
    for (uint32_t i = 0; i < HISTORY; ++i) {
        const char* l = history[(next + i) % HISTORY];
        size_t n = strnlen(l, TEXT);
        if (n) {
            r = write(fd, l, n);
            r = write(fd, "\n", 1);
        }
    }
    (void)r;
    close(fd);
#endif
}

#ifdef _WIN32
static volatile LONG faults; /* first-chance faults seen (some may be handled) */
static char dump_path[PATH + 16];
typedef BOOL(WINAPI* MiniDumpFn)(HANDLE, DWORD, HANDLE, MINIDUMP_TYPE, PMINIDUMP_EXCEPTION_INFORMATION, PMINIDUMP_USER_STREAM_INFORMATION,
                                 PMINIDUMP_CALLBACK_INFORMATION);
static MiniDumpFn mini_dump; /* dbghelp.dll, loaded at start (not in the handler) */
typedef HRESULT(WINAPI* GetDescFn)(HANDLE, PWSTR*);
static GetDescFn get_desc;

static void stacks_add(const char* fmt, ...) {
    if (stacks_n >= sizeof stacks - 1) return;
    va_list a;
    va_start(a, fmt);
    int n = vsnprintf(stacks + stacks_n, sizeof stacks - stacks_n, fmt, a);
    va_end(a);
    if (n > 0) stacks_n = stacks_n + (size_t)n < sizeof stacks ? stacks_n + (size_t)n : sizeof stacks - 1;
}

/* one stack, unwound with the modules' unwind tables (x86-64) */
static void walk(CONTEXT c) {
#if defined(_M_X64) || defined(__x86_64__)
    for (int i = 0; i < 40 && c.Rip; ++i) {
        const DWORD64 pc = c.Rip;
        HMODULE h = NULL;
        char mod[MAX_PATH] = "?";
        if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)(uintptr_t)pc, &h))
            GetModuleFileNameA(h, mod, sizeof mod);
        stacks_add("  #%-2d %s+0x%llx\n", i, base_name(mod), (unsigned long long)(pc - (DWORD64)(uintptr_t)h));
        if (!h) break; /* outside any module (generated or lost): no unwind data */
        DWORD64 base = 0;
        PRUNTIME_FUNCTION fn = RtlLookupFunctionEntry(pc, &base, NULL);
        if (!fn) { /* leaf function: the return address on top of the stack */
            if (!c.Rsp) break;
            c.Rip = *(DWORD64*)(uintptr_t)c.Rsp;
            c.Rsp += 8;
        } else {
            PVOID data = NULL;
            DWORD64 frame = 0;
            RtlVirtualUnwind(UNW_FLAG_NHANDLER, base, pc, fn, &c, &data, &frame, NULL);
        }
    }
#else
    (void)c;
    stacks_add("  (unwinding written for x86-64 only)\n");
#endif
}

/* the faulting thread's stack, then every other named thread's, suspended
 * while it is read (the game's threads are named: ps2_thread_name) */
static void capture_stacks(const CONTEXT* fault) {
    stacks_n = 0;
    stacks[0] = 0;
    const DWORD self = GetCurrentThreadId(), pid = GetCurrentProcessId();
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    for (int pass = 0; pass < 2; ++pass) {
        THREADENTRY32 te;
        te.dwSize = sizeof te;
        for (BOOL ok = snap != INVALID_HANDLE_VALUE && Thread32First(snap, &te); ok; ok = Thread32Next(snap, &te)) {
            if (te.th32OwnerProcessID != pid || (pass == 0) != (te.th32ThreadID == self)) continue;
            HANDLE t = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_LIMITED_INFORMATION, FALSE, te.th32ThreadID);
            if (!t) continue;
            char name[64] = "";
            PWSTR w = NULL;
            if (get_desc && SUCCEEDED(get_desc(t, &w)) && w) {
                WideCharToMultiByte(CP_UTF8, 0, w, -1, name, sizeof name, NULL, NULL);
                LocalFree(w);
            }
            if (pass == 0) {
                stacks_add("thread %lu \"%s\" (faulting)\n", (unsigned long)te.th32ThreadID, name);
                walk(*fault);
            } else if (name[0]) {
                CONTEXT c;
                memset(&c, 0, sizeof c);
                c.ContextFlags = CONTEXT_FULL;
                if (SuspendThread(t) != (DWORD)-1) {
                    if (GetThreadContext(t, &c)) {
                        stacks_add("thread %lu \"%s\"\n", (unsigned long)te.th32ThreadID, name);
                        walk(c);
                    }
                    ResumeThread(t);
                }
            }
            CloseHandle(t);
        }
    }
    if (snap != INVALID_HANDLE_VALUE) CloseHandle(snap);
}

/* crash.dmp next to crash.log (threads, their stacks and registers) */
static void write_dump(EXCEPTION_POINTERS* e) {
    if (!mini_dump || !dump_path[0]) return;
    HANDLE f = CreateFileA(dump_path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE) return;
    MINIDUMP_EXCEPTION_INFORMATION info; /* (4-byte packing in dbghelp.h) */
    info.ThreadId = GetCurrentThreadId();
    info.ExceptionPointers = e;
    info.ClientPointers = FALSE;
    const MINIDUMP_TYPE kind = (MINIDUMP_TYPE)(MiniDumpWithThreadInfo | MiniDumpWithIndirectlyReferencedMemory);
    if (!mini_dump(GetCurrentProcess(), GetCurrentProcessId(), f, kind, &info, NULL, NULL)) {
        CloseHandle(f);
        DeleteFileA(dump_path);
        return;
    }
    CloseHandle(f);
}
/* Vectored: runs before any frame handler, so also for a fault the last-resort
 * filter never sees (ISSUE-141: the exit crash is one). The file is removed at
 * a normal end (ps2_debug_shutdown), where the fault was handled after all. */
static LONG WINAPI on_fault(EXCEPTION_POINTERS* e) {
    const DWORD code = e->ExceptionRecord->ExceptionCode;
    if (code != EXCEPTION_ACCESS_VIOLATION && code != EXCEPTION_STACK_OVERFLOW && code != EXCEPTION_ILLEGAL_INSTRUCTION &&
        code != EXCEPTION_INT_DIVIDE_BY_ZERO && code != EXCEPTION_PRIV_INSTRUCTION && code != EXCEPTION_IN_PAGE_ERROR)
        return EXCEPTION_CONTINUE_SEARCH;
    if (InterlockedIncrement(&faults) > 8) return EXCEPTION_CONTINUE_SEARCH; /* first ones only */
    char what[MAX_PATH + 200], mod[MAX_PATH] = "?";
    HMODULE h = NULL;
    void* at = e->ExceptionRecord->ExceptionAddress;
    if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)at, &h))
        GetModuleFileNameA(h, mod, sizeof mod);
    snprintf(what, sizeof what, "exception 0x%08lx at %p (%s+0x%llx), thread %lu%s%s", (unsigned long)code, at, mod,
             (unsigned long long)((uintptr_t)at - (uintptr_t)h), (unsigned long)GetCurrentThreadId(),
             code == EXCEPTION_ACCESS_VIOLATION ? (e->ExceptionRecord->ExceptionInformation[0] ? ", write to " : ", read of ") : "",
             "");
    if (code == EXCEPTION_ACCESS_VIOLATION) {
        size_t n = strlen(what);
        snprintf(what + n, sizeof what - n, "%p", (void*)e->ExceptionRecord->ExceptionInformation[1]);
    }
    if (faults == 1) capture_stacks(e->ContextRecord); /* the first fault only: the later ones follow from it */
    write_crash(what);
    if (faults == 1) write_dump(e);
    return EXCEPTION_CONTINUE_SEARCH;
}
#else
static void on_signal(int sig) {
    write_crash(sig == SIGSEGV ? "SIGSEGV" : sig == SIGBUS ? "SIGBUS" : sig == SIGILL ? "SIGILL" : sig == SIGFPE ? "SIGFPE" : "SIGABRT");
    signal(sig, SIG_DFL);
    raise(sig);
}
#endif

/* ---- writer thread --------------------------------------------------------- */
static void writer_main(void* arg) {
    (void)arg;
    ps2_thread_name("ps2 log writer");
    Slot* batch = (Slot*)malloc(64 * sizeof(Slot));
    if (!batch) return;
    for (;;) {
        ps2_mutex_lock(&g.lock);
        while (!g.count && !g.quit) ps2_cond_wait(&g.wake, &g.lock);
        if (!g.count && g.quit) {
            ps2_mutex_unlock(&g.lock);
            break;
        }
        uint32_t n = g.count < 64 ? g.count : 64;
        for (uint32_t i = 0; i < n; ++i) batch[i] = g.ring[(g.head + i) % SLOTS];
        g.head = (g.head + n) % SLOTS;
        g.count -= n;
        ps2_mutex_unlock(&g.lock);
        for (uint32_t i = 0; i < n; ++i) {
            if (batch[i].channel == LIVE) {
                if (g.live) {
                    fputs(batch[i].text, g.live);
                    fputc('\n', g.live);
                }
                continue;
            }
#ifdef __ANDROID__
            if (batch[i].level >= PS2_LOG_WARNING) /* also in Logcat (adb logcat -s ps2game) */
                __android_log_write(batch[i].level >= PS2_LOG_ERROR ? ANDROID_LOG_ERROR : ANDROID_LOG_WARN, "ps2game", batch[i].text);
#endif
            fputs(batch[i].text, g.all);
            fputc('\n', g.all);
            FILE* c = g.channel[batch[i].channel];
            if (c) {
                fputs(batch[i].text, c);
                fputc('\n', c);
            }
        }
        fflush(g.all);
        if (g.live) fflush(g.live);
        for (int c = 0; c < PS2_LOG_CHANNELS; ++c)
            if (g.channel[c]) fflush(g.channel[c]);
        ps2_mutex_lock(&g.lock);
        g.counts.written += n;
        ps2_mutex_unlock(&g.lock);
    }
    free(batch);
}

/* ---- public ------------------------------------------------------------------ */
int ps2_debug_parse_mode(const char* s) {
    if (!s) return -1;
    if (!strcmp(s, "off") || !strcmp(s, "0")) return PS2_DBG_OFF;
    if (!strcmp(s, "light") || !strcmp(s, "1")) return PS2_DBG_LIGHT;
    if (!strcmp(s, "full") || !strcmp(s, "2")) return PS2_DBG_FULL;
    return -1;
}

int ps2_debug_init(int mode, const char* dir) {
    if (mode == PS2_DBG_OFF || g.running) return mode == PS2_DBG_OFF ? 0 : -1;
    if (!dir || !*dir || strlen(dir) >= PATH - 32) return -1;
    memset(&g, 0, sizeof g);
    snprintf(g.dir, sizeof g.dir, "%s", dir);
    if (make_dir(g.dir) != 0) return -1;
    g.ring = (Slot*)calloc(SLOTS, sizeof(Slot));
    g.all = open_in("debug.log", "w");
    if (!g.ring || !g.all) {
        if (g.all) fclose(g.all);
        free(g.ring);
        g.ring = NULL;
        g.all = NULL;
        return -1;
    }
    for (int c = 0; c < PS2_LOG_CHANNELS; ++c)
        if (channel_file[c]) g.channel[c] = open_in(channel_file[c], "w");
    g.live = open_in("live.csv", "w");
    if (g.live) fprintf(g.live, "%s\n", PS2_DEBUG_LIVE_HEADER);
    g.mode = mode;
    snprintf(crash_path, sizeof crash_path, "%s/crash.log", g.dir);
#ifdef _WIN32
    snprintf(dump_path, sizeof dump_path, "%s/crash.dmp", g.dir);
    if (!mini_dump) {
        HMODULE dh = LoadLibraryA("dbghelp.dll");
        if (dh) { FARPROC a = GetProcAddress(dh, "MiniDumpWriteDump"); if (a) memcpy(&mini_dump, &a, sizeof mini_dump); }
    }
    HMODULE k32 = GetModuleHandleA("kernel32.dll");
    if (k32) { FARPROC a = GetProcAddress(k32, "GetThreadDescription"); if (a) memcpy(&get_desc, &a, sizeof get_desc); }
#endif
    ps2_mutex_init(&g.lock);
    ps2_cond_init(&g.wake);
    g.fps_min = 1e9;
    g.start_ns = ps2_now_ns();
    if (!ps2_thread_start(&g.writer, writer_main, NULL)) { /* (named "ps2 log writer" by itself) */
        for (int c = 0; c < PS2_LOG_CHANNELS; ++c)
            if (g.channel[c]) fclose(g.channel[c]);
        if (g.live) fclose(g.live);
        fclose(g.all);
        free(g.ring);
        memset(&g, 0, sizeof g);
        crash_path[0] = 0;
        return -1;
    }
    g.running = 1;
#ifdef _WIN32
    AddVectoredExceptionHandler(1, on_fault);
#else
    signal(SIGSEGV, on_signal);
    signal(SIGBUS, on_signal);
    signal(SIGILL, on_signal);
    signal(SIGFPE, on_signal);
    signal(SIGABRT, on_signal);
#endif
    ps2_debug_min_level_ = mode == PS2_DBG_FULL ? PS2_LOG_TRACE : PS2_LOG_INFO;
    ps2_debug_mode_ = mode;
    return 0;
}

void ps2_debug_log_(int channel, int level, const char* file, const char* func, int line, const char* fmt, ...) {
    if (!g.running) return;
    if ((unsigned)channel >= PS2_LOG_CHANNELS) channel = PS2_LOG_GENERAL;
    if ((unsigned)level >= PS2_LOG_LEVELS) level = PS2_LOG_CRITICAL;
    char text[TEXT], when[32];
    wall_clock(when, sizeof when);
    int n = snprintf(text, sizeof text, "%s [%s] [%s] %s:%d %s: ", when, level_name[level], channel_name[channel],
                     base_name(file), line, func);
    if (n < 0) return;
    if ((size_t)n < sizeof text) {
        va_list ap;
        va_start(ap, fmt);
        vsnprintf(text + n, sizeof text - (size_t)n, fmt, ap);
        va_end(ap);
    }
    size_t len = strlen(text);
    while (len && (text[len - 1] == '\n' || text[len - 1] == '\r')) text[--len] = 0;
    ps2_mutex_lock(&g.lock);
    if (!g.running) { /* shut down meanwhile (another thread) */
        ps2_mutex_unlock(&g.lock);
        return;
    }
    ++g.counts.by_level[level];
    ++g.counts.by_channel[channel];
    memcpy(history[history_next % HISTORY], text, len + 1);
    history_next = (history_next + 1) % HISTORY;
    if (g.count == SLOTS) {
        ++g.counts.dropped; /* never wait in the game */
    } else {
        Slot* s = &g.ring[(g.head + g.count) % SLOTS];
        s->channel = (uint8_t)channel;
        s->level = (uint8_t)level;
        memcpy(s->text, text, len + 1);
        if (g.count++ == 0) ps2_cond_broadcast(&g.wake);
    }
    ps2_mutex_unlock(&g.lock);
}

void ps2_debug_set_info(const char* key, const char* value) {
    if (!g.running || !key || !value) return;
    ps2_mutex_lock(&g.lock);
    int i = 0;
    while (i < g.infos && strcmp(g.info_key[i], key)) ++i;
    if (i < INFOS) {
        snprintf(g.info_key[i], sizeof g.info_key[i], "%s", key);
        snprintf(g.info_value[i], sizeof g.info_value[i], "%s", value);
        if (i == g.infos) ++g.infos;
    }
    ps2_mutex_unlock(&g.lock);
}

void ps2_debug_period(double fps, uint64_t late, uint64_t stalls, uint64_t black, uint64_t sound_gaps) {
    if (!g.running) return;
    ps2_mutex_lock(&g.lock);
    ++g.periods;
    g.fps_sum += fps;
    if (fps < g.fps_min) g.fps_min = fps;
    g.late += late;
    g.stalls += stalls;
    g.black += black;
    g.gaps += sound_gaps;
    ps2_mutex_unlock(&g.lock);
}

void ps2_debug_memory(double* resident_mib, double* private_mib) {
    double r = 0, p = 0;
#ifdef _WIN32
    PROCESS_MEMORY_COUNTERS_EX m;
    if (K32GetProcessMemoryInfo(GetCurrentProcess(), (PROCESS_MEMORY_COUNTERS*)&m, sizeof m)) {
        r = (double)m.WorkingSetSize / 1048576.0;
        p = (double)m.PrivateUsage / 1048576.0;
    }
#elif defined(__linux__)
    /* VmRSS: resident; RssAnon + VmSwap: private memory in use. Not statm's
     * "data" field: it counts reserved address space (the game reserves many
     * GiB it never touches: 17 GiB "private" read on Android, 2026-12-17) */
    FILE* f = fopen("/proc/self/status", "r");
    if (f) {
        char line[128];
        unsigned long kb, anon = 0, swap = 0;
        while (fgets(line, sizeof line, f)) {
            if (sscanf(line, "VmRSS: %lu", &kb) == 1) r = (double)kb / 1024.0;
            else if (sscanf(line, "RssAnon: %lu", &kb) == 1) anon = kb;
            else if (sscanf(line, "VmSwap: %lu", &kb) == 1) swap = kb;
        }
        p = (double)(anon + swap) / 1024.0;
        fclose(f);
    }
#endif
    if (resident_mib) *resident_mib = r;
    if (private_mib) *private_mib = p;
    if (g.running) {
        ps2_mutex_lock(&g.lock);
        if (r > g.rss_peak) g.rss_peak = r;
        if (p > g.private_peak) g.private_peak = p;
        ps2_mutex_unlock(&g.lock);
    }
}

Ps2DebugCounts ps2_debug_counts(void) {
    Ps2DebugCounts c;
    memset(&c, 0, sizeof c);
    if (!g.running) return c;
    ps2_mutex_lock(&g.lock);
    c = g.counts;
    ps2_mutex_unlock(&g.lock);
    return c;
}

void ps2_debug_set_mode(int mode) {
    if (!g.running) return;
    if (mode == PS2_DBG_OFF) {
        PS2_LOG(PS2_LOG_GENERAL, PS2_LOG_INFO, "diagnostic mode off");
        ps2_debug_mode_ = PS2_DBG_OFF;
        return;
    }
    if (mode != PS2_DBG_LIGHT && mode != PS2_DBG_FULL) mode = g.mode;
    const int was = ps2_debug_mode_;
    ps2_debug_min_level_ = mode == PS2_DBG_FULL ? PS2_LOG_TRACE : PS2_LOG_INFO;
    ps2_debug_mode_ = mode;
    /* the switch is visible in debug.log (the panel's button, DEC-148) */
    if (was != mode) PS2_LOG(PS2_LOG_GENERAL, PS2_LOG_INFO, "diagnostic mode %s", mode == PS2_DBG_FULL ? "full" : "light");
}

void ps2_debug_live(const char* line) {
    if (!g.running || !ps2_debug_mode_ || !line) return;
    ps2_mutex_lock(&g.lock);
    if (g.running && g.count < SLOTS) {
        Slot* s = &g.ring[(g.head + g.count) % SLOTS];
        s->channel = LIVE;
        s->level = PS2_LOG_INFO;
        snprintf(s->text, sizeof s->text, "%s", line);
        if (g.count++ == 0) ps2_cond_broadcast(&g.wake);
    } else if (g.running) {
        ++g.counts.dropped;
    }
    ps2_mutex_unlock(&g.lock);
}

void ps2_debug_process(double* cpu_pct, int* threads) {
    static uint64_t prev_cpu_ns, prev_wall_ns;
    double pct = -1;
    int th = -1;
    uint64_t cpu_ns = 0;
    int have = 0;
#ifdef _WIN32
    FILETIME c, e, k, u;
    if (GetProcessTimes(GetCurrentProcess(), &c, &e, &k, &u)) {
        cpu_ns = (((uint64_t)k.dwHighDateTime << 32 | k.dwLowDateTime) + ((uint64_t)u.dwHighDateTime << 32 | u.dwLowDateTime)) * 100u;
        have = 1;
    }
#elif defined(__linux__)
    struct timespec ts;
    if (clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &ts) == 0) {
        cpu_ns = (uint64_t)ts.tv_sec * 1000000000u + (uint64_t)ts.tv_nsec;
        have = 1;
    }
    FILE* f = fopen("/proc/self/status", "r");
    if (f) {
        char line[128];
        while (fgets(line, sizeof line, f))
            if (!strncmp(line, "Threads:", 8)) {
                th = atoi(line + 8);
                break;
            }
        fclose(f);
    }
#endif
    const uint64_t wall = ps2_now_ns();
    if (have && prev_wall_ns && wall > prev_wall_ns) pct = 100.0 * (double)(cpu_ns - prev_cpu_ns) / (double)(wall - prev_wall_ns);
    if (have) {
        prev_cpu_ns = cpu_ns;
        prev_wall_ns = wall;
    }
    if (cpu_pct) *cpu_pct = pct;
    if (threads) *threads = th;
}

#ifdef __ANDROID__
/* DEC-148: the in-game diagnostic panel (GameActivity) switches the log */
JNIEXPORT void JNICALL Java_org_ps2native_dbzbudokai_GameActivity_nativeSetDiagnostics(JNIEnv* env, jclass cls, jint mode) {
    (void)env;
    (void)cls;
    ps2_debug_set_mode((int)mode);
}
#endif

static void json_string(FILE* f, const char* s) {
    fputc('"', f);
    for (; *s; ++s) {
        const unsigned char ch = (unsigned char)*s;
        if (ch == '"' || ch == '\\') fprintf(f, "\\%c", ch);
        else if (ch < 0x20) fprintf(f, "\\u%04x", ch);
        else fputc(ch, f);
    }
    fputc('"', f);
}

void ps2_debug_shutdown(void) {
    if (!g.running) return;
    ps2_debug_memory(NULL, NULL);
    ps2_debug_mode_ = PS2_DBG_OFF;
    ps2_debug_min_level_ = PS2_LOG_LEVELS;
    ps2_mutex_lock(&g.lock);
    g.running = 0; /* later calls from other threads return */
    g.quit = 1;
    ps2_cond_broadcast(&g.wake);
    ps2_mutex_unlock(&g.lock);
    ps2_thread_join(g.writer); /* writes what is queued */
#ifdef _WIN32
    if (faults) { /* the program got here: the faults were handled */
        remove(crash_path);
        remove(dump_path);
        char n[24];
        snprintf(n, sizeof n, "%ld", (long)faults);
        snprintf(g.info_key[g.infos < INFOS ? g.infos : INFOS - 1], sizeof g.info_key[0], "handled_faults");
        snprintf(g.info_value[g.infos < INFOS ? g.infos : INFOS - 1], sizeof g.info_value[0], "%s", n);
        if (g.infos < INFOS) ++g.infos;
    }
#endif
    FILE* f = open_in("diagnostic_report.json", "w");
    if (f) {
        char when[32];
        wall_clock(when, sizeof when);
        fprintf(f, "{\n  \"written\": ");
        json_string(f, when);
        fprintf(f, ",\n  \"seconds\": %.1f,\n  \"messages\": {", (double)(ps2_now_ns() - g.start_ns) / 1e9);
        for (int l = 0; l < PS2_LOG_LEVELS; ++l)
            fprintf(f, "%s\"%s\": %llu", l ? ", " : "", level_name[l], (unsigned long long)g.counts.by_level[l]);
        fprintf(f, "},\n  \"channels\": {");
        for (int c = 0; c < PS2_LOG_CHANNELS; ++c)
            fprintf(f, "%s\"%s\": %llu", c ? ", " : "", channel_name[c], (unsigned long long)g.counts.by_channel[c]);
        fprintf(f, "},\n  \"dropped\": %llu,\n  \"frames\": {\"periods\": %llu", (unsigned long long)g.counts.dropped,
                (unsigned long long)g.periods);
        if (g.periods)
            fprintf(f, ", \"fps_min\": %.1f, \"fps_mean\": %.1f", g.fps_min, g.fps_sum / (double)g.periods);
        fprintf(f, ", \"late\": %llu, \"stalls\": %llu, \"black\": %llu, \"sound_gaps\": %llu},\n",
                (unsigned long long)g.late, (unsigned long long)g.stalls, (unsigned long long)g.black,
                (unsigned long long)g.gaps);
        fprintf(f, "  \"memory_mib\": {\"resident_peak\": %.1f, \"private_peak\": %.1f},\n  \"info\": {", g.rss_peak,
                g.private_peak);
        for (int i = 0; i < g.infos; ++i) {
            fprintf(f, "%s\n    ", i ? "," : "");
            json_string(f, g.info_key[i]);
            fputs(": ", f);
            json_string(f, g.info_value[i]);
        }
        fprintf(f, "%s}\n}\n", g.infos ? "\n  " : "");
        fclose(f);
    }
    for (int c = 0; c < PS2_LOG_CHANNELS; ++c)
        if (g.channel[c]) fclose(g.channel[c]);
    if (g.live) fclose(g.live);
    g.live = NULL;
    fclose(g.all);
    ps2_mutex_lock(&g.lock);
    free(g.ring);
    g.ring = NULL;
    g.all = NULL;
    memset(g.channel, 0, sizeof g.channel);
    ps2_mutex_unlock(&g.lock);
    /* the lock stays (a thread may still be inside ps2_debug_log_) */
    /* crash_path and history stay: a fault after this point is still written */
}
