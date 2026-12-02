/* FR : Pilote SDR (accès à LIBSD) réécrit en natif. */
/* Native IOP side of SDRDRV.IRX (DEC-022): see ps2_iop_sdr.h and
 * docs/technical/SDR_PHASE5.md. Offsets in comments are those of the
 * module's .text, whose behaviour is reproduced. */
#include "runtime/ps2_iop_sdr.h"
#include "runtime/ps2_iop.h"

#include <stdlib.h>
#include <string.h>

PS2_NORETURN static void fault(Ps2Iop* p, uint32_t fno, const char* what) { ps2_iop_fault(p, PS2_SDR_SID, fno, what); }

/* LIBSD functions behind the commands 0x8000-0x8170 (export numbers 4-27 of
 * LIBSD; names from the AMSOUND.IRX symbols where it imports the same
 * export, the others from the public LIBSD export list, see SDR_PHASE5.md) */
static const char* const libsd_cmd[0x18] = {
    "sceSdInit", "sceSdSetParam", "sceSdGetParam", "sceSdSetSwitch", "sceSdGetSwitch", "sceSdSetAddr",
    "sceSdGetAddr", "sceSdSetCoreAttr", "sceSdGetCoreAttr", "sceSdNote2Pitch", "sceSdPitch2Note",
    "sceSdProcBatch", "sceSdProcBatchEx", "sceSdVoiceTrans", "sceSdBlockTrans", "sceSdVoiceTransStatus",
    "sceSdBlockTransStatus", NULL, NULL, "sceSdSetEffectAttr", "sceSdGetEffectAttr",
    "sceSdClearEffectWorkArea", "sceSdSetTransIntrHandler", "sceSdSetSpu2IntrHandler",
};

static int valid_prio(int32_t v) { return v >= 9 && v <= 0x7b; } /* (v - 9) < 0x73 */

/* "thpri=MAIN[,CALLBACK]" (start, 0x0-0x1f8); a bad value prints "invalid
 * priority" and takes 0x18 */
static void parse_thpri(Ps2IopSdr* s, const char* a) {
    if (strncmp(a, "thpri=", 6)) return;
    const char* q = a + 6;
    if (*q >= '0' && *q <= '9') {
        int32_t v = (int32_t)strtol(q, NULL, 10);
        s->main_prio = valid_prio(v) ? v : 0x18;
    }
    while (*q >= '0' && *q <= '9') ++q;
    if (*q == ',' && q[1] >= '0' && q[1] <= '9') {
        int32_t v = (int32_t)strtol(q + 1, NULL, 10);
        s->cb_prio = valid_prio(v) ? v : 0x18;
    }
    /* "callback th. priority is higher than main th. priority." */
    if (s->cb_prio < s->main_prio) s->cb_prio = s->main_prio;
}

int ps2_iop_sdr_start(Ps2Iop* p, const char* args, uint32_t nargs) {
    Ps2IopSdr* s = calloc(1, sizeof *s);
    if (!s) fault(p, 0, "out of host memory");
    free(p->sdr);
    p->sdr = s;
    s->reply = ps2_iop_static(p, 0x40);
    s->main_prio = s->cb_prio = 0x18;
    for (uint32_t i = 0; i < nargs;) {
        const char* a = args + i;
        size_t n = 0;
        while (n < nargs - i && a[n]) ++n;
        char arg[64] = {0};
        memcpy(arg, a, n < sizeof arg - 1 ? n : sizeof arg - 1);
        parse_thpri(s, arg);
        i += (uint32_t)n + 1;
    }
    return 1;
}

static uint32_t W(Ps2Iop* p, uint32_t a) {
    const uint8_t* b = ps2_iop_mem(p, a, 4);
    return (uint32_t)b[0] | (uint32_t)b[1] << 8 | (uint32_t)b[2] << 16 | (uint32_t)b[3] << 24;
}

/* sdr RPC function (0x410): reply word cleared, then dispatch on cmd & 0xfff0;
 * the reply is always the module's 16-byte result area (0xfe0) */
uint32_t ps2_iop_sdr_call(Ps2Iop* p, uint32_t fno, uint32_t buf, uint32_t ssize) {
    Ps2IopSdr* s = p->sdr;
    (void)ssize;
    ++s->calls;
    uint8_t* r = ps2_iop_mem(p, s->reply, 0x40); /* word 0 cleared, then set to the result */
    uint32_t cmd = fno & 0xfff0u;
    int32_t result = 0;
    if (cmd >= 0x8000u && cmd <= 0x8170u && libsd_cmd[(cmd - 0x8000u) >> 4]) {
        ++s->per_cmd[(cmd - 0x8000u) >> 4];
        fault(p, fno, "SDRDRV: LIBSD service not implemented yet");
    } else if (cmd == 0x8f10u) { /* 0x27c: thread priorities (main, callback) */
        int32_t m = (int32_t)W(p, buf + 4), c = (int32_t)W(p, buf + 8);
        ++s->prio_cmds;
        if (!valid_prio(m) || !valid_prio(c)) result = -0x193;
        else {
            if (c < m) c = m; /* "callback th. priority is higher than main th. priority." */
            s->main_prio = m;
            s->cb_prio = c;
        }
    } else if (cmd >= 0x9000u && cmd <= 0x90f0u) {
        /* user commands: table of 16 functions (0xff0), cleared at start, filled
         * only by other IOP modules through the driver's exports; nothing here
         * registers one, so the entry is NULL and the reply stays 0 */
        ++s->user_cmds;
    } else if (cmd == 0xe620u) { /* 0x990: callback thread, created once per call */
        ++s->cb_threads;
    } else { /* "SDR driver ERROR: unknown command %d" (prints word 0 of the request) */
        ++s->unknown;
    }
    r[0] = (uint8_t)result; r[1] = (uint8_t)(result >> 8); r[2] = (uint8_t)(result >> 16); r[3] = (uint8_t)(result >> 24);
    return s->reply;
}
