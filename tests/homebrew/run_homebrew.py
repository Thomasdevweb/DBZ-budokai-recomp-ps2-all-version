#!/usr/bin/env python3
"""Differential tests of the homebrew programs, recompiled vs host-native.

Phase 4 (selftest.c): debug-port output identical to the host build.
Phase 5.1 (gs2d.c): picture displayed by the GS data path (PCRTC read-out
of the recompiled program) identical, byte for byte, to the picture the
same source writes when built for the host; DMA/GS paths without any
unsupported case.
Phase 5.2 (gs2d_draw.c): primitives drawn by each renderer (DEC-056) must
give the picture computed by the host reference rasteriser of the same
scene, byte for byte: the CPU renderer always, the Vulkan one (lavapipe,
with no Vulkan error or validation message) when the C++ compiler and the
compiled shader headers are given.
Phase 5.3 (gs2d_tex.c, same requirements): textures in four formats and
two CLUTs uploaded by IMAGE transfers and drawn as textured sprites; the
picture must equal the host reference computed from the texture
definitions (no GS memory layout involved), byte for byte.
Phase 5.4 (gs3d.c, same requirements): a 3D scene transformed, projected,
culled and sent to the GS by a VU1 microprogram (tests/homebrew/gs3d.vsm,
assembled by tools/vuasm, found in the executable and recompiled by
ps2-vurecomp), fed through DMA channel 1 and VIF1 (MPG, UNPACK, DIRECT,
MSCAL); the picture must equal the host projection + reference rasteriser,
byte for byte, with no VU/VIF unsupported case.
Phase 5.5 (vsync.c): a VBLANK interrupt handler, a drawing thread woken by
a semaphore at each field (one column per frame), a DMAC handler, CSR
polling and an alarm, all through the native kernel; the program checks
its own counts (exit 0), the picture must equal the host reference, and the
guest clock must give exactly 33 VBLANKs at every optimisation level.
Phase 5.16 (vsync.c at -O1, needs pkg-config and SDL3): the same runner
built with -DPS2_RUNNER_WINDOW shows the picture live (SDL offscreen video
driver): one frame per guest VBLANK, same picture, and pacing at the NTSC
rate (34 frames take at least 33 frame times of wall-clock time).

Usage: run_homebrew.py <ps2-recomp> <ps2-disasm> <ps2-vurecomp> <c-compiler> <source-dir> [<c++-compiler> <shader-dir> <vulkan-library>]

For each optimisation level, tests/homebrew/selftest.c is compiled for the
EE with clang (mipsel, MIPS II subset shared with the R5900), linked with
ld.lld, recompiled by ps2-recomp, compiled natively with the runtime and the
kernel HLE, and run. Its debug-port output must equal the output of the same
source compiled directly for the host (FPU in round-toward-zero). Also
required: no rejected function and no unsupported instruction, and at least
one resolved jump table over all levels. Exit 77 if clang or ld.lld is absent.
"""
import json
import os
import time
import shutil
import subprocess
import sys
import tempfile

DRAWN = {"gs2d_draw": 9, "gs2d_tex": 9, "gs3d": 17}  # primitives drawn (gs3d: background + 16 triangles)
VU_PROGRAMS = {"gs3d"}
PRIMS = {"gs2d": 1, "vsync": 0}  # primitives counted without the Vulkan renderer
KERNEL_EXPECT = {"vsync": ("vblanks=34 ", "kernel_unsupported=0")}  # phase 5.5  # programs with a VU1 microprogram (gs3d.vsm -> gs3d_vu.h)
LEVELS = ["-O0", "-O1", "-O2", "-Os", "-O3"]
EE_FLAGS = ["--target=mipsel-unknown-none-elf", "-march=mips2", "-mabi=32", "-msingle-float", "-mhard-float", "-G0",
            "-fno-pic", "-mno-abicalls", "-ffreestanding", "-fno-builtin", "-nostdlib"]


def run(cmd, **kw):
    return subprocess.run(cmd, check=True, **kw)


