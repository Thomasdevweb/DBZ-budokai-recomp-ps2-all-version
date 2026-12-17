/* Diagnostic log of the game program (DEC-147).
 *
 * Off by default. Modes: off (nothing runs: one test of a global per call
 * site), light (INFO and above), full (TRACE and above, plus the detailed
 * periodic lines of the caller). Set by PS2_DEBUG=off|light|full and
 * PS2_DEBUG_DIR=<folder> (the launcher passes them).
 *
 * Messages are formatted by the calling thread and queued in a fixed ring;
 * a thread of their own writes them, so the game never waits for a disk.
 * When the ring is full a message is dropped and counted, never blocked on.
 * Files, in the folder: debug.log (every message), graphics.log, audio.log,
 * memory.log, performance.log (the messages of that channel), crash.log
 * (the last messages and the fault, written by the crash handler) and
 * diagnostic_report.json (summary written at the end).
 *
 * FR : journal de diagnostic, désactivé par défaut ; aucune attente disque
 * dans le jeu (file d'attente + fil d'écriture) ; messages perdus comptés. */
#ifndef PS2_DEBUG_H
#define PS2_DEBUG_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum { PS2_DBG_OFF = 0, PS2_DBG_LIGHT = 1, PS2_DBG_FULL = 2 };
enum { PS2_LOG_TRACE = 0, PS2_LOG_DEBUG, PS2_LOG_INFO, PS2_LOG_WARNING, PS2_LOG_ERROR, PS2_LOG_CRITICAL, PS2_LOG_LEVELS };
enum { PS2_LOG_GENERAL = 0, PS2_LOG_GRAPHICS, PS2_LOG_AUDIO, PS2_LOG_MEMORY, PS2_LOG_PERF, PS2_LOG_CHANNELS };

extern int ps2_debug_mode_;      /* PS2_DBG_*: read by PS2_LOG before any work */
extern int ps2_debug_min_level_; /* lowest level kept in this mode */

/* "off", "light", "full" (also 0, 1, 2); anything else: -1 */
int ps2_debug_parse_mode(const char* s);
/* Starts logging in dir (created if missing). Returns 0 when on, -1 when the
 * folder or a file cannot be opened (logging then stays off). mode OFF: no-op. */
int ps2_debug_init(int mode, const char* dir);
/* Writes what is queued and diagnostic_report.json, closes the files. */
void ps2_debug_shutdown(void);

void ps2_debug_log_(int channel, int level, const char* file, const char* func, int line, const char* fmt, ...)
#if defined(__GNUC__)
    __attribute__((format(printf, 6, 7)))
#endif
    ;
#define PS2_LOG(channel, level, ...)                                                                     \
    do {                                                                                                 \
        if (ps2_debug_mode_ && (level) >= ps2_debug_min_level_)                                           \
            ps2_debug_log_((channel), (level), __FILE__, __func__, __LINE__, __VA_ARGS__);               \
    } while (0)

/* A fact about the machine or the run, written in the report (key/value, at
 * most 24; a repeated key replaces its value). */
void ps2_debug_set_info(const char* key, const char* value);
/* One period of the frame report: kept as minimum / totals in the report. */
void ps2_debug_period(double fps, uint64_t late, uint64_t stalls, uint64_t black, uint64_t sound_gaps);
/* Memory of this process in MiB (working set / private bytes on Windows,
 * VmRSS / RssAnon + VmSwap on Linux and Android); 0 when unknown. Peaks are kept for the report. */
void ps2_debug_memory(double* resident_mib, double* private_mib);

/* Changes the mode of a running log (Android panel, DEC-148): OFF stops
 * collecting without closing the files, LIGHT / FULL resume. No-op when the
 * log was never started. */
void ps2_debug_set_mode(int mode);
/* One line of live.csv (written as is; the caller formats it). The header is
 * PS2_DEBUG_LIVE_HEADER. Not in debug.log. */
#define PS2_DEBUG_LIVE_HEADER "t_s,fps,late,stalls,sound_gaps,resident_mib,private_mib,cpu_pct,threads"
void ps2_debug_live(const char* line);
/* CPU used by this process since the previous call, in % of one core (100 =
 * one core busy), and its thread count; -1 when unknown. */
void ps2_debug_process(double* cpu_pct, int* threads);

typedef struct Ps2DebugCounts {
    uint64_t by_level[PS2_LOG_LEVELS], by_channel[PS2_LOG_CHANNELS], dropped, written;
} Ps2DebugCounts;
Ps2DebugCounts ps2_debug_counts(void);

#ifdef __cplusplus
}
#endif
#endif
