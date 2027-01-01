#!/usr/bin/env python3
# FR : Recompile et lance le jeu depuis les sources (développeurs, Linux).
"""Builds and runs SLPS-25174 natively in a live window (Linux).

    python3 -I scripts/play_game.py --iso "/path/to/Dragon Ball Z (Japan).iso"

Steps, in build/game/ (generated code: never versioned, it comes from the
user's disc):
  1. static recompilation of the game's executable and VU1 microprograms
     (ps2-recomp, ps2-vurecomp from the tools build directory);
  2. C compilation at -O2 (the game module takes about 3 minutes, once);
  3. link of the runner with the live window, the keyboard / gamepad input
     (SDL3, DEC-027/028) and the memory card (DEC-035);
  4. run. The window ("Dragon Ball Z Budokai"; PS2_RUNNER_TITLE overrides it)
     shows the PCRTC picture at every VBLANK, paced to real time at most
     (never faster).

Nothing is emulated: the game's code is translated to C ahead of time and the
console services are native (DEC-001). The ADX sound of the game (CRI PSM
output, DEC-041) goes to the default audio device through SDL3
(PS2_RUNNER_AUDIO=0 turns it off; PS2_RUNNER_WAV=file.wav also records it).
The run stops at the current frontier (the first IOP function not implemented
yet, if the game reaches one); the last picture stays on screen until the
window is closed. The memory card is save/card0.ps2 in the project folder
(created empty and formatted if absent; never versioned): the game's saves go
there and the file is rewritten as soon as the game has finished saving.
--save-dir DIR (or PS2_RUNNER_MC_DIR) picks another folder.

Display: config/display.ini (created with the defaults at the first run,
never versioned; --display FILE picks another one) sets the window size,
fullscreen, the scaling filter (nearest, linear, sharp) and integer scaling.
The picture stays 4:3. F11 or Alt+Enter switch fullscreen while playing.

Test run: --vblanks N stops after N VBLANKs (6000 = 100 s) with the window
open the whole time, so pictures, cut-scenes and sound can be watched; the
runner then prints its counters, among them 'runner: audio ... dropped=
underruns=' (0 and 0: the sound never skipped). --wav FILE records the sound.

Rendering (DEC-056): --renderer vulkan (default) draws the GS primitives (2D
and 3D) with the Vulkan renderer (DEC-015) on the host GPU
(PS2_VK_HARDWARE=0 picks llvmpipe, software), and falls back to the CPU
renderer if no Vulkan device exists; --renderer cpu draws them on the CPU
without any graphics API (same GS rules, same tests); --renderer none (or
--no-render) leaves them out: only the images the game transfers (logos)
reach the screen, for timing checks only. --vk is kept as a no-op for older
command lines. VIF1/VU1 and the GS run on host
worker threads (DEC-046, same pictures and counters as the synchronous path;
the window shows each picture one VBLANK later); PS2_RUNNER_THREADS=0 runs
them on the game's thread. --rebuild forces
step 1-2 again; --tools DIR names the build directory holding ps2-recomp.
"""
import argparse
import glob
import json
import os
import shutil
import subprocess
import sys

SRC = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
RUNTIME = ["engine/runtime/ps2_runtime.c", "engine/runtime/ps2_fpu.c", "engine/runtime/ps2_vu0.c", "engine/runtime/ps2_kernel.c",
           "engine/runtime/ps2_timer.c", "engine/runtime/ps2_iop.c", "engine/runtime/ps2_iop_cri.c", "engine/runtime/ps2_iop_am.c", "engine/runtime/ps2_iop_sesq.c", "engine/runtime/ps2_iop_midi.c", "engine/runtime/ps2_hsyn.c",
           "engine/runtime/ps2_iop_sdr.c", "engine/runtime/ps2_iop_mc.c", "engine/runtime/ps2_mcard.c", "engine/platform/ps2_mcard_store.c",
           "engine/runtime/ps2_iop_pad.c", "engine/input/ps2_ds2.c", "engine/input/ps2_input.c", "engine/runtime/ps2_hw.c", "engine/runtime/ps2_ipu.c",
           "engine/runtime/ps2_vu1.c", "engine/runtime/ps2_vif.c", "engine/runtime/ps2_pipe.c", "engine/graphics/ps2_gs.c", "engine/graphics/ps2_gs_sw.c", "engine/platform/ps2_fiber.c",
           "engine/platform/ps2_live.c", "engine/platform/ps2_window.c", "engine/input/ps2_touch.c", "engine/platform/ps2_host_input.c",
           "engine/platform/ps2_audio.c", "engine/platform/ps2_hwprofile.c", "engine/platform/ps2_sampler.c"]
