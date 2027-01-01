#!/usr/bin/env python3
"""Milestones 5.5-5.28 on the real game (SLPS-25174): boot frontier.

Usage: run_game_boot.py <ps2-recomp> <ps2-vurecomp> <c-compiler> <c++-compiler> <source-dir>

Recompiles the whole executable of the ISO named by PS2_TEST_ISO_SLPS25174
(ps2-recomp --select all), links it with the homebrew runner, the runtime,
the native kernel (DEC-018) and the native IOP side of SIF with the disc
image (DEC-019) and the VU1 microprograms found in the ISO (VIF1 FIFO and
registers), and runs it from its ELF entry point.
The game does not finish booting yet: this test freezes how far it gets
(the first unimplemented service it reaches, or the state at a fixed VBLANK
when none is reached before it) and the kernel calls made on
the way, so that a regression in the kernel, the runtime or the analysis
moves the frontier and fails here. When a new service is implemented the
frontier moves on purpose: review it, then update FRONTIER below.

Exit 77 (skipped) without the ISO. Generated files are derived from the
game and stay in a temporary directory removed afterwards.
"""
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile

# Frozen frontier (review before changing). The game has passed its SIF/IOP
# initialisation (SIF commands and RPC, IOP reboot with IOPRP243.IMG,
# LoadModule, cdvdfsv init/mmode/diskready), its GS reset (SetGsCrt,
# GsPutIMR), sceGsResetPath (VIF1 registers and FIFO, GIF_CTRL) and the
# initialisation of the CRI ADX library with the native driver (DEC-020: DTX
# server, SJ ring buffers / memory / chained chunks, SJX and IOPRNA objects).
# It then loads Sony's sound modules (SDRDRV, MODHSYN, MODSESQ, MODSEIN,
# MODMIDI) and the game's AMSOUND.IRX, the memory card and pad modules
# (DEC-023, DEC-024), opens both pad ports (DEC-025: DualShock 2 on port 0,
# port 1 empty), starts two VIF1 transfers through its own DMA queue
# (0x14f320 / 0x14f4c0; the queue writes +0x80 of the channel, accepted
# without effect: DEC-026, ISSUE-051) whose DIRECT sends one GS packet, sets
# the AMSOUND bank map and reverb (functions 3 and 0x22, rmode 0, 5.17),
# installs its VBLANK handler 0x1558b0 (found by the analysis since 5.17),
# which flips the display buffers and calls iFlushCache; PADMAN sees its
# first VBLANKs. It starts EE timer 0 (T0_COUNT = 0, T0_MODE = 0xc82: bus
# clock / 256; native timers since 5.18, DEC-030) and reads it around a
# callback. Since 5.19 the disc commands it needs are native (sceCdStatus,
# sceCdSearchFile with its 0x128-byte request, sceCdDiskReady and sceCdRead
# through the N-command server, DEC-031) and the CRI threads start from their
# entry (recompiler fix, ISSUE-057): it reads CACHE.LST and 20 more requests
# (97 sectors) through the CRI file layer, the ADX driver exchanges 116
# transfers with the EE, its main loop runs one frame per VBLANK (one GS
# packet each). Since 5.20 the AMSOUND bank functions 0x17-0x1b are native
# (DEC-032): the game allocates the HD of bank 0, sends its 0x26000-byte BD
# through the two 0x8000-byte IOP buffers (5 transfers into the native SPU2
# memory, paced by the 240 Hz tick of the driver) and the bank is handed to
# MODHSYN. Since 5.21 the sound-effect sequence functions 4 and 5 are native
# (DEC-033): the game allocates a block for group 0 (amSesqReadySq), sends its
# sequence data there (a Sony "Sequ" chunk) and hands it to MODSESQ
# (amSesqSetSq); it then assigns bank 0 to bank 9 (0x1b) and reads 505
# sectors. Since 5.22 the master volume (AMSOUND function 0x1d, DEC-034) is
# recorded: 0x3fff for both cores, set twice. Since 5.23 (DEC-035) port 0
# holds a raw 8 MB card image, created formatted and empty in the test's
# temporary directory: the game asks sceMcGetInfo (MCSERV function 1) 82 times
# (type 2, formatted, 8000 free clusters), then sceMcGetDir (function 0x0d,
# without waiting for the reply) for /BISLPS-25174DBZ/BISLPS-25174DBZ: no save
# (-4, 5.24, DEC-036). It then shows its logos (BANDAI, Dimps: 22 006 qwords of
# images, 2 787 primitives), fades the master volume out (AMSOUND 0x1d 309
# times, down to 1), cuts the notes of all 16 HSYN ports (AMSOUND 0x21,
# amSoundOff -1, 5.26, DEC-038). Since 5.27 (DEC-040) amMidiStopSq (0x14) is
# native: the game stops MIDI sequence 0 twice (nothing plays: no switch),
# each time cutting HSYN port 0, cuts all ports again, sets the master volume
# back to 0x3fff, reads 160 more sectors, its CRI ADX stream receives its
# first records and the game starts the ADX sound output (PSM_Start, CRI DTX
# function 0x402) after 1 150 VBLANKs. Since 5.28 (DEC-041) the PSM output is
# native (slot conversion at 48 kHz, PSMMIX, half buffers on the guest clock):
# the game no longer reaches an unimplemented service before the cap below,
# so the run is stopped at a fixed VBLANK and the state reached is frozen,
# including how much ADX sound went through the mixer.
VBLANKS = 1500
FRONTIER = f"runner: stopped at VBLANK {VBLANKS} (PS2_RUNNER_VBLANKS)"
# With START pressed at VBLANK 1300 (scripted; the user found this path by
# playing in the live window, 2026-11-25): the game sets the volume of HSYN
# port 15 (AMSOUND 0x1f amHsynSetVolume, 5.29, DEC-043), stops its sound-effect
# group 0 twice with its notes cut (AMSOUND 8 amSesqStopSq, 5.30, DEC-044),
# reads the console clock once (cdvdfsv S-command 1 sceCdReadClock: fixed start
# date + guest time, 5.31, DEC-045), copies RAM to scratchpad through DMA
# channel 9 (1 279 transfers, 163 712 quadwords; channels 8/9, 5.32, DEC-047),
# plays 5 sound-effect notes (AMSOUND 0x0f amSeinNoteOn, SEIn ports 0 and 2,
# 5.33, DEC-048), reads 32 pixels of its Z buffer back from the GS (VIF1_STAT.FDR
# set then cleared, 5.34, DEC-049; TRXDIR 1 and channel 1 "to memory", 8
# quadwords, 5.35, DEC-050), reads and sets a sequence-group volume (AMSOUND
# 0x0a and 9, 5.36, DEC-051), then plays sound-effect sequences through the
# native MODSESQ (AMSOUND 7, 5.37, DEC-052: 253 sequences, each ended by ff,
# 253 records to output port 1), reads its Z buffer back 2 050 times, gets a
# block for its MIDI data (AMSOUND 0x11 amMidiReadySq, 5.38, DEC-053) and hands
# it to the native MODMIDI (AMSOUND 0x12 amMidiSetSq, 5.39, DEC-054: loaded,
# block 0 selected at time 0, nothing played yet). It then reaches no
# unimplemented service before 7 000 VBLANKs: the run is stopped there.
PRESS = "start@1300"
VBLANKS_PRESS = 7000
FRONTIER_PRESS = f"runner: stopped at VBLANK {VBLANKS_PRESS} (PS2_RUNNER_VBLANKS)"
EXPECT_PRESS = [
    "runner: cdvd searches=3 misses=0 last_miss=- scmd: 01 x2 04 x244 22 x1 | reads=245 sectors=20353 ncmd: 01 x245 0e x245",
    "runner: am sesq_stop calls=18 seq_stops=0 stop_alls=23",
    "runner: am sound_off calls=36 ignored=0 port15=10 se: 24 12 12 12 12 12 12 10 10 10 10 10 10 10 10",
    "runner: spr dma from_spr=0/0 to_spr=2558/327424",
    "runner: vif1 stat_writes=6150 fdr_sets=2050 fdr=0 gs_reads=2050/16400 pixels=65600",
    "runner: hw/gs unsupported by reason: hw 2 x1 | gs 2 x2",  # 2 transfers outside the 2048x2048 space (ISSUE-083)
    "runner: am sein calls=270 ignored=0 msgs: 4 0 152 53 61 0 | 0 id=0 last=a0000000000000 | 2 id=85 last=a000427f400000 | 3 id=1200000a last=a000107f400000 | 4 id=1200001e last=a000277f400000",
    "runner: am sesq_volume get=253 set=253 vol: 7f 7f 7f 7f 7f 0 0",
    "runner: am sesq_play calls=253 refused=0 selects=253 ends=253 cuts=0 unknown=0 out: 1:253/0",
    "runner: am midi stops=10 play_switch_offs=0 playing=0",
    "runner: am midi_ready calls=1 refused=0 block=yes",
    "runner: am midi seq set=1 play=0 refused=0 ends=0 loops=0 volume=0 tempo=0 | flags=1 block=0 now=0 tempo_us=500000 | out msgs=0 bytes=0 sysex=0 overruns=0",
    "runner: presses scripted=1 applied=6",
    "runner: am port_volume calls=1 ignored=0 set=8000 vol: 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 100",
]
MODULES = ["SIO2MAN", "LIBSD", "CRI_ADXI", "SDRDRV", "MODHSYN", "MODSESQ", "MODSEIN", "MODMIDI", "AMSOUND", "MCMAN", "MCSERV", "PADMAN"]
EXPECT = [
    "runner: memory card 0: created formatted (card0.ps2)",
    "runner: mc detects=82 infos=82 getdirs=1 getdir_entries=0 port0 type=2 form=1 max_alloc=8001",
    "runner: am master_volume calls=310 core0=3fff/3fff core1=3fff/3fff",
    "runner: am sound_off calls=4 ignored=0 port15=2 se: 4 2 2 2 2 2 2 2 2 2 2 2 2 2 2",
    "runner: am midi stops=2 play_switch_offs=0 playing=0",
    "runner: cdvd searches=3 misses=0 last_miss=- scmd: 04 x66 22 x1 | reads=67 sectors=2269 ncmd: 01 x67 0e x67",
    "runner: timers loads=59331 stores=2984 | t0 mode=82 comp=0 | t1 mode=0 comp=0 | t2 mode=0 comp=0 | t3 mode=0 comp=0",
    "runner: am spu_map=1 5010 2d010 a5010 105010 165010 5010 5010 5010 5010 5010 5010 5010 5010 5010 5010 2d010 1cff80",
    "runner: am effect core0 mode=103 depth=50a/50a delay=0 feedback=0 cleared=1 param800=ff0",
    "runner: am effect core1 mode=103 depth=50a/50a delay=0 feedback=0 cleared=1 param800=fcc",
    # 5.28 (DEC-041): the first ADX stream through the native PSM output, mono at 48 kHz
    "runner: cri rna0 core=0 nch=2 started=1 sfreq=48000 numchan=1 vol=255/255 discard=0 taps=0/1 in_bytes=559104",
    "runner: cri psm halves=2334 mixed_blocks=9336 nonzero_frames=241614 peak=28303",
    "runner: hw/gs unsupported by reason: hw 2 x1 | gs",  # TTE on the GIF channel (ignored)
] + ["runner: iop module %d %s (cdrom0:\\MODULES\\%s.IRX) %s" % (i + 1, m, m, "[native]" if m in ("CRI_ADXI", "SDRDRV", "AMSOUND", "MCSERV", "PADMAN") else "[no native services]")
     for i, m in enumerate(MODULES)]