def print_pixel_diff(got, expected):
    """First differing pixels and their bounding box (diagnostic for the CI logs)."""
    parts = expected.split(maxsplit=4)  # P6, width, height, maxval, pixels
    if len(parts) < 5 or parts[0] != b"P6":
        return
    w = int(parts[1])
    head = len(expected) - w * int(parts[2]) * 3
    bad = [i for i in range(0, len(expected) - head, 3) if got[head + i:head + i + 3] != expected[head + i:head + i + 3]]
    if not bad:
        return
    xs, ys = [i // 3 % w for i in bad], [i // 3 // w for i in bad]
    print(f"  {len(bad)} pixels differ, box x {min(xs)}..{max(xs)} y {min(ys)}..{max(ys)}")
    for i in bad[:6]:
        print(f"    ({i // 3 % w},{i // 3 // w}) got {got[head + i:head + i + 3].hex()} expected {expected[head + i:head + i + 3].hex()}")


def main():
    if len(sys.argv) not in (6, 9):
        print(__doc__)
        return 2
    recomp, disasm, vurecomp, cc, src = sys.argv[1:6]
    # the Vulkan import library as CMake found it: its name differs by platform
    # (libvulkan.so on Linux, libvulkan-1.dll.a with MinGW), so no "-lvulkan"
    cxx, shader_dir, vk_lib = sys.argv[6:9] if len(sys.argv) == 9 else (None, None, None)
    clang, lld = shutil.which("clang"), shutil.which("ld.lld")
    if not clang or not lld:
        print("SKIP: clang and ld.lld are required to build the homebrew")
        return 77
    hb = os.path.join(src, "tests", "homebrew")
    rt = os.path.join(src, "engine", "runtime")
    failures, tables = 0, 0
    with tempfile.TemporaryDirectory(prefix="ps2-homebrew-") as tmp:
        host = os.path.join(tmp, "host")
        run([clang, "-std=c11", "-O2", "-DHOST", "-frounding-math", "-ffp-contract=off", os.path.join(hb, "selftest.c"),
             "-o", host, "-lm"])
        expected = run([host], capture_output=True, text=True).stdout
        for lvl in LEVELS:
            d = os.path.join(tmp, lvl.strip("-"))
            os.mkdir(d)
            p = lambda n: os.path.join(d, n)
            run([clang, *EE_FLAGS, lvl, "-c", os.path.join(hb, "crt0.S"), "-o", p("crt0.o")])
            run([clang, *EE_FLAGS, lvl, "-c", os.path.join(hb, "selftest.c"), "-o", p("selftest.o")])
            run([lld, "-m", "elf32ltsmip", "-N", "-Ttext=0x00100000", "-e", "_start", p("crt0.o"), p("selftest.o"),
                 "-o", p("selftest.elf")])
            run([disasm, p("selftest.elf"), "--stats", p("stats.json")], capture_output=True)
            stats = json.load(open(p("stats.json")))
            run([recomp, p("selftest.elf"), "--select", "all", "--out", p("module.c"), "--image-out", p("image.bin"),
                 "--report", p("report.json")], capture_output=True)
            rep = json.load(open(p("report.json")))
            run([cc, "-std=c11", "-O1", "-DPS2_BUDGET", "-I" + os.path.join(src, "engine"), os.path.join(src, "engine", "host", "ps2_runner.c"),
                 p("module.c"), os.path.join(rt, "ps2_runtime.c"), os.path.join(rt, "ps2_fpu.c"), os.path.join(rt, "ps2_vu0.c"),
                 os.path.join(rt, "ps2_kernel.c"), os.path.join(rt, "ps2_timer.c"), os.path.join(rt, "ps2_iop.c"), os.path.join(rt, "ps2_iop_cri.c"), os.path.join(rt, "ps2_iop_am.c"), os.path.join(rt, "ps2_iop_sesq.c"), os.path.join(rt, "ps2_iop_midi.c"), os.path.join(rt, "ps2_hsyn.c"), os.path.join(rt, "ps2_iop_sdr.c"), os.path.join(rt, "ps2_iop_mc.c"), os.path.join(rt, "ps2_mcard.c"), os.path.join(rt, "ps2_iop_pad.c"), os.path.join(rt, "..", "input", "ps2_ds2.c"), os.path.join(rt, "ps2_hw.c"), os.path.join(rt, "ps2_ipu.c"), os.path.join(rt, "ps2_vu1.c"),
                 os.path.join(rt, "ps2_vif.c"), os.path.join(rt, "ps2_pipe.c"), os.path.join(src, "engine", "graphics", "ps2_gs.c"), os.path.join(src, "engine", "graphics", "ps2_gs_sw.c"),
                 os.path.join(src, "engine", "platform", "ps2_fiber.c"), "-lm", "-o", p("runner")])
            res = subprocess.run([p("runner"), p("image.bin"), rep["entry"]], capture_output=True, text=True)
            ok = res.returncode == 0 and res.stdout == expected and not stats["rejected"] \
                and not rep["unsupported_mnemonics_in_considered"]
            tables += stats["jump_tables"]
            print(f"[{' OK ' if ok else 'FAIL'}] homebrew {lvl}: {rep['functions_emitted']} functions, "
                  f"{stats['jump_tables']} jump tables, {stats['indirect_calls_jalr']} jalr, exit {res.returncode}, "
                  f"output {'identical' if res.stdout == expected else 'DIFFERENT'}")
            if not ok:
                failures += 1
                print(res.stderr, end="")
                for a, b in zip(expected.splitlines(), res.stdout.splitlines()):
                    if a != b:
                        print(f"  host: {a}\n  ee:   {b}")
                if stats["rejected"] or rep["unsupported_mnemonics_in_considered"]:
                    print("  rejected:", stats["rejected"], "unsupported:", rep["unsupported_mnemonics_in_considered"])
        # phase 5.1 / 5.2: pictures through DMA -> GIF -> GS (-> Vulkan renderer) -> PCRTC
        # renderers each drawing program runs with (DEC-056): the CPU one always,
        # Vulkan when it is built; None: primitives only counted
        drawers = ["cpu", "vulkan"] if cxx and shader_dir else ["cpu"]
        if not (cxx and shader_dir):
            print("[SKIP] gs2d_draw, gs2d_tex, gs3d with Vulkan: no C++ compiler / shader directory given (renderer not built)")
        programs = [("gs2d", [None]), ("vsync", [None])] + [(n, drawers) for n in ("gs2d_draw", "gs2d_tex", "gs3d")]
        for prog, renderers in programs:
            use_vk = "vulkan" in renderers
            host_bin = os.path.join(tmp, prog + "-host")
            run([clang, "-std=c11", "-O2", "-DHOST", os.path.join(hb, prog + ".c"), "-o", host_bin])
            run([host_bin, os.path.join(tmp, prog + "-expected.ppm")])
            expected_ppm = open(os.path.join(tmp, prog + "-expected.ppm"), "rb").read()
            vk_obj = None
            if use_vk:  # renderer core and its Vulkan backend (DEC-079)
                vk_obj = []
                for n in ("ps2_gpu", "ps2_gpu_vk", "ps2_texcache"):  # + pack texture cache (ISSUE-120)
                    o = os.path.join(tmp, n + ".o")
                    if not os.path.exists(o):
                        run([cxx, "-std=c++20", "-O1", "-DPS2_GPU_HAVE_VULKAN", "-I" + os.path.join(src, "engine"), "-I" + shader_dir,
                             "-c", os.path.join(src, "engine", "graphics", n + ".cpp"), "-o", o])
                    vk_obj.append(o)
            for lvl in LEVELS:
                d = os.path.join(tmp, prog + lvl.strip("-"))
                os.mkdir(d)
                p = lambda n: os.path.join(d, n)
                run([clang, *EE_FLAGS, lvl, "-c", os.path.join(hb, "crt0.S"), "-o", p("crt0.o")])
                inc = []
                if prog in VU_PROGRAMS:  # microcode chunk (VIF NOP + MPG + code) included by the program
                    run([sys.executable, "-I", os.path.join(src, "tools", "vuasm", "vuasm.py"), os.path.join(src, "engine", "vu"),
                         os.path.join(hb, prog + ".vsm"), p(prog + "_vu.h"), "--vif-mpg", prog + "_vu"])
                    inc = ["-I" + d]
                run([clang, *EE_FLAGS, lvl, *inc, "-c", os.path.join(hb, prog + ".c"), "-o", p("prog.o")])
                run([lld, "-m", "elf32ltsmip", "-N", "-Ttext=0x00100000", "-e", "_start", p("crt0.o"), p("prog.o"),
                     "-o", p("prog.elf")])
                run([recomp, p("prog.elf"), "--select", "all", "--out", p("module.c"), "--image-out", p("image.bin"),
                     "--report", p("report.json")], capture_output=True)
                rep = json.load(open(p("report.json")))
                sources = [os.path.join(src, "engine", "host", "ps2_runner.c"), p("module.c"), os.path.join(rt, "ps2_runtime.c"),
                           os.path.join(rt, "ps2_fpu.c"), os.path.join(rt, "ps2_vu0.c"), os.path.join(rt, "ps2_kernel.c"), os.path.join(rt, "ps2_timer.c"), os.path.join(rt, "ps2_iop.c"), os.path.join(rt, "ps2_iop_cri.c"), os.path.join(rt, "ps2_iop_am.c"), os.path.join(rt, "ps2_iop_sesq.c"), os.path.join(rt, "ps2_iop_midi.c"), os.path.join(rt, "ps2_hsyn.c"), os.path.join(rt, "ps2_iop_sdr.c"), os.path.join(rt, "ps2_iop_mc.c"), os.path.join(rt, "ps2_mcard.c"), os.path.join(rt, "ps2_iop_pad.c"), os.path.join(rt, "..", "input", "ps2_ds2.c"),
                           os.path.join(rt, "ps2_hw.c"), os.path.join(rt, "ps2_ipu.c"), os.path.join(rt, "ps2_vu1.c"), os.path.join(rt, "ps2_vif.c"), os.path.join(rt, "ps2_pipe.c"),
                           os.path.join(src, "engine", "graphics", "ps2_gs.c"), os.path.join(src, "engine", "graphics", "ps2_gs_sw.c"),
                           os.path.join(src, "engine", "platform", "ps2_fiber.c")]
                cflags = ["-std=c11", "-O1", "-DPS2_BUDGET", "-I" + os.path.join(src, "engine")]
                vurep = None
                if prog in VU_PROGRAMS:  # VU1 microprograms found in the executable, recompiled to C
                    run([vurecomp, p("prog.elf"), "--out", p("vu1.c"), "--report", p("vu1.json")], capture_output=True)
                    vurep = json.load(open(p("vu1.json")))
                    sources.append(p("vu1.c"))
                    cflags.append("-DPS2_RUNNER_VU1")
                if use_vk:  # texture packs of the Vulkan renderer (DEC-073), texture upscaling (DEC-096)
                    sources += [os.path.join(src, "engine", "graphics", f) for f in ("ps2_texpack.c", "ps2_upscale.c")] + \
                               [os.path.join(src, "engine", "formats", f) for f in ("ps2_inflate.c", "ps2_png.c", "ps2_zip.c")]
                    objs = []
                    for i, c_src in enumerate(sources):
                        objs.append(p(f"o{i}.o"))
                        run([cc, *cflags, "-DPS2_RUNNER_VK", "-c", c_src, "-o", objs[-1]])
                    run([cxx, *objs, *vk_obj, vk_lib, "-lm", "-lpthread", "-o", p("runner")])
                else:
                    run([cc, *cflags, *sources, "-lm", "-o", p("runner")])
                for rname in renderers:
                    failures += run_picture(prog, lvl, rname, p, rep, expected_ppm, vurep)
                if prog == "vsync" and lvl == "-O1":
                    failures += live_window(cc, cflags, sources, src, p, rep, expected_ppm)
    if tables == 0:
        print("[FAIL] no jump table produced at any level: the switch test does not exercise them")
        failures += 1
    print(expected, end="")
    return 1 if failures else 0


def run_picture(prog, lvl, rname, p, rep, expected_ppm, vurep):
    """Runs one built picture program with one renderer and compares its picture. Returns the failure count."""
    env = dict(os.environ)
    env["PS2_RUNNER_VALIDATE"] = "1"  # DEC-124: API validation, off by default in the game
    if rname:
        env["PS2_RUNNER_RENDERER"] = rname
    label = f"{prog} {lvl}" + (f" [{rname}]" if rname else "")
    if os.path.exists(p("display.ppm")):
        os.remove(p("display.ppm"))
    try:  # a lost FINISH or DMA completion would make the program wait forever
        res = subprocess.run([p("runner"), p("image.bin"), rep["entry"], p("display.ppm")],
                             capture_output=True, text=True, timeout=120, env=env)
    except subprocess.TimeoutExpired:
        res = subprocess.CompletedProcess([], 124, "", "runner: timeout (program waiting forever)\n")
    if res.returncode == 77:
        print(f"[SKIP] {label}: no Vulkan device ({res.stderr.strip()})")
        return 0
    got = open(p("display.ppm"), "rb").read() if os.path.exists(p("display.ppm")) else b""
    gs_line = [l for l in res.stderr.splitlines() if l.startswith("runner: gs ")]
    r_line = [l for l in res.stderr.splitlines() if l.startswith("runner: render ")]
    vu_line = [l for l in res.stderr.splitlines() if l.startswith("runner: vu1 ")]
    clean = bool(gs_line) and "gs_unsupported=0 hw_unsupported=0" in gs_line[0]
    if rname:
        clean = clean and bool(r_line) and f"render {rname} " in r_line[0] and f"drawn={DRAWN[prog]} " in r_line[0] \
            and "render_unsupported=0 api_errors=0 validation=0" in r_line[0]
    else:
        clean = clean and f"prims={PRIMS[prog]} " in gs_line[0]
    kernel_line = [l for l in res.stderr.splitlines() if l.startswith("runner: kernel clock=")]
    if prog in KERNEL_EXPECT:  # deterministic guest time: exact VBLANK count, no unsupported kernel case
        clean = clean and bool(kernel_line) and all(x in kernel_line[0] for x in KERNEL_EXPECT[prog]) \
            and "fail=0" in res.stdout
    if vurep is not None:
        clean = clean and vurep["images"] == 1 and vurep["rejected_instructions"] == 0 and bool(vu_line) \
            and "vu1 images=1 runs=1 kicks=1 " in vu_line[0] and "vu_unsupported=0 vif_unsupported=0" in vu_line[0]
    ok = res.returncode == 0 and got == expected_ppm and clean and not rep["unsupported_mnemonics_in_considered"]
    info = (gs_line[0][len("runner: "):] if gs_line else "no GS statistics") + \
           ("; " + r_line[0][len("runner: "):] if r_line else "") + \
           ("; " + vu_line[0][len("runner: "):] if vu_line else "") + \
           ("; " + kernel_line[0][len("runner: "):] if kernel_line and prog in KERNEL_EXPECT else "")
    print(f"[{' OK ' if ok else 'FAIL'}] {label}: exit {res.returncode}, picture "
          f"{'identical' if got == expected_ppm else 'DIFFERENT'} ({len(got)} bytes), {info}")
    if ok:
        return 0
    print(res.stdout + res.stderr, end="")
    if got and len(got) == len(expected_ppm):
        diff = sum(1 for a, b in zip(got, expected_ppm) if a != b)
        print(f"  {diff} bytes differ")
        print_pixel_diff(got, expected_ppm)
    return 1


def live_window(cc, cflags, sources, src, p, rep, expected_ppm):
    """Phase 5.16: live window (offscreen), one frame per VBLANK, paced. Returns the failure count."""
    # vsync.c turns the PCRTC output on only after its frames (PMODE at the end of main):
    # every frame shown during the run is black; non-black frames: tests/gs/test_live.c
    try:
        sdl = subprocess.run(["pkg-config", "--cflags", "--libs", "sdl3"], capture_output=True, text=True, check=True).stdout.split()
    except (OSError, subprocess.CalledProcessError):
        print("[SKIP] vsync live window: pkg-config / SDL3 not found")
        return 0
    plat = os.path.join(src, "engine", "platform")
    run([cc, *cflags, "-DPS2_RUNNER_WINDOW", *sources, os.path.join(plat, "ps2_live.c"), os.path.join(plat, "ps2_window.c"), os.path.join(plat, "..", "input", "ps2_touch.c"),
         os.path.join(plat, "ps2_hwprofile.c"), os.path.join(plat, "ps2_sampler.c"), "-pthread",
         *sdl, "-lm", "-o", p("runner-live")])
    env = dict(os.environ, SDL_VIDEO_DRIVER="offscreen", PS2_RUNNER_HOLD="0")
    t0 = time.monotonic()
    res = subprocess.run([p("runner-live"), p("image.bin"), rep["entry"], p("display-live.ppm")],
                         capture_output=True, text=True, timeout=120, env=env)
    elapsed = time.monotonic() - t0
    if "runner: window:" in res.stderr:
        print("[SKIP] vsync live window: " + res.stderr.split("runner: window:")[1].splitlines()[0].strip())
        return 0
    got = open(p("display-live.ppm"), "rb").read() if os.path.exists(p("display-live.ppm")) else b""
    live = [l for l in res.stderr.splitlines() if l.startswith("runner: live ")]
    ok = res.returncode == 0 and got == expected_ppm and bool(live) and "frames=34 " in live[0] and "closed=0" in live[0] \
        and "black=34 " in live[0] \
        and elapsed >= 33 * 1001 / 60000 - 0.01
    print(f"[{' OK ' if ok else 'FAIL'}] vsync -O1 live window: exit {res.returncode}, picture "
          f"{'identical' if got == expected_ppm else 'DIFFERENT'}, {live[0][len('runner: '):] if live else 'no live statistics'}, "
          f"{elapsed:.3f} s")
    if not ok:
        print(res.stdout + res.stderr, end="")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
