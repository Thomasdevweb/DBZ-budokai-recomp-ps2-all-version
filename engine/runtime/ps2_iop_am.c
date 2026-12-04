/* FR : Pilote son AMSOUND réécrit en natif. */
/* Native IOP side of AMSOUND.IRX (DEC-021): see ps2_iop_am.h and
 * docs/technical/AMSOUND_PHASE5.md. Function names in comments are the
 * symbols of AMSOUND.IRX whose behaviour is reproduced. */
#include "runtime/ps2_iop_am.h"
#include "runtime/ps2_iop.h"
#include "runtime/ps2_kernel.h" /* PS2_EE_HZ */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint32_t rd32(Ps2Iop* p, uint32_t a) {
    const uint8_t* b = ps2_iop_mem(p, a, 4);
    return (uint32_t)b[0] | (uint32_t)b[1] << 8 | (uint32_t)b[2] << 16 | (uint32_t)b[3] << 24;
}
static uint16_t rd16(Ps2Iop* p, uint32_t a) {
    const uint8_t* b = ps2_iop_mem(p, a, 2);
    return (uint16_t)(b[0] | b[1] << 8);
}
static void wr32(Ps2Iop* p, uint32_t a, uint32_t v) {
    uint8_t* b = ps2_iop_mem(p, a, 4);
    b[0] = (uint8_t)v; b[1] = (uint8_t)(v >> 8); b[2] = (uint8_t)(v >> 16); b[3] = (uint8_t)(v >> 24);
}

PS2_NORETURN static void fault(Ps2Iop* p, uint32_t fno, const char* what) { ps2_iop_fault(p, PS2_AM_SID, fno, what); }

int ps2_iop_am_start(Ps2Iop* p) {
    Ps2IopAm* a = calloc(1, sizeof *a);
    if (a) a->spu_ram = calloc(1, PS2_AM_SPU_RAM);
    if (!a || !a->spu_ram) { ps2_iop_am_free(a); fault(p, 0, "out of host memory"); }
    a->reply = ps2_iop_static(p, 0x200); /* _am_hsyn_ret (module .bss) */
    a->sesq_reply = ps2_iop_static(p, 0x40); /* _am_sesq_ret */
    a->midi_reply = ps2_iop_static(p, 0x10); /* _am_midi_ret */
    a->voice_trans = -1;
    ps2_hsyn_init(&a->hsyn, p->ram, PS2_IOP_RAM_SIZE, a->spu_ram, PS2_AM_SPU_RAM);
    ps2_iop_am_free(p->am);
    p->am = a;
    return 1;
}

void ps2_iop_am_free(Ps2IopAm* a) {
    if (!a) return;
    free(a->spu_ram);
    free(a);
}

/* ---- MODHSYN / LIBSD services used by the bank functions -------------------
 * The samples are kept in a native copy of the SPU2 memory; the banks are
 * recorded here and handed to the native MODHSYN (ps2_hsyn.c, DEC-065). */

/* sceSdVoiceTrans(1, SD_TRANS_MODE_WRITE ⚠, iop, spu, size): copies IOP memory
 * to SPU2 memory; returns the size. The copy is made at once, so the next
 * sceSdVoiceTransStatus(1, 0) sees it complete ⚠ (DMA time not modelled). */
static int32_t sd_voice_trans(Ps2Iop* p, Ps2IopAm* a, uint32_t fno, uint32_t iop, uint32_t spu, uint32_t size) {
    if (spu > PS2_AM_SPU_RAM || size > PS2_AM_SPU_RAM - spu) fault(p, fno, "AMSOUND: BD transfer outside SPU2 memory");
    if (size) memcpy(a->spu_ram + spu, ps2_iop_mem(p, iop, size), size);
    ++a->transfers;
    a->spu_bytes += size;
    return (int32_t)size;
}
/* sceHSyn_Load(ctx, bank, spu, hd, 0): MODHSYN takes the bank's HD (IOP memory)
 * and the address of its BD in SPU2 memory. Recorded; 0 = success ⚠ (MODHSYN has
 * no symbols; AMSOUND treats any other value as a failure). */
static int hsyn_load(Ps2IopAm* a, uint32_t bank, uint32_t spu, uint32_t hd) {
    struct Ps2AmBank* b = &a->bank[bank];
    b->loaded = 1;
    b->spu = spu;
    b->hd = hd;
    ++a->loads;
    ps2_hsyn_load(&a->hsyn, bank, spu, hd); /* the AMSOUND bank number is the HSYN port (record 0) */
    return 0;
}
/* MODHSYN's port lookup (0x1b74): entry i = 2 * port + 1, computed in 32 bits,
 * accepted when i < 0x20 (the table's count, unsigned), so a port p and
 * p + 0x80000000 name the same port. Returns that port (0-15), or -1 when
 * MODHSYN refuses it (the export then returns -1 without effect). */