EXPECT_PARTS = [
    ("runner: iop ", ("reboots=1 ", "modules=12 ", "iop_unsupported=331 ")),  # seven modules without native services, 324 rmode 0 calls
    ("runner: iop unsupported by reason:", (" 0 x7 1 x324",)),  # rmode 0 (called without waiting): AMSOUND functions 3, 0x22, 0x18, 0x1a x4, 5, 0x1b, 0x1d x310, 0x21 x2, 0x14 x2, then the CRI DTX PSM_Start; MCSERV 0x0d
    ("runner: kernel calls:", (" #2 x1 ", " #16 x1 ", " #20 x1 ", " #113 x1 ", " #119 ", " #121 ", " #122 ", " #-104 x1493 ")),  # SetGsCrt, AddIntcHandler, _EnableIntc, GsPutIMR, SIF services, iFlushCache
    ("runner: kernel clock=", (" vblanks=1500 ", " switches=2991 ", "deci2_refused=10 ", "kernel_unsupported=0 ")),
    ("runner: vu1 ", (" runs=16630 ", " kicks=14399 ", " vif_cmds=235319 ", " direct=123641 ", " vu_unsupported=0 ", " vif_unsupported=0 ")),  # sceGsResetPath, the VIF1 transfers of the DMA queue, then the first VU1 microprograms (3D after the logos)
    ("runner: gs ", ("packets=25287 ", " prims=249365 ", " image_qwords=49850 ", " dma=7140 ", "gs_unsupported=0 ", "hw_unsupported=1 ", " d1_sadr=5644/0 ")),  # +0x80 of channel 1 written with 0 at each queued transfer
    # CRI ADX: 40 calls; 20 SJ, 16 SJX, 4 sound outputs (one started: the frontier), 2 DTX channels, 8 records received; no error
    ("runner: cri ", ("calls=40 ", " to_ee=2986 ", " from_ee=2986 ", " records_in=357 ", " records_out=362 ", " sj=24 ", " sjx=16 ", " rna=4 ", " started=1 ", " dtx=2 ", " ignored=0 ", " sj_errors=0 ")),
    ("runner: sdr ", ("calls=0 ", " unknown=0 ", " main_prio=24 ", " cb_prio=24")),  # bound, no command during the boot
    ("runner: mc ", ("calls=86 ", "functions: 01 x82 0d x1 15 x2 fe x1")),  # sceMcInit, two port checks, sceMcGetInfo x82, sceMcGetDir
    ("runner: pad ", ("calls=7 ", " invalid=0 ", " ext=0 ", "commands: 01 x2 06 x1 08 x1 0a x1 10 x1 12 x1")),
    ("runner: pad vblanks=", (" vblanks=1493 ", " frames=2986 ", " searches=4 ", " 0.0 state=6 ", " 1.0 state=0 ", "ds2 id=79 ")),
    ("runner: am ", ("calls=334 ", " init=1 ", " illegal=0 ", "functions: 01 x1 03 x1 04 x1 05 x1 14 x2 17 x1 18 x1 19 x8 1a x4 1b x1 1d x310 21 x2 22 x1")),  # amInitModules, bank map, bank 0 HD/BD, sequences of group 0, bank 0 -> 9, master volume x310, sound off x2, MIDI stop x2, reverb
    # bank 0: BD 0x26000 bytes = 5 transfers into SPU2 memory, then sceHSyn_Load (same bytes as the ISO, checked in 5.20)
    ("runner: am bd ", (" transfers=5 ", " spu_bytes=155648 ", " loads=2 ", " sound_offs=2 ", " voice_trans=-1 ", " total=26000 ", "banks: 0:loaded spu=5010 hd=1521e0 9:loaded spu=5010 hd=0")),
    # group 0: sequence data allocated by function 4 and handed to MODSESQ by function 5 (bytes found in the ISO, checked in 5.21)
    ("runner: am sesq ", ("readies=1 ", " loads=1 ", " stop_alls=1 ", "groups: 0:loaded ready=1529e0 data=1529e0")),
]