DISC = ["engine/iso/ps2_disc.cpp", "engine/iso/iso9660.cpp", "engine/platform/file.cpp"]
KEYS = """Keyboard (physical keys, window in front):
  cross/circle/square/triangle = X / C / Z / S     D-pad = arrows
  L1 / R1 = Q / E    L2 / R2 = 1 / 3    SELECT / START = Backspace / Enter
  left stick = I J K L    right stick = keypad 8 4 2 6    (first gamepad works too)"""


def run(cmd, **kw):
    print("+", " ".join(cmd), flush=True)
    subprocess.run(cmd, check=True, **kw)


def newer(out, *deps):
    return os.path.exists(out) and all(os.path.getmtime(out) >= os.path.getmtime(d) for d in deps)


DISPLAY_DEFAULTS = """# Display settings of the game window (read at each start).
# The picture is always shown 4:3, as on the console, centred with black
# borders. These settings only change how it is enlarged: the game itself
# still draws at its own resolution (about 640x448).

# window size in pixels (windowed mode)
window = 1440x1080
# 1: fullscreen at the desktop's resolution (F11 or Alt+Enter switch while playing)
fullscreen = 0
# nearest: square pixels, as the console's picture is (the pixels show)
# linear:  bilinear smoothing (soft, slightly blurred)
# sharp:   enlarged by whole multiples, then smoothed for the rest (sharp, even pixels)
filter = sharp
# 1: picture height a whole multiple of the console's (wider black border)
integer_scale = 0
"""


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--iso", default=os.environ.get("PS2_TEST_ISO_SLPS25174"), help="the game's ISO (your own copy)")
    ap.add_argument("--tools", default=os.path.join(SRC, "build", "debug-asan"), help="build directory with ps2-recomp")
    ap.add_argument("--out", default=os.path.join(SRC, "build", "game"))
    ap.add_argument("--vk", action="store_true", help="kept for older command lines: Vulkan is the default")
    ap.add_argument("--renderer", choices=["vulkan", "cpu", "none"], default="vulkan",
                    help="who draws the GS primitives: Vulkan (default, CPU if no Vulkan device), CPU, or nobody")
    ap.add_argument("--no-render", action="store_true", help="same as --renderer none")
    ap.add_argument("--rebuild", action="store_true")
    ap.add_argument("--vblanks", type=int, default=0,
                    help="test run: stop after N VBLANKs (60 per second), window open all along, then print the counters")
    ap.add_argument("--wav", help="also record the sound into this WAV file")
    ap.add_argument("--display", default=os.path.join(SRC, "config", "display.ini"),
                    help="display settings file (created with the defaults if absent)")
    ap.add_argument("--save-dir", default=os.environ.get("PS2_RUNNER_MC_DIR") or os.path.join(SRC, "save"),
                    help="folder of the memory card image card0.ps2 (default: save/ in the project)")
    a = ap.parse_args()
    if a.no_render:
        a.renderer = "none"
    use_vk = a.renderer == "vulkan"
    if not a.iso or not os.path.isfile(a.iso):
        print("give the ISO with --iso (or set PS2_TEST_ISO_SLPS25174)")
        return 2
    cc, cxx = shutil.which("cc") or "gcc", shutil.which("c++") or "g++"
    try:
        sdl = subprocess.run(["pkg-config", "--cflags", "--libs", "sdl3"], capture_output=True, text=True, check=True).stdout.split()
    except (OSError, subprocess.CalledProcessError):
        print("SDL3 not found (pkg-config sdl3): the window cannot be built")
        return 2
    recomp, vurecomp = os.path.join(a.tools, "ps2-recomp"), os.path.join(a.tools, "ps2-vurecomp")
    for t in (recomp, vurecomp):
        if not os.path.isfile(t):
            print(f"missing {t}: build the project first (cmake --build {a.tools})")
            return 2
    os.makedirs(a.out, exist_ok=True)
    p = lambda n: os.path.join(a.out, n)
    eng = os.path.join(SRC, "engine")
    # 1-2. recompilation and the game module (cached)
    def fresh(*names):  # the recompilers never overwrite a file: remove the old outputs first
        for n in names:
            if os.path.exists(p(n)):
                os.remove(p(n))
    # the generated C includes the runtime headers (inline helpers, structures):
    # a change there must rebuild it too
    headers = glob.glob(os.path.join(eng, "runtime", "*.h")) + glob.glob(os.path.join(eng, "graphics", "*.h"))
    if a.rebuild or not newer(p("module.o"), recomp, a.iso, *headers):
        fresh("module.c", "image.bin", "r.json", "module.o")
        run([recomp, a.iso, "--select", "all", "--out", p("module.c"), "--image-out", p("image.bin"), "--report", p("r.json")])
        print("compiling the game module (about 3 minutes)...", flush=True)
        run([cc, "-std=c11", "-O2", "-w", "-I" + eng, "-c", p("module.c"), "-o", p("module.o")])
    if a.rebuild or not newer(p("vu1.o"), vurecomp, a.iso, *headers):
        fresh("vu1.c", "vu1.json", "vu1.o")
        run([vurecomp, a.iso, "--out", p("vu1.c"), "--report", p("vu1.json")])
        run([cc, "-std=c11", "-O2", "-w", "-I" + eng, "-c", p("vu1.c"), "-o", p("vu1.o")])
    entry = json.load(open(p("r.json")))["entry"]
    # 3. runtime and runner (rebuilt every time: a few seconds)
    defs = ["-DPS2_RUNNER_DISC", "-DPS2_RUNNER_VU1", "-DPS2_RUNNER_WINDOW", "-DPS2_RUNNER_INPUT", "-DPS2_RUNNER_AUDIO"] + (["-DPS2_RUNNER_VK"] if use_vk else [])
    objs = [p("module.o"), p("vu1.o")]
    for f in RUNTIME + ["engine/host/ps2_runner.c"]:
        objs.append(p(os.path.basename(f) + ".o"))
        run([cc, "-std=c11", "-O2", *defs, "-I" + eng, *[x for x in sdl if x.startswith("-I")], "-c", os.path.join(SRC, f), "-o", objs[-1]])
    for f in DISC:
        objs.append(p(os.path.basename(f) + ".o"))
        run([cxx, "-std=c++20", "-O2", "-I" + eng, "-c", os.path.join(SRC, f), "-o", objs[-1]])
    libs = [x for x in sdl if not x.startswith("-I")]
    if use_vk:
        for n in ("ps2_gpu", "ps2_gpu_vk", "ps2_texcache"):  # renderer core, its Vulkan backend (DEC-079), pack cache (ISSUE-120)
            objs.append(p(n + ".o"))
            run([cxx, "-std=c++20", "-O2", "-DPS2_GPU_HAVE_VULKAN", "-I" + eng, "-I" + os.path.join(a.tools, "shaders"), "-c",
                 os.path.join(eng, "graphics", n + ".cpp"), "-o", objs[-1]])
        for f in ("graphics/ps2_texpack.c", "formats/ps2_inflate.c", "formats/ps2_png.c", "formats/ps2_zip.c"):  # texture packs (DEC-073)
            objs.append(p(os.path.basename(f) + ".o"))
            run([cc, "-std=c11", "-O2", "-I" + eng, "-c", os.path.join(eng, f), "-o", objs[-1]])
        libs.append("-lvulkan")
    run([cxx, *objs, *libs, "-o", p("runner-live")])
    # 4. run
    print(KEYS, flush=True)
    env = dict(os.environ, PS2_RUNNER_ISO=a.iso)
    env.setdefault("PS2_RUNNER_TITLE", "Dragon Ball Z Budokai")
    env.setdefault("PS2_RUNNER_THREADS", "1")  # VIF1/VU1 and GS on worker threads (DEC-046; 0: synchronous)
    if a.renderer != "vulkan":
        env["PS2_RUNNER_RENDERER"] = a.renderer
    if use_vk:
        env.setdefault("PS2_VK_HARDWARE", "1")  # the host GPU (PS2_VK_HARDWARE=0: llvmpipe, software)
    if a.vblanks > 0:
        env["PS2_RUNNER_VBLANKS"] = str(a.vblanks)
        env.setdefault("PS2_RUNNER_HOLD", "0")  # a test run closes itself at the end
        print(f"test run: {a.vblanks} VBLANKs (about {a.vblanks / 59.94:.0f} s of game); at the end, the line "
              "'runner: audio ... dropped=N underruns=N' tells whether the sound skipped (0 = never)", flush=True)
    if a.wav:
        env["PS2_RUNNER_WAV"] = os.path.abspath(a.wav)
    display = os.path.abspath(a.display)
    if not os.path.exists(display):
        os.makedirs(os.path.dirname(display), exist_ok=True)
        with open(display, "w", encoding="utf-8") as f:
            f.write(DISPLAY_DEFAULTS)
        print(f"display settings created: {display}", flush=True)
    env["PS2_RUNNER_DISPLAY"] = display
    print(f"display settings: {display} (F11 or Alt+Enter: fullscreen)", flush=True)
    save_dir = os.path.abspath(a.save_dir)
    os.makedirs(save_dir, exist_ok=True)
    env["PS2_RUNNER_MC_DIR"] = save_dir
    print(f"memory card: {os.path.join(save_dir, 'card0.ps2')}", flush=True)
    return subprocess.run([p("runner-live"), p("image.bin"), entry, p("last.ppm")], env=env).returncode


if __name__ == "__main__":
    sys.exit(main())
