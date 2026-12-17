/* Diagnostic log (DEC-147): modes, files, levels, threads, report, drops. */
#include "platform/ps2_debug.h"
#include "platform/ps2_thread.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures, checks;
#define CHECK(c)                                                              \
    do {                                                                      \
        ++checks;                                                             \
        if (!(c)) {                                                           \
            ++failures;                                                       \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);      \
        }                                                                     \
    } while (0)

static char* slurp(const char* dir, const char* name) {
    char p[1100];
    snprintf(p, sizeof p, "%s/%s", dir, name);
    FILE* f = fopen(p, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    char* b = (char*)malloc((size_t)n + 1);
    size_t r = fread(b, 1, (size_t)n, f);
    b[r] = 0;
    fclose(f);
    return b;
}

static int lines_with(const char* text, const char* needle) {
    int n = 0;
    for (const char* s = text; (s = strstr(s, needle)); s += strlen(needle)) ++n;
    return n;
}

static void spam(void* arg) {
    const int id = (int)(intptr_t)arg;
    for (int i = 0; i < 500; ++i) PS2_LOG(PS2_LOG_AUDIO, PS2_LOG_INFO, "thread %d message %d", id, i);
}

int main(int argc, char** argv) {
    const char* dir = argc > 1 ? argv[1] : "debug-test-logs";

    /* off: nothing runs, nothing counted */
    CHECK(ps2_debug_parse_mode("off") == PS2_DBG_OFF && ps2_debug_parse_mode("light") == PS2_DBG_LIGHT &&
          ps2_debug_parse_mode("full") == PS2_DBG_FULL && ps2_debug_parse_mode("x") == -1);
    CHECK(ps2_debug_init(PS2_DBG_OFF, dir) == 0);
    PS2_LOG(PS2_LOG_GENERAL, PS2_LOG_CRITICAL, "never");
    CHECK(ps2_debug_counts().by_level[PS2_LOG_CRITICAL] == 0);

    /* light: INFO and above, channel files, report */
    CHECK(ps2_debug_init(PS2_DBG_LIGHT, dir) == 0);
    PS2_LOG(PS2_LOG_GENERAL, PS2_LOG_TRACE, "trace hidden");
    PS2_LOG(PS2_LOG_GENERAL, PS2_LOG_DEBUG, "debug hidden");
    PS2_LOG(PS2_LOG_GRAPHICS, PS2_LOG_WARNING, "late frames %d", 12);
    PS2_LOG(PS2_LOG_MEMORY, PS2_LOG_INFO, "memory \"quoted\"\n");
    ps2_debug_set_info("cpu", "test \"cpu\"");
    ps2_debug_period(58.5, 3, 1, 0, 2);
    ps2_debug_period(60.0, 0, 0, 0, 0);
    double rss = 0, priv = 0;
    ps2_debug_memory(&rss, &priv);
#if defined(_WIN32) || defined(__linux__)
    CHECK(rss > 0.1 && priv > 0.1);
#endif
    Ps2Thread t[4];
    for (int i = 0; i < 4; ++i) ps2_thread_start(&t[i], spam, (void*)(intptr_t)i);
    for (int i = 0; i < 4; ++i) ps2_thread_join(t[i]);
    Ps2DebugCounts c = ps2_debug_counts();
    CHECK(c.by_level[PS2_LOG_TRACE] == 0 && c.by_level[PS2_LOG_DEBUG] == 0);
    CHECK(c.by_level[PS2_LOG_WARNING] == 1);
    CHECK(c.by_channel[PS2_LOG_AUDIO] == 2000);
    ps2_debug_shutdown();
    PS2_LOG(PS2_LOG_GENERAL, PS2_LOG_ERROR, "after shutdown"); /* ignored */

    char* all = slurp(dir, "debug.log");
    char* gfx = slurp(dir, "graphics.log");
    char* audio = slurp(dir, "audio.log");
    char* rep = slurp(dir, "diagnostic_report.json");
    CHECK(all && gfx && audio && rep);
    if (all && gfx && audio && rep) {
        const int dropped = (int)c.dropped;
        CHECK(lines_with(all, "\n") == 2 + 2000 - dropped);
        CHECK(!strstr(all, "hidden") && !strstr(all, "after shutdown"));
        CHECK(strstr(gfx, "[WARNING] [graphics] test_debug.c:") && strstr(gfx, "late frames 12"));
        CHECK(lines_with(audio, "\n") == 2000 - dropped);
        CHECK(strstr(rep, "\"WARNING\": 1") && strstr(rep, "\"fps_min\": 58.5") && strstr(rep, "\"fps_mean\": 59.2") &&
              strstr(rep, "\"sound_gaps\": 2") && strstr(rep, "\"cpu\": \"test \\\"cpu\\\"\""));
        printf("light: %d lines, %d dropped\n", lines_with(all, "\n"), dropped);
    }
    free(all);
    free(gfx);
    free(audio);
    free(rep);

    /* DEC-148: live.csv, switching while running, process CPU / threads */
    CHECK(ps2_debug_init(PS2_DBG_LIGHT, dir) == 0);
    ps2_debug_live("1.0,60.0,0,0,0,200.0,300.0,95,12");
    ps2_debug_set_mode(PS2_DBG_OFF);
    PS2_LOG(PS2_LOG_GENERAL, PS2_LOG_ERROR, "while off");
    ps2_debug_live("2.0,0,0,0,0,0,0,0,0"); /* not written while off */
    ps2_debug_set_mode(PS2_DBG_FULL);
    PS2_LOG(PS2_LOG_GENERAL, PS2_LOG_TRACE, "full again");
    ps2_debug_set_mode(PS2_DBG_LIGHT);
    PS2_LOG(PS2_LOG_GENERAL, PS2_LOG_TRACE, "trace hidden again");
    double cpu = 0;
    int threads = 0;
    ps2_debug_process(&cpu, &threads);
    volatile double spin = 0;
    for (int i = 0; i < 20000000; ++i) spin += i * 0.5;
    ps2_debug_process(&cpu, &threads);
    (void)spin;
    CHECK(cpu > 1.0);
#ifdef __linux__
    CHECK(threads >= 1);
#endif
    ps2_debug_shutdown();
    {
        char* live = slurp(dir, "live.csv");
        char* lg = slurp(dir, "debug.log");
        CHECK(live && !strncmp(live, PS2_DEBUG_LIVE_HEADER, strlen(PS2_DEBUG_LIVE_HEADER)) && strstr(live, "1.0,60.0,0,0,0,200.0") &&
              !strstr(live, "2.0,0"));
        CHECK(lg && !strstr(lg, "while off") && strstr(lg, "full again") && !strstr(lg, "hidden again") && !strstr(lg, "1.0,60.0"));
        printf("process cpu %.0f %% threads %d\n", cpu, threads);
        free(live);
        free(lg);
    }

    /* full: TRACE kept; a second run in the same folder replaces the files */
    CHECK(ps2_debug_init(PS2_DBG_FULL, dir) == 0);
    PS2_LOG(PS2_LOG_PERF, PS2_LOG_TRACE, "trace kept");
    ps2_debug_shutdown();
    all = slurp(dir, "debug.log");
    char* perf = slurp(dir, "performance.log");
    CHECK(all && perf && lines_with(all, "\n") == 1 && strstr(perf, "[TRACE] [performance]"));
    free(all);
    free(perf);

    /* folder that cannot be made: stays off */
    CHECK(ps2_debug_init(PS2_DBG_LIGHT, "") == -1);
    CHECK(ps2_debug_mode_ == PS2_DBG_OFF);

    printf("debug log: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
