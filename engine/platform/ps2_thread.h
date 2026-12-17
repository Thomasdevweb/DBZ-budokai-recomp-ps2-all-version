/* Host threads, mutexes and condition variables (header only).
 *
 * Used by the DMA pipeline (runtime/ps2_pipe.h): the VIF1/VU1 and GS data
 * paths run on worker threads of the host. Nothing of the guest runs there
 * and nothing is emulated: they are the same native functions, moved off
 * the EE thread (see docs/technical/THREADS_STUDY.md).
 *
 * POSIX threads on Linux (tested); Win32 threads, critical sections and
 * condition variables on Windows (written, not tested yet: KNOWN_ISSUES). */
#ifndef PS2_THREAD_H
#define PS2_THREAD_H

#include <stdint.h>
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <string.h>

typedef HANDLE Ps2Thread;
typedef CRITICAL_SECTION Ps2Mutex;
typedef CONDITION_VARIABLE Ps2Cond;

typedef struct { void (*fn)(void*); void* arg; } Ps2ThreadStart_;
static DWORD WINAPI ps2_thread_entry_(LPVOID p) {
    Ps2ThreadStart_ s = *(Ps2ThreadStart_*)p;
    HeapFree(GetProcessHeap(), 0, p);
    s.fn(s.arg);
    return 0;
}
static inline int ps2_thread_start(Ps2Thread* t, void (*fn)(void*), void* arg) {
    Ps2ThreadStart_* s = (Ps2ThreadStart_*)HeapAlloc(GetProcessHeap(), 0, sizeof *s);
    if (!s) return 0;
    s->fn = fn;
    s->arg = arg;
    *t = CreateThread(NULL, 0, ps2_thread_entry_, s, 0, NULL);
    if (!*t) { HeapFree(GetProcessHeap(), 0, s); return 0; }
    return 1;
}
static inline void ps2_thread_join(Ps2Thread t) { WaitForSingleObject(t, INFINITE); CloseHandle(t); }
/* the calling thread's name, for crash reports and profilers (Windows 10
 * 1607 and later: SetThreadDescription, looked up; else nothing) */
static inline void ps2_thread_name(const char* name) {
    typedef HRESULT(WINAPI * SetDesc)(HANDLE, PCWSTR);
    HMODULE k = GetModuleHandleW(L"kernel32.dll");
    FARPROC a = k ? GetProcAddress(k, "SetThreadDescription") : NULL;
    SetDesc set = NULL;
    if (a) memcpy(&set, &a, sizeof set); /* (a cast warns: other function type) */
    WCHAR w[32];
    if (!set || !MultiByteToWideChar(CP_UTF8, 0, name, -1, w, 32)) return;
    set(GetCurrentThread(), w);
}
static inline void ps2_mutex_init(Ps2Mutex* m) { InitializeCriticalSection(m); }
static inline void ps2_mutex_destroy(Ps2Mutex* m) { DeleteCriticalSection(m); }
static inline void ps2_mutex_lock(Ps2Mutex* m) { EnterCriticalSection(m); }
static inline void ps2_mutex_unlock(Ps2Mutex* m) { LeaveCriticalSection(m); }
static inline void ps2_cond_init(Ps2Cond* c) { InitializeConditionVariable(c); }
static inline void ps2_cond_destroy(Ps2Cond* c) { (void)c; }
static inline void ps2_cond_wait(Ps2Cond* c, Ps2Mutex* m) { SleepConditionVariableCS(c, m, INFINITE); }
static inline void ps2_cond_broadcast(Ps2Cond* c) { WakeAllConditionVariable(c); }
/* clock in ns for durations (DEC-115) / FR : horloge en ns */
static inline uint64_t ps2_now_ns(void) {
    LARGE_INTEGER f, c;
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&c);
    return (uint64_t)((double)c.QuadPart * 1e9 / (double)f.QuadPart);
}

#else
#include <pthread.h>
#if defined(__linux__) || defined(__ANDROID__)
#include <sys/prctl.h>
#endif
#include <time.h>
#include <stdlib.h>

typedef pthread_t Ps2Thread;
typedef pthread_mutex_t Ps2Mutex;
typedef pthread_cond_t Ps2Cond;

typedef struct { void (*fn)(void*); void* arg; } Ps2ThreadStart_;
static void* ps2_thread_entry_(void* p) {
    Ps2ThreadStart_ s = *(Ps2ThreadStart_*)p;
    free(p);
    s.fn(s.arg);
    return NULL;
}
static inline int ps2_thread_start(Ps2Thread* t, void (*fn)(void*), void* arg) {
    Ps2ThreadStart_* s = (Ps2ThreadStart_*)malloc(sizeof *s);
    if (!s) return 0;
    s->fn = fn;
    s->arg = arg;
    if (pthread_create(t, NULL, ps2_thread_entry_, s) != 0) { free(s); return 0; }
    return 1;
}
static inline void ps2_thread_join(Ps2Thread t) { pthread_join(t, NULL); }
/* the calling thread's name (at most 15 bytes kept on Linux) */
static inline void ps2_thread_name(const char* name) {
#if defined(__APPLE__)
    pthread_setname_np(name);
#elif defined(__linux__) || defined(__ANDROID__)
    char n[16];
    size_t i = 0;
    for (; name[i] && i < 15; ++i) n[i] = name[i];
    n[i] = 0;
    prctl(PR_SET_NAME, n, 0, 0, 0); /* no _GNU_SOURCE needed (pthread_setname_np) */
#else
    (void)name;
#endif
}
static inline void ps2_mutex_init(Ps2Mutex* m) { pthread_mutex_init(m, NULL); }
static inline void ps2_mutex_destroy(Ps2Mutex* m) { pthread_mutex_destroy(m); }
static inline void ps2_mutex_lock(Ps2Mutex* m) { pthread_mutex_lock(m); }
static inline void ps2_mutex_unlock(Ps2Mutex* m) { pthread_mutex_unlock(m); }
static inline void ps2_cond_init(Ps2Cond* c) { pthread_cond_init(c, NULL); }
static inline void ps2_cond_destroy(Ps2Cond* c) { pthread_cond_destroy(c); }
static inline void ps2_cond_wait(Ps2Cond* c, Ps2Mutex* m) { pthread_cond_wait(c, m); }
static inline void ps2_cond_broadcast(Ps2Cond* c) { pthread_cond_broadcast(c); }
/* clock in ns for durations (DEC-115): C11 timespec_get (clock_gettime
 * needs POSIX feature macros under -std=c11); a wall clock, so a time change
 * during a run skews one measure / FR : horloge en ns pour des durees */
static inline uint64_t ps2_now_ns(void) {
    struct timespec t;
    timespec_get(&t, TIME_UTC);
    return (uint64_t)t.tv_sec * 1000000000u + (uint64_t)t.tv_nsec;
}
#endif

#endif
