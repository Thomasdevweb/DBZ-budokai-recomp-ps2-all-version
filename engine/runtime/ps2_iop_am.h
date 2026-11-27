/* Native IOP side of the game's sound driver AMSOUND.IRX (DEC-021). The
 * module is never loaded or executed: its RPC protocol is established by
 * static analysis of the module (read as data, with its symbol table) and of
 * the game's EE code, and reimplemented here in C. AMSOUND sits on Sony's
 * CSL sound modules (MODHSYN, MODSESQ, MODMIDI, MODSEIN), whose services are
 * replaced here as far as the game uses them.
 * docs/technical/AMSOUND_PHASE5.md lists the rules. Any function not
 * implemented faults with PS2_FAULT_IOP so that the boundary is visible. */
#ifndef PS2_IOP_AM_H
#define PS2_IOP_AM_H

#include <stdint.h>

#include "runtime/ps2_hsyn.h"

#ifdef __cplusplus
extern "C" {
#endif

struct Ps2Iop;

#define PS2_AM_SID 0x11u      /* amStartThread: sceSifRegisterRpc(.., 0x11, amRpcServer, ..) */
#define PS2_AM_SVRBUF 0x100u  /* _am_snd_argbuf */
#define PS2_AM_FUNCS 0x23     /* amRpcServer table, entries 0x00-0x22 (0: none) */
#define PS2_AM_BANKS 16       /* HD/BD bank slots of the HSYN context */
#define PS2_AM_SPU_BASE 0x5010u /* added to every SPU2 bank address (amHsynSetup, amHsynSetSpuMap) */
#define PS2_AM_SPU_RAM (2u * 1024u * 1024u) /* SPU2 local memory, bytes (2 MiB) */
#define PS2_AM_BD_BLOCK 0x8000u  /* BD transfer buffers of the HSYN context (amHsynInitModuleContext) */
#define PS2_AM_TICK_US 4167u     /* amSoundATick timer period (amInitThread) */
#define PS2_AM_SESQ_GROUPS 7     /* _am_sesq_env: 7 groups of 0x13c8 bytes (amSesqInitModuleContext) */
#define PS2_AM_SEIN_PORTS 6      /* _am_sein_grp +8: 6 SEIn output streams of 0x408 bytes (amSeinInitModuleContext) */
#define PS2_AM_SESQ_PORTS 32     /* entries reset to 0xff by amSesqReadySq (env +0x10, 2 bytes each) */
#define PS2_AM_SESQ_OUTS 9       /* MODSESQ output streams (_am_sesq_out_bfctx: 9 entries) */
#define PS2_AM_SESQ_TICK (0x1047u << 7) /* sceSESq_Init(ctx, 0x1047): added to a slot's remainder at each tick */
#define PS2_AM_HSYN_PORTS 16     /* _am_hsyn_ctx port table: 0x20 entries, two per port (amHsynInitModuleContext) */

typedef struct Ps2IopAm {
    uint8_t init;             /* _am_snd_init: set by amInitModules (function 1) */
    /* _am_hsyn_spu_adrs: SPU2 address of each bank's BD (sound samples, bytes),
     * entry 16 as written by amHsynSetup (end of the area ⚠); _am_hsyn_hd_adrs */
    uint32_t spu_adrs[PS2_AM_BANKS + 1];
    uint32_t hd_adrs[PS2_AM_BANKS];
    uint64_t spu_maps;        /* function 3 calls (amHsynSetSpuMap) */
    /* function 0x22 (amHsynSetEffectAttr): what the module asks of MODHSYN /
     * LIBSD for each SPU2 core. Recorded, and given to the native reverb of
     * the core (ps2_hsyn_set_reverb, DEC-066). */
    struct Ps2AmEffect {
        uint8_t set;          /* sceHSyn_SetEffectAttr called for this core */
        uint8_t cleared;      /* sceSdClearEffectWorkArea(core, 1, mode) called */
        uint32_t mode;        /* as passed to MODHSYN: request's mode | 0x100 */
        uint16_t depth_l, depth_r;
        uint32_t delay, feedback;
        uint32_t clear_mode;  /* request's mode, as passed to the clear */
    } effect[2];
    uint32_t sd_param_800[2]; /* sceSdSetParam(0x800 | core, v) (SD_P_MMIX ⚠ name not verified) */
    uint64_t effect_calls;
    /* function 0x1d (amHsynSetMasterVolume): sceSdSetParam(0x980 | core, v) and
     * (0xa80 | core, v) for both cores (SD_P_MVOLL / SD_P_MVOLR ⚠ names from the
     * LIBSD numbering, not verified). Recorded for the future mixer. */
    uint16_t master_vol[2][2]; /* [core][0 = left, 1 = right] */
    uint64_t master_vol_calls;
    /* functions 0x17-0x1b: HD/BD banks (amHsynReadyHdBd .. amHsynAssignHdBd)
     * and the BD transfer of the 240 Hz thread (amHsynVoiceTrans). */
    uint32_t reply;           /* _am_hsyn_ret (IOP, 0x200 bytes) */
    uint32_t bd_buf[2];       /* _am_hsyn_buffer: two IOP buffers of 0x8000 bytes */
    int32_t voice_trans;      /* bank whose BD is being transferred, -1: none */
    uint32_t cur;             /* _am_hsyn_r_buffer: buffer being transferred (0 / 1) */
    uint32_t filled[2];       /* _am_hsyn_data: bytes the EE declared in each buffer (0: free) */
    uint32_t total, done;     /* _am_hsyn_size: BD size; _am_hsyn_trans_size: offset of the block in transfer */
    uint32_t hd_trans;        /* _am_hsyn_hd_trans: HD address given with the transfer (amHsynSetHdBd) */
    uint8_t* spu_ram;         /* PS2_AM_SPU_RAM bytes: BD samples written by sceSdVoiceTrans */
    uint64_t tick_period, next_tick; /* guest cycles; next tick of amSoundATick */
    struct Ps2AmBank {        /* banks handed to MODHSYN (sceHSyn_Load) */
        uint8_t loaded;
        uint32_t spu, hd;     /* BD address in SPU2 memory, HD address in IOP memory */
    } bank[PS2_AM_BANKS];
    uint64_t ticks, loads, sound_offs, transfers, spu_bytes;
    /* functions 4-0x0a: sound-effect sequences per group. AMSOUND's part
     * (amSesqReadySq .. amSesqGetVolume) and MODSESQ's (sceSESq_*, the SE
     * sequencer, reimplemented in ps2_iop_sesq.c) share one environment per
     * group: _am_sesq_env, 0x13c8 bytes, offsets below. */
    uint32_t sesq_reply;      /* _am_sesq_ret (IOP, 0x40 bytes) */
    struct Ps2AmSesq {
        uint32_t ready;       /* last block allocated by function 4 (diagnostic) */
        uint32_t data;        /* _am_sesq_in_bfctx[grp] +4: data given to function 5 */
        uint8_t loaded;       /* sceSESq_Load called (whatever its result) */
        uint8_t volume, panpot; /* env +4, +5 */
        uint16_t timescale;   /* env +6 */
        uint32_t flags;       /* env +8: bit 0 loaded / a sequence selected, bit 1 a sequence plays */
        uint32_t def_port;    /* env +0xc: output port of the group (sceSESq_Init 0xff, function 4: grp) */
        uint8_t pset[PS2_AM_SESQ_PORTS]; /* env +0x10 + 2 * i: set number of an output-port pair */
        uint8_t port[PS2_AM_SESQ_PORTS]; /* env +0x11 + 2 * i: its output port */
        /* MODSESQ data block (env +0x50): chunks of the loaded data (IOP addresses) */
        uint32_t sequ, sesq, sesg;
        uint8_t bvol, bpan;   /* +0xc, +0xd: from the Sesq chunk (+0x14, +0x15) */
        uint16_t bts;         /* +0xe: Sesq +0x16 */
        uint8_t bvol2, bpan2; /* +0x10, +0x11: same values, used for velocity and pan */
        uint16_t bts2;        /* +0x12 */
        uint32_t mask, play;  /* +0x14 selected slots, +0x18 playing slots (bit per slot) */
        struct Ps2AmSesqSlot { /* +0x78 + 0x98 * i */
            uint32_t handle;  /* +0: word 8 of the sequence header */
            uint8_t set, seq; /* +4, +5 (0xff when free) */
            uint32_t data, rd; /* +8 first message, +0xc read address (IOP) */
            uint32_t status;  /* +0x10: 1 selected, 2 plays, 4 ended (0xff), 0x100 freed at the end */
            uint32_t now;     /* +0x14: time reached, in steps of incr */
            uint8_t vol[4], pan[4]; /* +0x18-0x1f: [0] sequence, [1] working copy, [2] set, [3] working copy */
            uint16_t ts[4];   /* +0x20-0x26: sequence, working copy, set, spare (1000) */
            uint32_t frac, at, incr; /* +0x28 tick remainder, +0x2c time of the next message, +0x30 */
            uint32_t id;      /* +0x34: record id (-1: port, group, slot, 0xf1) */
        } slot[32];
        /* AMSOUND: _am_sesq_sqid[grp] (16 sequence handles, -1 free), count at 0x6d70 + 2 * grp */
        int32_t sqid[16];
        int16_t count;
    } sesq[PS2_AM_SESQ_GROUPS];
    /* records MODSESQ appends to the 9 output streams (_am_sesq_out_bfctx, 0x408
     * bytes each), read by MODHSYN at its tick: counted here per port, the
     * records go to the native MODHSYN (hsyn below). pos: bytes since the last
     * tick (MODHSYN empties the stream at each tick, 0x173c). */
    struct Ps2AmSesqOut {
        uint32_t pos;
        uint64_t msgs, overruns;
        uint8_t last[22];     /* last record: fe 01, 4 id bytes, message */
        uint8_t last_len;
    } sesq_out[PS2_AM_SESQ_OUTS];
    uint32_t sesq_last_slot;  /* MODSESQ 0x2b70: last slot given (round robin over all groups) */
    uint8_t sesq_log[8][24];  /* diagnostics: the last 8 records, byte 0 = port, byte 1 = length, then the record */
    uint32_t sesq_log_n;      /* records logged (index of the next one: n % 8) */
    uint64_t sesq_play_calls, sesq_play_refused, sesq_selects, sesq_ends, sesq_cuts, sesq_unknown;
    uint64_t sesq_readies, sesq_loads, sesq_stop_alls;
    /* function 8 (amSesqStopSq): stops of one sequence (sceSESq_SeqIsInPlay then
     * sceSESq_SeqPlaySwitch off; nothing plays yet: function 7 is not written),
     * of whole groups (amSesqStopAll), and the note cuts they ask (through
     * hsyn_sound_off, counted with function 0x21). */
    uint64_t sesq_stop_calls, sesq_seq_stops;
    uint64_t sesq_get_volume_calls, sesq_set_volume_calls; /* functions 0x0a, 9 */
    /* function 0x21 (amHsynSoundOff): note-offs asked of MODHSYN per HSYN
     * port, sceHSyn_SEAllNoteOff for ports 0-14, sceHSyn_AllNoteOff for 15.
     * Counted here; the voices of the port get a key-off (ps2_hsyn.c). Entry 15 is only
     * reached by a port of 0x8000000f (2 * port + 1 wraps in MODHSYN's check). */
    uint64_t se_note_offs[PS2_AM_HSYN_PORTS];
    uint64_t all_note_offs;   /* port 15 */
    uint64_t sound_off_calls, sound_off_ignored; /* ignored: port refused by MODHSYN (see hsyn_port) */
    /* function 0x1f (amHsynSetVolume): sceHSyn_SetVolume(ctx, port, vol), the
     * 16-bit volume of an HSYN port (MODHSYN export 10 stores it in the port's
     * environment, +0x14 of its table entry), also given to the native
     * voices (ps2_hsyn.c). Bit i of port_vol_set: port i was set. */
    uint16_t port_vol[PS2_AM_HSYN_PORTS];
    uint16_t port_vol_set;
    uint64_t set_volume_calls, set_volume_ignored;
    /* function 0x0f (amSeinNoteOn), buf = {port, id, b8, b12, vel, ext, mod} (words):
     * one message 0xa0 | (b8 & 0x7f) << 8 | (b12 & 0x7f) << 16 | (vel & 0x7f) << 24
     * plus 3 extra bytes, appended by MODSEIN (sceSEIn_PutMsg, export 7, then
     * export 8) to the SEIn stream of the port, which feeds HSYN port 9 + port
     * (amHsynInitModuleContext), queued for the native MODHSYN. A port
     * >= 6 (unsigned) is refused by MODSEIN. */
    uint64_t sein_calls, sein_ignored;
    uint64_t sein_msgs[PS2_AM_SEIN_PORTS];
    uint32_t sein_last_id[PS2_AM_SEIN_PORTS];
    uint8_t sein_last[PS2_AM_SEIN_PORTS][7]; /* message bytes 0-3 then extra bytes 0-2 */
    /* function 0x14 (amMidiStopSq): _am_midi_sqid_num[0], set by amMidiPlaySq
     * (0x13, not written yet), cleared by amMidiSetup and by a stop, which then
     * asks MODMIDI for sceMidi_MidiPlaySwitch(ctx, 0, 0) (recorded only). */
    uint8_t midi_playing;
    uint64_t midi_stop_calls, midi_play_switch_offs;
    /* function 0x11 (amMidiReadySq): block allocated for the EE's MIDI data,
     * answered in _am_midi_ret (midi_reply); function 0x12 attaches it */
    uint32_t midi_reply, midi_ready;
    uint64_t midi_readies, midi_ready_refused;
    /* functions 0x12-0x16: MODMIDI (sceMidi_*, the MIDI sequencer, its MIDI
     * path reimplemented in ps2_iop_midi.c; docs/technical/MODMIDI_ANALYSIS.md).
     * AMSOUND has one sequence (id 0): _am_midi_in_bfctx entry 0 (data) and
     * its environment at 0x15300 (offsets below; B = env + 0x54). */
    uint32_t midi_data;       /* _am_midi_in_bfctx[0] +4: data given to function 0x12 */
    uint32_t midi_step;       /* MODMIDI 0x3bf0: sceMidi_Init's second argument << 7 */
    struct Ps2AmMidi {
        uint32_t flags;       /* env +0xc: 1 loaded, 2 plays, 4 ended (meta 2f), 8 no loop jump */
        int32_t block;        /* env +4: selected block, -1 none */
        uint32_t now;         /* env +8: time reached, in MIDI steps */
        uint16_t chmask[16];  /* env +0x10 + 2 * ch: output streams of a channel (bit per stream) */
        uint16_t sysmask;     /* env +0x30: output streams of SysEx messages */
        uint32_t sequ, midi, song; /* B +0, +4, +8: chunks of the loaded data (IOP addresses) */
        uint32_t table;       /* B +0xc: the block's Ax table, 0 when none */
        uint32_t start, rd;   /* B +0x10 first event, +0x14 read address */
        uint32_t at, frac, incr; /* B +0x18 time of the next event, +0x1c tick remainder, +0x20 step */
        uint32_t div, tempo, rel; /* B +0x24 steps per quarter note, +0x28 us per quarter, +0x2c factor (0x100 = 1) */
        uint8_t running, nodelta, master; /* B +0x30 running status, +0x31 no delta follows, +0x32 volume */
        uint8_t nrpn_msb, nrpn_val; /* B +0x33, +0x34: NRPN 0x63 and the value of 0x06 */
        uint16_t used;        /* B +0x36: channels that sent a message since the last notes-off */
        uint8_t vol[16], vol2[16]; /* B +0x38 + ch, +0x48 + ch */
        struct Ps2AmMidiCh {  /* B +0x58 + 12 * ch: last values (0xff unknown, not resent) */
            uint8_t prog, bank, mod, breath, porta, vol, pan, expr, sustain, porta_sw;
            uint16_t pitch;   /* +0xa: data bytes of the last Ex message (0xffff unknown) */
        } ch[16];
        struct Ps2AmMidiLoop { /* B +0x174 + 12 * i */
            uint8_t id, count, running, nodelta;
            uint32_t at, rd;
        } loop[8];
    } midi;
    /* the MIDI output stream (_am_midi_out_bfctx 0x15530, 0x408 bytes, data at
     * +8): raw MIDI bytes read by MODHSYN at its tick (port 15, DEC-071: the
     * bytes go to ps2_hsyn_midi_put). pos is emptied at each tick like the SESQ streams */
    struct Ps2AmMidiOut {
        uint32_t pos;
        uint64_t msgs, bytes, overruns, sysex;
        uint8_t log[16][4];   /* the last 16 messages, byte 0 = length */
        uint32_t log_n;
    } midi_out;
    uint64_t midi_set_calls, midi_play_calls, midi_play_refused, midi_ends, midi_loops;
    uint64_t midi_volume_calls, midi_tempo_calls;
    /* native MODHSYN sound-effect path and SPU2 voices (ps2_hsyn.c, DEC-065):
     * fed by the SESQ and SEIN streams, rendered at each tick, mixed into the
     * PSM output (ps2_iop_cri.c) */
    Ps2Hsyn hsyn;
    uint64_t sein_overruns;   /* MODSEIN export 8: stream full, message dropped */
    /* diagnostics */
    uint64_t calls, illegal, per_fno[PS2_AM_FUNCS];
} Ps2IopAm;

/* Native MODMIDI, MIDI path (ps2_iop_midi.c). id is MODMIDI's sequence
 * number (only 0 exists); calls on another id return -1 like the module. fno is
 * the AMSOUND function reported by a fault. */
void ps2_midi_init(Ps2IopAm* a, uint32_t step);
int32_t ps2_midi_load(struct Ps2Iop* p, Ps2IopAm* a, uint32_t id);
int32_t ps2_midi_select(struct Ps2Iop* p, Ps2IopAm* a, uint32_t fno, uint32_t id, uint32_t block);
int32_t ps2_midi_set_location(struct Ps2Iop* p, Ps2IopAm* a, uint32_t fno, uint32_t id, uint32_t t);
int32_t ps2_midi_play_switch(struct Ps2Iop* p, Ps2IopAm* a, uint32_t fno, uint32_t id, uint32_t mode);
int32_t ps2_midi_volume_change(Ps2IopAm* a, uint32_t id, uint32_t ch, uint32_t vol);
int32_t ps2_midi_volume2(Ps2IopAm* a, uint32_t id, uint32_t ch, uint32_t vol);
int32_t ps2_midi_set_abs_tempo(struct Ps2Iop* p, Ps2IopAm* a, uint32_t fno, uint32_t id, uint32_t bpm);
int32_t ps2_midi_get_abs_tempo(Ps2IopAm* a, uint32_t id);
int32_t ps2_midi_set_rel_tempo(struct Ps2Iop* p, Ps2IopAm* a, uint32_t fno, uint32_t id, uint32_t f);
int32_t ps2_midi_get_rel_tempo(Ps2IopAm* a, uint32_t id);
int32_t ps2_midi_set_tempo(struct Ps2Iop* p, Ps2IopAm* a, uint32_t fno, uint32_t id, uint32_t us);
int32_t ps2_midi_get_tempo(Ps2IopAm* a, uint32_t id);
/* sceMidi_ATick: 1 while a sequence plays */
int ps2_midi_tick(struct Ps2Iop* p, Ps2IopAm* a);

/* LoadModule of AMSOUND.IRX (module start). Returns 1. */
int ps2_iop_am_start(struct Ps2Iop* p);
/* Frees the driver (IOP reboot, ps2_iop_free); NULL is accepted. */
void ps2_iop_am_free(Ps2IopAm* a);
/* Runs the 240 Hz ticks due at the current guest time (also done before each
 * RPC call). */
void ps2_iop_am_sync(struct Ps2Iop* p);
/* Adds the sound-effect voices of output frames ending at guest time
 * end_cycles (48 kHz frames) to lr; gain[2 * core + side]: Q15. */
void ps2_iop_am_mix(struct Ps2Iop* p, uint64_t end_cycles, int16_t* lr, uint32_t n, const int32_t* gain);
/* RPC call to PS2_AM_SID; returns the IOP address of the reply. */
uint32_t ps2_iop_am_call(struct Ps2Iop* p, uint32_t fno, uint32_t buf, uint32_t ssize);

/* Native MODSESQ (ps2_iop_sesq.c), called by the AMSOUND functions; grp must
 * be 0-6 (checked by the callers). fno: function being served, for faults. */
void ps2_sesq_init(Ps2IopAm* a);
int32_t ps2_sesq_load(struct Ps2Iop* p, Ps2IopAm* a, uint32_t grp);
int32_t ps2_sesq_select(struct Ps2Iop* p, Ps2IopAm* a, uint32_t fno, uint32_t grp, uint8_t set, uint8_t seq);
int32_t ps2_sesq_unselect(struct Ps2Iop* p, Ps2IopAm* a, uint32_t fno, uint32_t grp, int32_t slot);
int32_t ps2_sesq_play_switch(struct Ps2Iop* p, Ps2IopAm* a, uint32_t fno, uint32_t grp, int32_t slot, uint32_t mode);
int32_t ps2_sesq_status(struct Ps2Iop* p, Ps2IopAm* a, uint32_t fno, uint32_t grp, int32_t slot);
int32_t ps2_sesq_in_play(struct Ps2Iop* p, Ps2IopAm* a, uint32_t fno, uint32_t grp, int32_t slot);
/* sceSESq_ATick, then the SESQ byte counts emptied as MODHSYN does; returns 1
 * if a sequence still plays. */
int ps2_sesq_tick(struct Ps2Iop* p, Ps2IopAm* a);

#ifdef __cplusplus
}
#endif
#endif
