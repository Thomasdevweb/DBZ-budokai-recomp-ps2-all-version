/* DMA pipeline on host threads (THREADS_STUDY.md, ISSUE-071).
 *
 * The EE thread keeps everything the game observes directly: the DMA chain
 * walk (tags, MADR/TADR, CHCR, D_STAT), the GS IMR and the CSR bits set by
 * the kernel timing model. The work it only starts runs on two host worker
 * threads, in the order the EE produced it:
 *   - VIF1 worker: VIF1 commands, UNPACK, MPG, VU1 microprograms (the same
 *     recompiled native code), and the relay of everything bound for the GS;
 *   - GS worker: GIF stream, transfers, privileged registers, renderer
 *     (all Vulkan calls happen on this one thread), PCRTC read-out at marks.
 * Data are copied into the queues when produced (the game may reuse its
 * buffers immediately, VU1 memory changes after XGKICK).
 *
 * Exactness: a value the game reads is the value of the synchronous path.
 * VIF1 register reads wait for the VIF1 worker. SIGNAL/FINISH (the only
 * CSR bits the data path sets) are found by the VIF1 worker in the GIF
 * stream it relays (Ps2GifScan), so CSR reads wait for the VIF1 worker
 * only, not for drawing; other GS register reads (except IMR) wait for
 * both. Interrupt edges use a log of SIGNAL/FINISH changes tagged with the
 * producing record (ps2_pipe_stream_at), so masked events need no wait. Nothing here
 * interprets guest code: no emulation (CLAUDE.md section 2).
 *
 * Ownership while the pipe runs: Ps2Vif1 and Ps2Vu belong to the VIF1
 * worker; Ps2Gs belongs to the GS worker except priv[IMR], csr_sys and
 * csr_field (EE thread). The EE reads the others only after ps2_pipe_sync. */
#ifndef PS2_PIPE_H
#define PS2_PIPE_H

#include <stddef.h>
#include <stdint.h>

#include "graphics/ps2_gs.h"
#include "runtime/ps2_vif.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct Ps2Pipe Ps2Pipe;

/* Starts the two workers. vif1 may be NULL (no VU1 in the program). The
 * caller must not touch gs, vif1 or vif1->vu except as described above
 * until ps2_pipe_destroy. NULL on failure (threads or memory). */
Ps2Pipe* ps2_pipe_create(Ps2Gs* gs, Ps2Vif1* vif1);
/* Finishes the queued work, stops and joins the workers, restores the
 * direct GS output of VIF1/VU1. */
void ps2_pipe_destroy(Ps2Pipe* p);

/* Called on the GS worker at each mark, with the GS state of that point of
 * the stream (e.g. the PCRTC read-out of a VBLANK). Set before marks. */
void ps2_pipe_on_mark(Ps2Pipe* p, void (*fn)(void* user, Ps2Gs* gs, uint64_t arg), void* user);

/* ---- producers (EE thread) ---------------------------------------------- */
/* n quadwords for VIF1, each fed as 4 words (as the DMA does). */
void ps2_pipe_vif_qwords(Ps2Pipe* p, const uint8_t* q, size_t n);
/* Upper half of a DMA tag with CHCR.TTE (2 words; the lower half counted). */
void ps2_pipe_vif_tag(Ps2Pipe* p, const uint8_t* upper8);
void ps2_pipe_vif_reg(Ps2Pipe* p, uint32_t off, uint32_t v);
void ps2_pipe_vu_fbrst(Ps2Pipe* p, uint32_t v);
/* n quadwords of GIF stream (PATH2/PATH3). */
void ps2_pipe_gif(Ps2Pipe* p, const uint8_t* q, size_t n);
/* GS privileged register write (not IMR; CSR: data-path part only). */
void ps2_pipe_gs_priv(Ps2Pipe* p, uint32_t off, uint64_t v);
void ps2_pipe_gif_reset(Ps2Pipe* p);
void ps2_pipe_mark(Ps2Pipe* p, uint64_t arg);
/* GS local memory read (ps2_gs_trx_read) by the GS worker at this point of
 * the stream (DEC-165): up to `qwords` into `out`, which must stay valid
 * until ps2_pipe_read_wait returns the quadwords written. One at a time. */
void ps2_pipe_read(Ps2Pipe* p, uint8_t* out, uint32_t qwords);
size_t ps2_pipe_read_wait(Ps2Pipe* p);
/* Hands the queued records to the workers (end of a DMA transfer). */
void ps2_pipe_flush(Ps2Pipe* p);

/* ---- synchronisation (EE thread) ---------------------------------------- */
/* Waits until the VIF1 worker has done everything queued. */
void ps2_pipe_sync_vif(Ps2Pipe* p);
/* Waits until both workers have done everything queued. */
void ps2_pipe_sync(Ps2Pipe* p);
/* Number of records produced so far (a point of the stream). */
uint64_t ps2_pipe_position(Ps2Pipe* p); /* also hands the queued records over */
/* The SIGNAL/FINISH bits (csr_events & 3) once every record up to position
 * pos was done. Only after ps2_pipe_sync_vif, for pos >= the last value
 * given to ps2_pipe_keep. */
uint32_t ps2_pipe_stream_at(const Ps2Pipe* p, uint64_t pos);
/* The same for everything queued (only after ps2_pipe_sync_vif). */
uint32_t ps2_pipe_stream_now(const Ps2Pipe* p);
/* Log entries older than pos will not be asked for any more. */
void ps2_pipe_keep(Ps2Pipe* p, uint64_t pos);

typedef struct Ps2PipeStats {
    uint64_t records, syncs, sync_vif, waits_full, bytes;
    uint64_t sync_ns; /* EE thread waiting in ps2_pipe_sync and
                       * ps2_pipe_read_wait (the game reads GS memory) */
    uint64_t sync_vif_ns; /* DEC-173: EE thread waiting in ps2_pipe_sync_vif */
    uint64_t full_ns;     /* and for room in the first ring */
} Ps2PipeStats;
Ps2PipeStats ps2_pipe_stats(const Ps2Pipe* p);
/* Work of the GS thread by where the GS data came from (diagnostics, to
 * choose the drawing code to make native): source 0 = records other than
 * GIF data (registers, frame marks: presentation), 1 = PATH3 (EE, DMA
 * channel 2), 2 = PATH2 (VIF1 DIRECT), 3 + k = PATH1 from VU1 image k
 * (the last source also counts the images past it). Read once the pipe is
 * synced. FR : travail du fil GS selon l'origine des données. */
#define PS2_PIPE_SOURCES 128
typedef struct Ps2PipeSource {
    uint64_t records, qwords, prims, ns;
} Ps2PipeSource;
const Ps2PipeSource* ps2_pipe_sources(const Ps2Pipe* p);
/* Time the VIF1/VU1 and GS worker threads spent waiting for work, in ns
 * (DEC-115; any thread). FR : temps d'attente des fils VIF1/VU1 et GS. */
void ps2_pipe_idle_ns(Ps2Pipe* p, uint64_t* vif, uint64_t* gs);

#ifdef __cplusplus
}
#endif
#endif