static int hsyn_port(int32_t port) {
    uint32_t i = 2u * (uint32_t)port + 1u;
    return i < 2u * PS2_AM_HSYN_PORTS ? (int)(i >> 1) : -1;
}
/* amHsynSoundOff (0x2ca0) for one request: port -1: sceHSyn_SEAllNoteOff(ctx,
 * 0..14) then sceHSyn_AllNoteOff(ctx, 15); port < 15 (signed): SEAllNoteOff(ctx,
 * port); otherwise AllNoteOff(ctx, port), each through hsyn_port; SEAllNoteOff
 * also checks a mode bit of the port (env +2 bit 0, ⚠ not tracked: the request
 * is recorded). Results ignored. */
static uint64_t out_frame(uint64_t cycles) { return cycles / (PS2_EE_HZ / PS2_HSYN_RATE); }
static void hsyn_sound_off(Ps2Iop* p, Ps2IopAm* a, int32_t port) {
    uint64_t f = out_frame(p->c->clock);
    ++a->sound_off_calls;
    if (port == -1) {
        for (int i = 0; i < PS2_AM_HSYN_PORTS - 1; ++i) { ++a->se_note_offs[i]; ps2_hsyn_note_off_all(&a->hsyn, (uint32_t)i, f); }
        ++a->all_note_offs;
        ps2_hsyn_note_off_all(&a->hsyn, PS2_AM_HSYN_PORTS - 1, f);
        return;
    }
    int q = hsyn_port(port);
    if (q < 0) { ++a->sound_off_ignored; return; }
    if (port < PS2_AM_HSYN_PORTS - 1) ++a->se_note_offs[q]; /* signed compare, on the value asked */
    else ++a->all_note_offs;
    ps2_hsyn_note_off_all(&a->hsyn, (uint32_t)q, f); /* port 15 (MIDI) never has a voice here */
}
/* sceHSyn_SetVolume(ctx, port, vol) (MODHSYN export 10, 0x1bc4): the port's
 * 16-bit volume, or -1 without effect for a refused port (ignored by AMSOUND). */
static void hsyn_set_volume(Ps2IopAm* a, int32_t port, uint16_t vol) {
    int q = hsyn_port(port);
    if (q < 0) { ++a->set_volume_ignored; return; }
    a->port_vol[q] = vol;
    a->port_vol_set |= (uint16_t)(1u << q);
    ps2_hsyn_set_volume(&a->hsyn, (uint32_t)q, vol);
}

static void check_bank(Ps2Iop* p, uint32_t fno, uint32_t bank) {
    if (bank >= PS2_AM_BANKS) fault(p, fno, "AMSOUND: bank number past the module's tables (undefined in the module)");
}

/* One run of amHsynVoiceTrans (from amSoundATick); 1 if the state changed.
 * The block started by the previous call or tick is complete (instant copy):
 * its buffer is freed; the next block starts once the EE has declared the other
 * buffer full (function 0x1a); after the last block the bank goes to MODHSYN. */
static int voice_tick(Ps2Iop* p, Ps2IopAm* a) {
    if (a->voice_trans < 0) return 0;
    uint32_t bank = (uint32_t)a->voice_trans;
    int changed = a->filled[a->cur] != 0;
    a->filled[a->cur] = 0;
    if (a->done + PS2_AM_BD_BLOCK < a->total) {
        if (!a->filled[a->cur ^ 1u]) return changed; /* waiting for the EE */
        a->cur ^= 1u;
        a->done += PS2_AM_BD_BLOCK;
        uint32_t n = a->total - a->done < PS2_AM_BD_BLOCK ? a->total - a->done : PS2_AM_BD_BLOCK;
        if (sd_voice_trans(p, a, 0x1a, a->bd_buf[a->cur], a->spu_adrs[bank] + a->done, n) < 0) a->voice_trans = -1;
        return 1;
    }
    a->done += PS2_AM_BD_BLOCK;
    hsyn_load(a, bank, a->spu_adrs[bank], a->hd_adrs[bank]);
    a->voice_trans = -1;
    return 1;
}

/* amSesqStopAll (0x1c54): each handle of the group that plays is switched off */
static void sesq_stop_all(Ps2Iop* p, Ps2IopAm* a, uint32_t fno, uint32_t grp) {
    struct Ps2AmSesq* q = &a->sesq[grp];
    ++a->sesq_stop_alls;
    if (!q->count) return;
    for (int i = 0; i < 16; ++i)
        if (q->sqid[i] != -1 && ps2_sesq_in_play(p, a, fno, grp, q->sqid[i]))
            ps2_sesq_play_switch(p, a, fno, grp, q->sqid[i], 0);
}

/* amMidiStopAll(id) (0x3b04): the signed byte _am_midi_sqid_num[id] (a 1-byte
 * table at gp - 0x7fb0); if not 0, sceMidi_MidiPlaySwitch(ctx, id, 0)
 * and the byte cleared. Another id reads past the table. */
static void midi_stop_all(Ps2Iop* p, Ps2IopAm* a, uint32_t fno, int32_t id) {
    if (id != 0) fault(p, fno, "AMSOUND: MIDI sequence id other than 0 (reads outside the module's 1-byte table)");
    if (a->midi_playing) {
        ++a->midi_play_switch_offs;
        ps2_midi_play_switch(p, a, fno, 0, 0);
        a->midi_playing = 0;
    }
}

/* amMidiCheckSqEnd (0x3204, at each tick): a sequence that no longer plays
 * (meta 2f, end of data) is switched off and its byte cleared */