def main():
    if len(sys.argv) != 6:
        print(__doc__)
        return 2
    recomp, vurecomp, cc, cxx, src = sys.argv[1:]
    iso = os.environ.get("PS2_TEST_ISO_SLPS25174")
    if not iso:
        print("SKIP: PS2_TEST_ISO_SLPS25174 not set")
        return 77
    engine = os.path.join(src, "engine")
    rt = lambda n: os.path.join(engine, "runtime", n)
    with tempfile.TemporaryDirectory(prefix="ps2-game-boot-") as tmp:
        p = lambda n: os.path.join(tmp, n)
        subprocess.run([recomp, iso, "--select", "all", "--out", p("module.c"), "--image-out", p("image.bin"),
                        "--report", p("r.json")], check=True)
        rep = json.load(open(p("r.json")))
        # -O0: the generated module is large; the frontier must not depend on optimisation
        subprocess.run([cc, "-std=c11", "-O0", "-w", "-I" + engine, "-c", p("module.c"), "-o", p("module.o")], check=True)
        subprocess.run([vurecomp, iso, "--out", p("vu1.c"), "--report", p("vu1.json")], check=True)
        subprocess.run([cc, "-std=c11", "-O0", "-w", "-I" + engine, "-c", p("vu1.c"), "-o", p("vu1.o")], check=True)
        objs = [p("module.o"), p("vu1.o")]
        for f in ("engine/host/ps2_runner.c", "engine/runtime/ps2_runtime.c", "engine/runtime/ps2_fpu.c", "engine/runtime/ps2_vu0.c",
                  "engine/runtime/ps2_kernel.c", "engine/runtime/ps2_timer.c", "engine/runtime/ps2_iop.c", "engine/runtime/ps2_iop_cri.c", "engine/runtime/ps2_iop_am.c", "engine/runtime/ps2_iop_sesq.c", "engine/runtime/ps2_iop_midi.c", "engine/runtime/ps2_hsyn.c", "engine/runtime/ps2_iop_sdr.c", "engine/runtime/ps2_iop_mc.c", "engine/runtime/ps2_mcard.c", "engine/platform/ps2_mcard_store.c", "engine/runtime/ps2_iop_pad.c", "engine/input/ps2_ds2.c", "engine/runtime/ps2_hw.c", "engine/runtime/ps2_ipu.c", "engine/runtime/ps2_vu1.c",
                  "engine/runtime/ps2_vif.c", "engine/runtime/ps2_pipe.c", "engine/graphics/ps2_gs.c", "engine/graphics/ps2_gs_sw.c", "engine/platform/ps2_fiber.c"):
            objs.append(p(os.path.basename(f) + ".o"))
            subprocess.run([cc, "-std=c11", "-O1", "-DPS2_RUNNER_DISC", "-DPS2_RUNNER_VU1", "-I" + engine, "-c", os.path.join(src, f), "-o", objs[-1]], check=True)
        for f in ("engine/iso/ps2_disc.cpp", "engine/iso/iso9660.cpp", "engine/platform/file.cpp"):  # disc access (read only)
            objs.append(p(os.path.basename(f) + ".o"))
            subprocess.run([cxx, "-std=c++20", "-O1", "-I" + engine, "-c", os.path.join(src, f), "-o", objs[-1]], check=True)
        subprocess.run([cxx] + objs + ["-o", p("runner")], check=True)
        env = dict(os.environ, PS2_RUNNER_ISO=iso, PS2_RUNNER_MC_DIR=p("memcards"), PS2_RUNNER_VBLANKS=str(VBLANKS))  # a fresh card, never the user's
        proc = subprocess.run([p("runner"), p("image.bin"), rep["entry"]], capture_output=True, text=True, timeout=600, env=env)
        # second run: the player presses START (scripted, PS2_RUNNER_PRESS), as the
        # user did in the live window: the game takes another path (5.29)
        shutil.rmtree(p("memcards"), ignore_errors=True)
        env2 = dict(env, PS2_RUNNER_PRESS=PRESS, PS2_RUNNER_VBLANKS=str(VBLANKS_PRESS))
        proc2 = subprocess.run([p("runner"), p("image.bin"), rep["entry"]], capture_output=True, text=True, timeout=600, env=env2)
    print(proc.stdout, end="")
    print(proc.stderr, end="")
    lines = proc.stderr.splitlines()
    checks = [
        ("entry 00100008", rep["entry"] == "00100008"),
        ("no unsupported instruction", rep["rejected_unsupported"] == 0),
        ("frontier " + FRONTIER, FRONTIER in lines),
    ] + [("line " + e, e in lines) for e in EXPECT] + [
        (prefix + " " + " ".join(parts), any(l.startswith(prefix) and all(x in l + " " for x in parts) for l in lines))
        for prefix, parts in EXPECT_PARTS
    ]
    print("---- with START pressed:", PRESS)
    print(proc2.stderr, end="")
    lines2 = proc2.stderr.splitlines()
    checks += [("press frontier " + FRONTIER_PRESS, FRONTIER_PRESS in lines2)] + [("press line " + e, e in lines2) for e in EXPECT_PRESS]
    failures = 0
    for name, ok in checks:
        failures += not ok
        print(f"[{' OK ' if ok else 'FAIL'}] {name}")
    m = re.search(r"kernel clock=(\d+)", proc.stderr)
    if m:
        print(f"       guest cycles before the frontier: {m.group(1)}")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
