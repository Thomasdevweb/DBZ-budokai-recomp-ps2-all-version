/* FR : Test de l'echantillonneur de profilage (DEC-124) : un fil occupe
 * 0,4 s doit recevoir la plupart des echantillons. */
#if defined(__linux__) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE
#endif
#include "platform/ps2_sampler.h"
#include "platform/ps2_thread.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#if defined(__linux__)
#include <sys/syscall.h>
#include <unistd.h>
#endif

static int checks, failures;
#define CHECK(c) do { ++checks; if (!(c)) { ++failures; fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

static volatile unsigned long sink;
static volatile unsigned long busy_tid;

static void busy(void* arg) {
    (void)arg;
#if defined(__linux__)
    busy_tid = (unsigned long)syscall(SYS_gettid);
#elif defined(_WIN32)
    busy_tid = (unsigned long)GetCurrentThreadId();
#endif
    const uint64_t end = ps2_now_ns() + 400000000ull;
    unsigned long x = 1;
    while (ps2_now_ns() < end)
        for (int i = 0; i < 10000; ++i) x = x * 6364136223846793005ul + 1442695040888963407ul;
    sink = x;
}

int main(void) {
#if !defined(__linux__) && !defined(_WIN32)
    puts("sampler: not available on this system");
    return 77;
#else
    const char* path = "ps2-sampler-test.txt";
    CHECK(ps2_sampler_start(path) == 1);
    CHECK(ps2_sampler_start(path) == 0); /* once */
    Ps2Thread t;
    /* let the sampler find the thread (it looks every 0.1 s) */
    CHECK(ps2_thread_start(&t, busy, NULL) == 1);
    ps2_thread_join(t);
    ps2_sampler_stop();
    FILE* f = fopen(path, "r");
    CHECK(f != NULL);
    if (!f) return 1;
    char line[1300];
    int header = 0, modules = 0;
    unsigned long busy_samples = 0, all = 0;
    while (fgets(line, sizeof line, f)) {
        if (!strncmp(line, "ps2-sampler 1 ", 14)) header = 1;
        if (!strncmp(line, "map ", 4) || !strncmp(line, "module ", 7)) ++modules;
        unsigned long tid, n;
        unsigned long long pc;
        if (sscanf(line, "s %lu %llx %lu", &tid, &pc, &n) == 3) {
            all += n;
            if (tid == busy_tid) busy_samples += n;
        }
    }
    fclose(f);
    remove(path);
    CHECK(header);
    CHECK(modules > 0);
    /* 0.4 s of running time at 1 kHz: about 400 (at least 100 with a
     * slow start or a loaded machine) */
    CHECK(busy_samples >= 100);
    CHECK(busy_samples * 2 >= all);
    printf("sampler: %d checks, %d failures (busy thread %lu of %lu samples)\n", checks, failures, busy_samples, all);
    return failures ? 1 : 0;
#endif
}