static int midi_check_end(Ps2Iop* p, Ps2IopAm* a) {
    if (!a->midi_playing || (a->midi.flags & 2)) return 0;
    ps2_midi_play_switch(p, a, 0, 0, 0);
    a->midi_playing = 0;
    return 1;
}

/* amSesqCheckSqEnd (0xa40, at each tick): handles whose sequence ended or no
 * longer plays are unselected and freed */
static int sesq_check_end(Ps2Iop* p, Ps2IopAm* a) {
    int changed = 0;
    for (uint32_t g = 0; g < PS2_AM_SESQ_GROUPS; ++g) {
        struct Ps2AmSesq* q = &a->sesq[g];
        for (int i = 0; i < 16 && q->count; ++i) {
            if (q->sqid[i] == -1) continue;
            int32_t st = ps2_sesq_status(p, a, 0, g, q->sqid[i]);
            if (!(st & 4) && (st & 2)) continue;
            ps2_sesq_unselect(p, a, 0, g, q->sqid[i]);
            q->sqid[i] = -1;
            --q->count;
            changed = 1;
        }
    }
    return changed;
}

/* The 240 Hz thread only matters through the replies of the functions, so the
 * ticks due since the last call are run before each call (same result as
 * running them on time: the EE changes the state only through these calls). */
static void catch_up(Ps2Iop* p, Ps2IopAm* a) {
    if (!a->init || !a->tick_period) return;
    uint64_t now = p->c->clock;
    while (a->next_tick <= now) {
        uint64_t t = a->next_tick;
        ++a->ticks;
        a->next_tick += a->tick_period;
        /* amSoundATick: sceSEIn_ATick, sceMidi_ATick, sceSESq_ATick,
         * sceHSyn_ATick, amMidiCheckSqEnd, amSesqCheckSqEnd, amHsynVoiceTrans.
         * The voices are rendered lazily, so a tick without records changes
         * nothing and may be skipped below. */
        int busy = ps2_midi_tick(p, a);
        busy |= ps2_sesq_tick(p, a);
        ps2_hsyn_tick(&a->hsyn, out_frame(t));
        busy |= midi_check_end(p, a);
        busy |= sesq_check_end(p, a);
        if (!voice_tick(p, a) && !busy && a->next_tick <= now) { /* idle or waiting: the other due ticks change nothing */
            uint64_t n = (now - a->next_tick) / a->tick_period + 1;
            a->ticks += n;
            a->next_tick += n * a->tick_period;
        }
    }
}

void ps2_iop_am_sync(Ps2Iop* p) {
    if (p->am) catch_up(p, p->am);
}

void ps2_iop_am_mix(Ps2Iop* p, uint64_t end_cycles, int16_t* lr, uint32_t n, const int32_t* gain) {
    if (p->am) ps2_hsyn_mix(&p->am->hsyn, out_frame(end_cycles), lr, n, gain);
}

/* amRpcServer(fno, buf, size): handler = table[fno] (.rodata 0x4380), no bound
 * check; a NULL entry prints "SND: Illegal request #%d" and replies NULL. The
 * handler's return value is the reply buffer (NULL for most functions). */
