/* Sampling profiler of the host process (DEC-124).
 *
 * A development tool, off unless asked (PS2_RUNNER_SAMPLE=<file> in the
 * runner): a thread of its own interrupts every thread of the process about
 * 1000 times a second and counts where each one is (its instruction
 * address). Nothing of the guest is involved: it looks at the native code
 * running, the game's included. Linux and Android: a signal to each thread;
 * Windows: each thread suspended for the time of reading its context.
 * The file is rewritten every 2 s and at the stop, so a run cut short
 * still leaves its samples: the modules loaded (to find functions by
 * address afterwards, tools/profile/sample_report.py) then one line per
 * thread and address with its count.
 *
 * FR : echantillonneur de profilage (outil de developpement, desactive par
 * defaut). Compte, environ 1000 fois par seconde, ou se trouve chaque fil
 * du processus ; fichier lu ensuite par tools/profile/sample_report.py. */
#ifndef PS2_SAMPLER_H
#define PS2_SAMPLER_H

#ifdef __cplusplus
extern "C" {
#endif

/* Starts sampling into `path` (rewritten); 1 on success, 0 if unavailable
 * on this system or already running. */
int ps2_sampler_start(const char* path);
/* Stops and writes the file a last time. */
void ps2_sampler_stop(void);

#ifdef __cplusplus
}
#endif
#endif