uint32_t ps2_iop_am_call(Ps2Iop* p, uint32_t fno, uint32_t buf, uint32_t ssize) {
    Ps2IopAm* a = p->am;
    (void)ssize;
    if (fno >= PS2_AM_FUNCS) fault(p, fno, "AMSOUND: function number past the module's table (undefined in the module)");
    ++a->calls;
    ++a->per_fno[fno];
    catch_up(p, a);
    switch (fno) {
    case 0: /* NULL entry: "SND: Illegal request #0" */
        ++a->illegal;
        return 0;
    case 1:
        /* amInitModules: module contexts of SESQ, SEIN, MIDI, HSYN, then
         * amHsynSetup / amSeinSetup / amSesqSetup / amMidiSetup (sceXxx_Init of the
         * CSL modules, results ignored), then _am_snd_init = 1, which lets the
         * 240 Hz tick thread (amSoundATick) run. Nothing of this is visible to the
         * EE until other functions are called. */
        /* amHsynSetup, once sceHSyn_Init succeeded: default bank map
         * spu_adrs[i] = 0x5010 + i * 0x1cff8, spu_adrs[16] = 0x1cff80, no HD
         * loaded. Its other effects (voice status buffer, 12 SE voices) are
         * internal to MODHSYN and not visible to the EE. */
        for (uint32_t i = 0; i < PS2_AM_BANKS; ++i) {
            a->spu_adrs[i] = PS2_AM_SPU_BASE + i * 0x1cff8u;
            a->hd_adrs[i] = 0;
        }
        a->spu_adrs[PS2_AM_BANKS] = 0x1cff80u;
        /* amHsynInitModuleContext: two BD transfer buffers of 0x8000 bytes,
         * AllocSysMemory(1 = from the top ⚠ placement not reproduced, 0x8000, 0);
         * amHsynSetup: no transfer (voice_trans -1), both buffers empty. */
        for (int i = 0; i < 2; ++i) {
            if (!a->bd_buf[i]) a->bd_buf[i] = ps2_iop_heap_alloc(p, PS2_AM_BD_BLOCK);
            if (!a->bd_buf[i]) fault(p, fno, "AMSOUND: no IOP memory for the BD buffers");
            a->filled[i] = 0;
        }
        a->voice_trans = -1;
        a->cur = 0;
        a->midi_playing = 0; /* amMidiSetup: _am_midi_sqid_num[0] = 0, then sceMidi_Init(ctx, 0x1047) */
        ps2_midi_init(a, 0x1047);
        ps2_sesq_init(a);    /* amSesqSetup: sceSESq_Init(ctx, 0x1047), handles -1, counts 0 */
        a->init = 1;
        /* amInitThread: amSoundATick is woken every 4167 us of the timer */
        a->tick_period = (uint64_t)PS2_EE_HZ * PS2_AM_TICK_US / 1000000u;
        a->next_tick = p->c->clock + a->tick_period;
        return 0;
    case 3:
        /* amHsynSetSpuMap(buf): spu_adrs[i] = ((u32*)buf)[i] + 0x5010 for the
         * 16 banks (entry 16 kept); no check of size or of the init flag;
         * replies NULL. The map is used by the bank transfers (functions
         * 0x17-0x1b), not visible to the EE by itself. */
        for (uint32_t i = 0; i < PS2_AM_BANKS; ++i) a->spu_adrs[i] = rd32(p, buf + 4 * i) + PS2_AM_SPU_BASE;
        ++a->spu_maps;
        return 0;
    case 0x22: {
        /* amHsynSetEffectAttr(buf), buf = {u32 cores, u32 mode, u16 depth_L,
         * u16 depth_R, u32 delay, u32 feedback} (sceSdEffectAttr layout with a
         * core mask in word 0). The module writes mode | 0x100 back into buf,
         * then for core 0 and 1 whose bit is set in the mask: buf->core =
         * core, sceHSyn_SetEffectAttr(buf), sceSdClearEffectWorkArea(core, 1,
         * mode); then, whatever the mask, sceSdSetParam(0x800, 0xff0) and
         * sceSdSetParam(0x801, 0xfcc). Replies NULL. */
        uint32_t mask = rd32(p, buf), mode = rd32(p, buf + 4);
        uint16_t dl = rd16(p, buf + 8), dr = rd16(p, buf + 10);
        uint32_t delay = rd32(p, buf + 12), feedback = rd32(p, buf + 16);
        wr32(p, buf + 4, mode | 0x100u);
        for (uint32_t core = 0; core < 2; ++core) {
            if (!(mask >> core & 1)) continue; /* the module shifts the mask (sra); only bits 0 and 1 are read */
            wr32(p, buf, core);
            struct Ps2AmEffect* e = &a->effect[core];
            e->set = e->cleared = 1;
            e->mode = mode | 0x100u;
            e->depth_l = dl; e->depth_r = dr;
            e->delay = delay; e->feedback = feedback;
            e->clear_mode = mode;
            /* LIBSD SetEffectAttr + ClearEffectWorkArea on the native SPU2 (DEC-066) */
            ps2_hsyn_set_reverb(&a->hsyn, core, mode | 0x100u, dl, dr, out_frame(p->c->clock));
        }
        a->sd_param_800[0] = 0xff0;
        a->sd_param_800[1] = 0xfcc;
        ++a->effect_calls;
        return 0;
    }
    case 4: {
        /* amSesqReadySq(buf = {grp, size}): no check of grp (7 groups). While a
         * BD is in transfer replies {-1}. Otherwise amSesqStopAll(grp), then
         * AllocSysMemory(0, size, 0) (the previous block is not freed here:
         * function 5 frees it), env[grp] +0xc = grp, the 32 port bytes = 0xff;
         * replies {address} (0 if no memory), where the EE sends the data. */
        uint32_t grp = rd32(p, buf), size = rd32(p, buf + 4);
        if (a->voice_trans != -1) { wr32(p, a->sesq_reply, (uint32_t)-1); return a->sesq_reply; }
        if (grp >= PS2_AM_SESQ_GROUPS) fault(p, fno, "AMSOUND: sequence group past the module's tables (undefined in the module)");
        sesq_stop_all(p, a, fno, grp);
        uint32_t m = ps2_iop_heap_alloc(p, size);
        struct Ps2AmSesq* q = &a->sesq[grp];
        q->ready = m;
        q->def_port = grp;
        memset(q->port, 0xff, sizeof q->port); /* the set bytes (env +0x10 + 2i) are left */
        ++a->sesq_readies;
        wr32(p, a->sesq_reply, m);
        return a->sesq_reply;
    }
    case 5: {
        /* amSesqSetSq(buf = {grp, .., .., data (+0xc)}): no check of grp. The
         * previous data of the group is freed (FreeSysMemory), the new one kept,
         * then sceSESq_Load(ctx, grp) with env[grp] (env +0xc and the port
         * pairs saved and restored around it; its result is ignored); volume
         * 0x7f, panpot 0x40, time scale 1000. Replies NULL (the game calls it
         * without waiting). */
        uint32_t grp = rd32(p, buf), data = rd32(p, buf + 0xc);
        if (grp >= PS2_AM_SESQ_GROUPS) fault(p, fno, "AMSOUND: sequence group past the module's tables (undefined in the module)");
        struct Ps2AmSesq* q = &a->sesq[grp];
        if (q->data) ps2_iop_heap_free(p, q->data); /* a block not from the heap is left ⚠ */
        q->data = data;
        q->loaded = 1;
        ps2_sesq_load(p, a, grp);
        ++a->sesq_loads;
        q->volume = 0x7f;
        q->panpot = 0x40;
        q->timescale = 1000;
        return 0;
    }
    case 8: {
        /* amSesqStopSq (0x1458), buf = {grp, seq, off}; replies NULL.
         * grp -1: amSesqStopAll(0..6), then amHsynSoundOff for ports 0..8, each
         *   time with buf[0] = port (left at 8 in the server buffer).
         * seq < 0: amSesqStopAll(grp); if off != 0: amHsynSoundOff(grp) (buf[0]
         *   is grp), then for each of the group's 32 port bytes (env +0x11 + 2i,
         *   0xff = none) not cut yet: buf[0] = port, amHsynSoundOff(port). The
         *   "cut yet" mask is an int tested and set with srav / sllv, so only the
         *   low 5 bits of the port count.
         * seq >= 0: sceSESq_SeqPlaySwitch(ctx, grp, seq, 0) if
         *   sceSESq_SeqIsInPlay(ctx, grp, seq) is not 0 (-1 for a free slot: the
         *   switch then refuses it); no note cut here.
         * grp is not checked by the module: 7 and above read past _am_sesq_env. */
        int32_t grp = (int32_t)rd32(p, buf), seq = (int32_t)rd32(p, buf + 4);
        uint32_t off = rd32(p, buf + 8);
        ++a->sesq_stop_calls;
        if (grp == -1) {
            for (uint32_t g = 0; g < PS2_AM_SESQ_GROUPS; ++g) sesq_stop_all(p, a, fno, g);
            for (int32_t i = 0; i < 9; ++i) { wr32(p, buf, (uint32_t)i); hsyn_sound_off(p, a, i); }
            return 0;
        }
        if (grp < 0 || grp >= PS2_AM_SESQ_GROUPS)
            fault(p, fno, "AMSOUND: sequence group past the module's tables (undefined in the module)");
        if (seq >= 0) {
            ++a->sesq_seq_stops;
            if (ps2_sesq_in_play(p, a, fno, (uint32_t)grp, seq)) ps2_sesq_play_switch(p, a, fno, (uint32_t)grp, seq, 0);
            return 0;
        }
        sesq_stop_all(p, a, fno, (uint32_t)grp);
        if (!off) return 0;
        hsyn_sound_off(p, a, grp);
        uint32_t cut = 1u << (grp & 31);
        for (int i = 0; i < PS2_AM_SESQ_PORTS; ++i) {
            uint8_t port = a->sesq[grp].port[i];
            if (port == 0xff || ((int32_t)cut >> (port & 31)) & 1) continue;
            wr32(p, buf, port);
            hsyn_sound_off(p, a, port);
            cut |= 1u << (port & 31);
        }
        return 0;
    }
    case 0x1c: /* amHsynSetOutputMode(buf = {u32 mode}) (0x2a30): sceHSyn_SetOutputMode(mode),
                * 0 = mono, 1 = stereo (the game's サウンド設定 スピーカー row); replies NULL */
        /* FR : réglage mono / stéréo du menu サウンド設定 (crash corrigé, DEC-100). */
        ps2_hsyn_set_output_mode(&a->hsyn, rd32(p, buf));
        return 0;
    case 0x1d: { /* amHsynSetMasterVolume(buf = {u16 v}): v to both sides of both cores; replies NULL */
        uint16_t v = rd16(p, buf);
        for (int core = 0; core < 2; ++core) a->master_vol[core][0] = a->master_vol[core][1] = v;
        ++a->master_vol_calls;
        return 0;
    }
    case 0x17: {
        /* amHsynReadyHdBd(buf = {bank, hd_size, ..}): while a BD is in transfer
         * replies {-1}; otherwise sceHSyn_AllSoundOff(bank), then
         * AllocSysMemory(0, hd_size, 0) for the bank's HD, the old block freed;
         * replies {hd, buffer 0, buffer 1} (where the EE sends HD and BD). */
        uint32_t bank = rd32(p, buf), size = rd32(p, buf + 4);
        if (a->voice_trans != -1) { wr32(p, a->reply, (uint32_t)-1); return a->reply; }
        check_bank(p, fno, bank);
        ++a->sound_offs;
        ps2_hsyn_sound_off(&a->hsyn, bank, out_frame(p->c->clock));
        uint32_t hd = ps2_iop_heap_alloc(p, size); /* 0 when there is no room, as AllocSysMemory */
        wr32(p, a->reply, hd);
        wr32(p, a->reply + 4, a->bd_buf[0]);
        wr32(p, a->reply + 8, a->bd_buf[1]);
        if (a->hd_adrs[bank]) ps2_iop_heap_free(p, a->hd_adrs[bank]);
        a->hd_adrs[bank] = hd;
        return a->reply;
    }
    case 0x18: {
        /* amHsynSetHdBd(buf = {bank, .., bd_size (+8), .., .., hd (+0x14)}):
         * replies {0} if a transfer is running; otherwise starts sending buffer 0
         * (min(bd_size, 0x8000) bytes, already sent by the EE) to the bank's SPU2
         * address and replies {1} (or {0} if the transfer was refused). */
        uint32_t bank = rd32(p, buf), total = rd32(p, buf + 8);
        wr32(p, a->reply, 0);
        if (a->voice_trans != -1) return a->reply;
        check_bank(p, fno, bank);
        uint32_t n = (int32_t)total > (int32_t)PS2_AM_BD_BLOCK ? PS2_AM_BD_BLOCK : total; /* signed compare in the module */
        a->filled[0] = n;
        a->filled[1] = 0;
        if (sd_voice_trans(p, a, fno, a->bd_buf[0], a->spu_adrs[bank], n) < 0) return a->reply;
        a->hd_trans = rd32(p, buf + 0x14);
        a->voice_trans = (int32_t)bank;
        a->cur = 0;
        a->total = total;
        a->done = 0;
        wr32(p, a->reply, 1);
        return a->reply;
    }
    case 0x19: /* amHsynCheckTransBd: {-1} when no transfer runs, else the buffer in transfer */
        wr32(p, a->reply, a->voice_trans == -1 ? (uint32_t)-1 : a->cur);
        return a->reply;
    case 0x1a: { /* amHsynSetTransBd(buf = {buffer, size}): the EE filled that buffer; replies {0} */
        uint32_t i = rd32(p, buf);
        if (i > 1) fault(p, fno, "AMSOUND: buffer number other than 0 or 1 (writes outside the module's table)");
        a->filled[i] = rd32(p, buf + 4);
        wr32(p, a->reply, 0);
        return a->reply;
    }
    case 0x1b: {
        /* amHsynAssignHdBd(buf = {src, dst}): sceHSyn_AllSoundOff(dst), then
         * sceHSyn_Load(dst, BD of bank src, HD of bank src) - the HD given to
         * function 0x18 if src is the bank in transfer. A failed load frees the
         * HD of dst (never here: the load is recorded, see hsyn_load). Replies NULL. */
        uint32_t src = rd32(p, buf), dst = rd32(p, buf + 4);
        check_bank(p, fno, src);
        check_bank(p, fno, dst);
        ++a->sound_offs;
        ps2_hsyn_sound_off(&a->hsyn, dst, out_frame(p->c->clock));
        uint32_t hd = a->voice_trans == (int32_t)src ? a->hd_trans : a->hd_adrs[src];
        if (hsyn_load(a, dst, a->spu_adrs[src], hd) != 0 && a->hd_adrs[dst]) {
            ps2_iop_heap_free(p, a->hd_adrs[dst]);
            a->hd_adrs[dst] = 0;
        }
        return 0;
    }
    case 0x11: {
        /* amMidiReadySq (0x32e8), buf = {id, size}: while a BD is in transfer
         * replies {-1}. Otherwise amMidiStopAll(id), then AllocSysMemory(0,
         * size, 0) (the previous block is not freed here) and replies
         * {address} (0 if no memory) in _am_midi_ret, where the EE sends the
         * MIDI data. */
        int32_t id = (int32_t)rd32(p, buf);
        uint32_t size = rd32(p, buf + 4);
        if (a->voice_trans != -1) { ++a->midi_ready_refused; wr32(p, a->midi_reply, (uint32_t)-1); return a->midi_reply; }
        midi_stop_all(p, a, fno, id);
        uint32_t m = ps2_iop_heap_alloc(p, size);
        a->midi_ready = m;
        ++a->midi_readies;
        wr32(p, a->midi_reply, m);
        return a->midi_reply;
    }
    case 0x12: {
        /* amMidiSetSq (0x33a8), buf = {id, -, -, data}: the previous data of
         * the sequence is freed (FreeSysMemory), the new one loaded
         * (sceMidi_Load, result ignored); every channel and SysEx go to stream
         * id, no callbacks; block 0 selected, at time 0. Replies NULL. The
         * module has one sequence: another id writes past its tables. */
        int32_t id = (int32_t)rd32(p, buf);
        ++a->midi_set_calls;
        if (id != 0) fault(p, fno, "AMSOUND: MIDI sequence id other than 0 (written past the module's tables)");
        if (a->midi_data) ps2_iop_heap_free(p, a->midi_data); /* a block not from the heap is left ⚠ */
        a->midi_data = rd32(p, buf + 0xc);
        ps2_midi_load(p, a, 0);
        a->midi.sysmask = 1;
        for (int c = 0; c < 16; ++c) a->midi.chmask[c] = 1;
        ps2_midi_select(p, a, fno, 0, 0);
        ps2_midi_set_location(p, a, fno, 0, 0);
        return 0;
    }
    case 0x13: {
        /* amMidiPlaySq (0x3600), buf = {id}: replies {0} in _am_midi_ret while
         * a BD transfer runs on a port of the sequence's channels (bit
         * voice_trans & 31 of their masks: -1 tests port 31, never set);
         * otherwise block 0 from time 0 and sceMidi_MidiPlaySwitch(1): {1} and
         * the sequence's byte set if it plays, {0} if refused. */
        int32_t id = (int32_t)rd32(p, buf);
        ++a->midi_play_calls;
        if (id != 0) fault(p, fno, "AMSOUND: MIDI sequence id other than 0 (reads outside the module's tables)");
        wr32(p, a->midi_reply, 0);
        uint32_t mask = 0;
        for (int c = 0; c < 16; ++c) mask |= a->midi.chmask[c];
        if (mask >> ((uint32_t)a->voice_trans & 31) & 1) { ++a->midi_play_refused; return a->midi_reply; }
        ps2_midi_select(p, a, fno, 0, 0);
        ps2_midi_set_location(p, a, fno, 0, 0);
        if (ps2_midi_play_switch(p, a, fno, 0, 1) != 0) { ++a->midi_play_refused; return a->midi_reply; }
        a->midi_playing = 1;
        wr32(p, a->midi_reply, 1);
        return a->midi_reply;
    }
    case 0x15: {
        /* amMidiSetVolume (0x38d4), buf = {id, -, ch (-1: every channel),
         * u8 vol at +0xc}: sceMidi_MidiVolumeChange(id, ch & 0xff, vol) for
         * the id, or for each sequence (id 0) when id is -1. Another id is
         * refused by MODMIDI. Replies NULL. */
        int32_t id = (int32_t)rd32(p, buf);
        uint32_t ch = rd32(p, buf + 8);
        ++a->midi_volume_calls;
        if (ch == 0xffffffffu) ch = 0xff;
        ps2_midi_volume_change(a, id == -1 ? 0u : (uint32_t)id, ch & 0xff, *ps2_iop_mem(p, buf + 0xc, 1));
        return 0;
    }
    case 0x16: {
        /* amMidiSetTempo (0x39ec), buf = {id, -, bpm}: for the id (or each
         * sequence when -1) whose byte _am_midi_sqid_num[id] is set (it plays),
         * sceMidi_MidiSetAbsoluteTempo(id, bpm & 0xff). Replies NULL. Another
         * id reads past the 1-byte table. */
        int32_t id = (int32_t)rd32(p, buf);
        uint32_t bpm = rd32(p, buf + 8);
        ++a->midi_tempo_calls;
        if (id != 0 && id != -1) fault(p, fno, "AMSOUND: MIDI sequence id other than 0 or -1 (reads outside the module's 1-byte table)");
        if (a->midi_playing) ps2_midi_set_abs_tempo(p, a, fno, 0, bpm & 0xff);
        return 0;
    }
    case 0x14: {
        /* amMidiStopSq(buf = {int id, int off}): id -1: amMidiStopAll(0), then
         * buf[0] = 15 and amHsynSoundOff(buf) (port 15); otherwise
         * amMidiStopAll(id), then amHsynSoundOff(buf) (port id) if off != 0.
         * amMidiStopAll(id) reads the signed byte _am_midi_sqid_num[id] (a 1-byte
         * table, gp - 0x7fb0): if not 0, sceMidi_MidiPlaySwitch(ctx, id, 0)
         * and the byte cleared. Another id reads past the table:
         * fault. Replies NULL. */
        int32_t id = (int32_t)rd32(p, buf);
        ++a->midi_stop_calls;
        if (id != -1 && id != 0) fault(p, fno, "AMSOUND: MIDI sequence id other than 0 or -1 (reads outside the module's 1-byte table)");
        midi_stop_all(p, a, fno, 0);
        if (id == -1) {
            wr32(p, buf, PS2_AM_HSYN_PORTS - 1);
            hsyn_sound_off(p, a, PS2_AM_HSYN_PORTS - 1);
        } else if (rd32(p, buf + 4)) {
            hsyn_sound_off(p, a, id);
        }
        return 0;
    }
    case 0x1f: { /* amHsynSetVolume (0x2b5c), buf = {int port, -, u16 vol at +8}: port -1: every
                  * port 0-15, otherwise that port (see hsyn_set_volume); replies NULL */
        int32_t port = (int32_t)rd32(p, buf);
        uint16_t vol = rd16(p, buf + 8);
        ++a->set_volume_calls;
        if (port == -1)
            for (int i = 0; i < PS2_AM_HSYN_PORTS; ++i) hsyn_set_volume(a, i, vol);
        else
            hsyn_set_volume(a, port, vol);
        return 0;
    }
    case 7: {
        /* amSesqPlaySq (0x1110), buf = {grp, set, seq (byte at +8)}: _am_sesq_ret
         * = -1; port = env +0xc, or that of the first pair whose set byte equals
         * set (word compare), unless the pair's port is 0xff. -1 if a BD
         * transfer goes to that bank number (_am_hsyn_voice_trans == port) or the
         * group already has 16 handles. Else sceSESq_SelectSeq(ctx, grp, set,
         * seq) (-1 on failure) and sceSESq_SeqPlaySwitch(.., 1): on failure
         * UnselectSeq and a NULL reply. Otherwise the handle goes to the first
         * free entry of _am_sesq_sqid[grp], the count grows and the reply holds
         * the handle. grp is not checked (undefined past 6). */
        int32_t grp = (int32_t)rd32(p, buf);
        uint32_t set = rd32(p, buf + 4);
        uint8_t seq = *ps2_iop_mem(p, buf + 8, 1);
        ++a->sesq_play_calls;
        if (grp < 0 || grp >= PS2_AM_SESQ_GROUPS)
            fault(p, fno, "AMSOUND: sequence group past the module's tables (undefined in the module)");
        struct Ps2AmSesq* q = &a->sesq[grp];
        wr32(p, a->sesq_reply, (uint32_t)-1);
        uint32_t port = q->def_port;
        for (int i = 0; i < PS2_AM_SESQ_PORTS; ++i)
            if (q->pset[i] == set) { if (q->port[i] != 0xff) port = q->port[i]; break; }
        if ((uint32_t)a->voice_trans == port || q->count == 16) { ++a->sesq_play_refused; return a->sesq_reply; }
        int i = 0;
        while (q->sqid[i] != -1) ++i;    /* a free entry exists: count < 16 */
        int32_t r = ps2_sesq_select(p, a, fno, (uint32_t)grp, (uint8_t)set, seq);
        if (r < 0) { ++a->sesq_play_refused; return a->sesq_reply; }
        if (ps2_sesq_play_switch(p, a, fno, (uint32_t)grp, r, 1) != 0) {
            ps2_sesq_unselect(p, a, fno, (uint32_t)grp, r);
            return 0;
        }
        q->sqid[i] = r;
        ++q->count;
        wr32(p, a->sesq_reply, (uint32_t)r);
        return a->sesq_reply;
    }
    case 9: {
        /* amSesqSetVolume (0x172c), buf = {grp, -, u16 vol at +8}: the low byte
         * of vol (sh then lbu) to env +4 of the group, or of the 7 groups for
         * grp -1. Nothing is passed to MODSESQ here. No check of other values
         * of grp (they write outside _am_sesq_env). Replies NULL. */
        int32_t grp = (int32_t)rd32(p, buf);
        uint8_t vol = (uint8_t)rd16(p, buf + 8);
        ++a->sesq_set_volume_calls;
        if (grp == -1) {
            for (int i = 0; i < PS2_AM_SESQ_GROUPS; ++i) a->sesq[i].volume = vol;
            return 0;
        }
        if (grp < 0 || grp >= PS2_AM_SESQ_GROUPS)
            fault(p, fno, "AMSOUND: sequence group past the module's tables (undefined in the module)");
        a->sesq[grp].volume = vol;
        return 0;
    }
    case 0x0a: {
        /* amSesqGetVolume (0x185c), buf = {grp}: _am_sesq_ret[0] = the volume
         * byte of the group (env +4, lbu: 0 before function 5, then 0x7f);
         * replies _am_sesq_ret. No check of grp: 7 and above (or negative) read
         * outside _am_sesq_env. amSesqSetVolume (function 9) is not written, so
         * only function 5 changes the volume here. */
        int32_t grp = (int32_t)rd32(p, buf);
        if (grp < 0 || grp >= PS2_AM_SESQ_GROUPS)
            fault(p, fno, "AMSOUND: sequence group past the module's tables (undefined in the module)");
        ++a->sesq_get_volume_calls;
        wr32(p, a->sesq_reply, a->sesq[grp].volume);
        return a->sesq_reply;
    }
    case 0x0f: { /* amSeinNoteOn (0x3d44); replies NULL (the result of sceSEIn_PutMsg is dropped) */
        uint32_t port = rd32(p, buf), id = rd32(p, buf + 4), vel = rd32(p, buf + 0x10);
        int32_t mod = (int32_t)rd32(p, buf + 0x18);
        uint32_t msg = 0xa0u | (rd32(p, buf + 8) & 0x7fu) << 8 | (rd32(p, buf + 0xc) & 0x7fu) << 16 | (vel & 0x7fu) << 24;
        uint32_t ext = 0;                                   /* vel 0: extra bytes 0 */
        if (vel) {
            ext = rd32(p, buf + 0x14);
            if (mod >= 0) ext |= ((uint32_t)mod & 0x7fu) << 8 | ((uint32_t)mod & 0x3f80u) << 9;
        }
        ++a->sein_calls;
        if (port >= PS2_AM_SEIN_PORTS) { ++a->sein_ignored; return 0; } /* MODSEIN export 8: -1 */
        ++a->sein_msgs[port];
        a->sein_last_id[port] = id;
        for (int i = 0; i < 4; ++i) a->sein_last[port][i] = (uint8_t)(msg >> (8 * i));
        for (int i = 0; i < 3; ++i) a->sein_last[port][4 + i] = (uint8_t)(ext >> (8 * i));
        /* MODSEIN export 8: fe 01, id, the 4 message bytes and 3 extra bytes, to
         * the stream of HSYN port 9 + port, read at the next tick */
        if (ps2_hsyn_put(&a->hsyn, 9 + port, id, a->sein_last[port], 7) < 0) ++a->sein_overruns;
        return 0;
    }
    case 0x21: /* amHsynSoundOff(buf = {int port}): see hsyn_sound_off; replies NULL */
        hsyn_sound_off(p, a, (int32_t)rd32(p, buf));
        return 0;
    default:
        fault(p, fno, "AMSOUND: function not implemented yet");
    }
}
