cmake_minimum_required(VERSION 3.20)
project(PS2NativeEngine LANGUAGES C CXX)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(PS2_SANITIZE "Build with AddressSanitizer + UndefinedBehaviorSanitizer" OFF)
# Linux package for older distributions (DEC-067): libstdc++ and libgcc are
# linked into the programs, so they need only the system's glibc.
option(PS2_STATIC_CXX_RUNTIME "Link libstdc++ and libgcc statically (portable Linux and Windows packages)" OFF)

if(MSVC)
  add_compile_options(/W4 /permissive- /utf-8)
else()
  add_compile_options(-Wall -Wextra -Wpedantic -Wconversion -Wshadow)
  if(PS2_SANITIZE)
    add_compile_options(-fsanitize=address,undefined -fno-omit-frame-pointer -fno-sanitize-recover=all)
    add_link_options(-fsanitize=address,undefined)
  endif()
  if(PS2_STATIC_CXX_RUNTIME)
    add_link_options(-static-libstdc++ -static-libgcc)
  endif()
endif()

# DEC-068: Windows programs carry a manifest that sets the UTF-8 code page.
# The resource script is written here with the manifest's absolute path
# (windres resolves relative names from the build directory).
if(WIN32)
  enable_language(RC)
  file(WRITE ${CMAKE_BINARY_DIR}/ps2_app.rc
       "1 24 \"${CMAKE_SOURCE_DIR}/engine/platform/windows/ps2_utf8.manifest\"\n")
endif()
function(ps2_win_app target)
  if(WIN32)
    target_sources(${target} PRIVATE ${CMAKE_BINARY_DIR}/ps2_app.rc)
  endif()
endfunction()

add_library(ps2engine STATIC
  engine/core/sha256.cpp
  engine/core/json_writer.cpp
  engine/platform/file.cpp
  engine/iso/iso9660.cpp
  engine/iso/ps2_disc.cpp
  engine/extractor/extract.cpp
  engine/formats/system_cnf.cpp
  engine/formats/elf.cpp
  engine/formats/afs.cpp
  engine/analyzer/report.cpp
  engine/ee/ee_decode.cpp
  engine/ee/ee_format.cpp
  engine/ee/analysis.cpp
  engine/loader/executable.cpp
  engine/ir/ir.cpp
  engine/ir/lift.cpp
  engine/ir/idle.cpp
  engine/backends/c/c_emitter.cpp
  engine/vu/vu_isa.cpp
  engine/vu/vu_recomp.cpp
)
target_include_directories(ps2engine PUBLIC engine)

# DEC-176: the games of games.json for the SDL launcher, and the SHA-256 of an ISO (DEC-177)
include(launcher/games_table.cmake)
ps2_games_table(${CMAKE_SOURCE_DIR}/launcher-qt/resources/games.json ${CMAKE_BINARY_DIR}/generated/launcher_games.inc)
add_library(ps2launchergames STATIC launcher/launcher_games.c launcher/launcher_sha.cpp)
target_include_directories(ps2launchergames PUBLIC launcher PRIVATE ${CMAKE_BINARY_DIR}/generated)
target_link_libraries(ps2launchergames PRIVATE ps2engine)

add_executable(ps2-analyze tools/ps2-analyze/main.cpp)
target_link_libraries(ps2-analyze PRIVATE ps2engine)

add_executable(ps2-disasm tools/ps2-disasm/main.cpp)
target_link_libraries(ps2-disasm PRIVATE ps2engine)

add_executable(ps2-vurecomp tools/ps2-vurecomp/main.cpp)
target_link_libraries(ps2-vurecomp PRIVATE ps2engine)
ps2_win_app(ps2-vurecomp)

add_executable(ps2-recomp tools/ps2-recomp/main.cpp)
target_link_libraries(ps2-recomp PRIVATE ps2engine)
target_include_directories(ps2-recomp PRIVATE games) # known code variants (DEC-130)
ps2_win_app(ps2-recomp)

# Runtime linked into recompiled programs (C11, no dependency on the engine).
add_library(ps2runtime STATIC engine/runtime/ps2_runtime.c engine/runtime/ps2_fpu.c engine/runtime/ps2_vu0.c engine/runtime/ps2_kernel.c engine/runtime/ps2_timer.c
  engine/runtime/ps2_iop.c engine/runtime/ps2_iop_cri.c engine/runtime/ps2_iop_am.c engine/runtime/ps2_iop_sesq.c engine/runtime/ps2_iop_midi.c engine/runtime/ps2_hsyn.c engine/runtime/ps2_iop_sdr.c engine/runtime/ps2_iop_mc.c engine/runtime/ps2_mcard.c engine/platform/ps2_mcard_store.c engine/runtime/ps2_iop_pad.c engine/input/ps2_ds2.c engine/input/ps2_input.c engine/runtime/ps2_hw.c engine/runtime/ps2_ipu.c engine/runtime/ps2_vu1.c engine/runtime/ps2_vif.c engine/runtime/ps2_pipe.c engine/graphics/ps2_gs.c
  engine/graphics/ps2_gs_sw.c engine/platform/ps2_fiber.c)
# DEC-110: on-screen touch controls (no SDL), used by the window and its tests
add_library(ps2touch STATIC engine/input/ps2_touch.c)
target_include_directories(ps2touch PUBLIC engine)
if(NOT MSVC)
  target_link_libraries(ps2touch PUBLIC m)
endif()
target_include_directories(ps2runtime PUBLIC engine)
find_package(Threads REQUIRED) # DMA pipeline worker threads (ps2_pipe.c)
target_link_libraries(ps2runtime PUBLIC Threads::Threads)
if(NOT MSVC)
  target_link_libraries(ps2runtime PUBLIC m) # CPU renderer (floor, log2)
endif()

enable_testing()
add_executable(ps2-tests
  tests/test_main.cpp
  tests/iso_builder.cpp
  tests/test_core.cpp
  tests/test_iso.cpp
  tests/test_formats.cpp
  tests/test_extract.cpp
  tests/test_fuzz.cpp
  tests/test_real_iso.cpp
  tests/test_ee_decode.cpp
  tests/test_ee_analysis.cpp
  tests/test_ir.cpp
)
target_include_directories(ps2-tests PRIVATE tests)
target_link_libraries(ps2-tests PRIVATE ps2engine)
add_test(NAME unit COMMAND ps2-tests)

find_package(Python3 COMPONENTS Interpreter)
if(Python3_FOUND)
  add_test(NAME oracle-disasm
           COMMAND ${Python3_EXECUTABLE} -I ${CMAKE_SOURCE_DIR}/tools/oracle/run_oracle.py $<TARGET_FILE:ps2-disasm>)
  set_tests_properties(oracle-disasm PROPERTIES SKIP_RETURN_CODE 77)
endif()

# Execution tests of the C backend: hand-encoded EE cases are recompiled at
# build time (analysis -> IR -> C) and the native result is run by harness.c.
add_executable(ps2-gen-cases tests/recomp/gen_cases.cpp)
target_link_libraries(ps2-gen-cases PRIVATE ps2engine)
set(PS2_CASES_DIR ${CMAKE_BINARY_DIR}/recomp-cases)
add_custom_command(
  OUTPUT ${PS2_CASES_DIR}/cases.c ${PS2_CASES_DIR}/cases.h
  COMMAND ${CMAKE_COMMAND} -E make_directory ${PS2_CASES_DIR}
  COMMAND ps2-gen-cases ${PS2_CASES_DIR}
  DEPENDS ps2-gen-cases
  COMMENT "Recompiling EE test cases to C")
add_executable(ps2-recomp-exec tests/recomp/harness.c ${PS2_CASES_DIR}/cases.c)
target_include_directories(ps2-recomp-exec PRIVATE ${PS2_CASES_DIR})
target_compile_definitions(ps2-recomp-exec PRIVATE PS2_BUDGET)
# host FPU used as round-toward-zero reference: honour fesetround, no fusion
if(NOT MSVC)
  set_source_files_properties(tests/recomp/harness.c PROPERTIES COMPILE_OPTIONS "-frounding-math;-ffp-contract=off")
  target_link_libraries(ps2-recomp-exec PRIVATE m)
  # the self_recursion case is unbounded on purpose (tests PS2_FAULT_DEPTH)
  set_source_files_properties(${PS2_CASES_DIR}/cases.c PROPERTIES COMPILE_OPTIONS "-Wno-infinite-recursion")
endif()
target_link_libraries(ps2-recomp-exec PRIVATE ps2runtime)
add_test(NAME recomp-exec COMMAND ps2-recomp-exec)

# Phase 5.4: VU1 microprograms of tests/vu (assembled by tools/vuasm, then
# recompiled to C by ps2-vurecomp at build time), VIF1 and DMA channel 1.
if(Python3_FOUND)
  set(PS2_VU_DIR ${CMAKE_BINARY_DIR}/vu-tests)
  set(PS2_VU_BINS)
  set(PS2_VU_RAW)
  foreach(p arith intbr mem latency mac macbad timing ebit kick spin)
    add_custom_command(
      OUTPUT ${PS2_VU_DIR}/${p}.bin
      COMMAND ${CMAKE_COMMAND} -E make_directory ${PS2_VU_DIR}
      COMMAND ${Python3_EXECUTABLE} -I ${CMAKE_SOURCE_DIR}/tools/vuasm/vuasm.py ${CMAKE_SOURCE_DIR}/engine/vu
              ${CMAKE_SOURCE_DIR}/tests/vu/${p}.vsm ${PS2_VU_DIR}/${p}.bin
      DEPENDS tests/vu/${p}.vsm tools/vuasm/vuasm.py engine/vu/vu_upper.def engine/vu/vu_lower.def
      COMMENT "Assembling VU test program ${p}")
    list(APPEND PS2_VU_BINS ${PS2_VU_DIR}/${p}.bin)
    list(APPEND PS2_VU_RAW --raw ${p}:0:${PS2_VU_DIR}/${p}.bin)
  endforeach()
  add_custom_command(
    OUTPUT ${PS2_VU_DIR}/vu_tests.c
    COMMAND ${CMAKE_COMMAND} -E rm -f ${PS2_VU_DIR}/vu_tests.c ${PS2_VU_DIR}/vu_tests.json
    COMMAND ps2-vurecomp ${PS2_VU_RAW} --out ${PS2_VU_DIR}/vu_tests.c --report ${PS2_VU_DIR}/vu_tests.json
    DEPENDS ps2-vurecomp ${PS2_VU_BINS}
    COMMENT "Recompiling VU test programs to C")
  add_executable(ps2-vu-tests tests/vu/test_vu.c ${PS2_VU_DIR}/vu_tests.c)
  target_link_libraries(ps2-vu-tests PRIVATE ps2runtime)
  if(NOT MSVC)
    set_source_files_properties(${PS2_VU_DIR}/vu_tests.c PROPERTIES COMPILE_OPTIONS "-Wno-unused-label")
  endif()
  add_test(NAME vu COMMAND ps2-vu-tests)
endif()

# DEC-090: AVX path of the VU vector float (the game module is built with
# -march=native); checked against the integer reference model.
if(NOT MSVC AND CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64|AMD64|amd64")
  include(CheckCCompilerFlag)
  check_c_compiler_flag(-mavx2 PS2_HAVE_MAVX2)
  if(PS2_HAVE_MAVX2)
    add_executable(ps2-float-avx-tests tests/vu/test_float_simd.c)
    target_link_libraries(ps2-float-avx-tests PRIVATE ps2runtime)
    target_compile_options(ps2-float-avx-tests PRIVATE -mavx2 -ffp-contract=off)
    add_test(NAME float-avx COMMAND ps2-float-avx-tests)
  endif()
elseif(CMAKE_SYSTEM_PROCESSOR MATCHES "aarch64|arm64|ARM64") # DEC-164: NEON path, the ordinary one there
  add_executable(ps2-float-neon-tests tests/vu/test_float_simd.c)
  target_link_libraries(ps2-float-neon-tests PRIVATE ps2runtime)
  add_test(NAME float-neon COMMAND ps2-float-neon-tests)
endif()

# Phase 5.1: GS data path, DMA channel 2 and GIF (C, against manual rules).
# Phase 5.5: native EE kernel (threads on native stacks, interrupts, VSync).
add_executable(ps2-kernel-tests tests/kernel/test_kernel.c)
target_link_libraries(ps2-kernel-tests PRIVATE ps2runtime)
add_test(NAME kernel COMMAND ps2-kernel-tests)
# DEC-109: fibers (ucontext here; the arm64 assembly switch under qemu in package_android.sh)
add_executable(ps2-fiber-tests tests/kernel/test_fiber.c)
target_link_libraries(ps2-fiber-tests PRIVATE ps2runtime)
add_test(NAME fiber COMMAND ps2-fiber-tests)
# Phase 5.23: memory card images (DEC-035).
add_executable(ps2-mcard-tests tests/kernel/test_mcard.c)
target_link_libraries(ps2-mcard-tests PRIVATE ps2runtime ps2engine)
set_target_properties(ps2-mcard-tests PROPERTIES LINKER_LANGUAGE CXX)
add_test(NAME mcard COMMAND ps2-mcard-tests)

# Phase 5.18: native EE timers.
add_executable(ps2-timer-tests tests/kernel/test_timer.c)
target_link_libraries(ps2-timer-tests PRIVATE ps2runtime)
add_test(NAME timer COMMAND ps2-timer-tests)
# Phase 5.6: native IOP side of SIF (commands, RPC, IOP heap, loadfile, cdvdfsv).
add_executable(ps2-iop-tests tests/kernel/test_iop.c)
target_link_libraries(ps2-iop-tests PRIVATE ps2runtime)
add_test(NAME iop COMMAND ps2-iop-tests)
# DEC-065: native MODHSYN sound effects and SPU2 voices.
add_executable(ps2-hsyn-tests tests/kernel/test_hsyn.c)
target_link_libraries(ps2-hsyn-tests PRIVATE ps2runtime)
add_test(NAME hsyn COMMAND ps2-hsyn-tests)
add_executable(ps2-iop-cri-tests tests/kernel/test_iop_cri.c)
target_link_libraries(ps2-iop-cri-tests PRIVATE ps2runtime)
add_test(NAME iop-cri COMMAND ps2-iop-cri-tests)
# Phase 5.13: DualShock 2 description (replies against the public protocol descriptions).
add_executable(ps2-ds2-tests tests/input/test_ds2.c)
target_link_libraries(ps2-ds2-tests PRIVATE ps2runtime)
add_test(NAME ds2 COMMAND ps2-ds2-tests)
# Phase 5.15: host input to DualShock 2 mapping (no SDL).
add_executable(ps2-input-tests tests/input/test_input.c)
target_link_libraries(ps2-input-tests PRIVATE ps2runtime)
add_test(NAME input COMMAND ps2-input-tests)
add_executable(ps2-touch-tests tests/input/test_touch.c)
target_link_libraries(ps2-touch-tests PRIVATE ps2touch ps2runtime)
add_test(NAME touch COMMAND ps2-touch-tests)

add_executable(ps2-gs-tests tests/gs/test_gs.c)
target_link_libraries(ps2-gs-tests PRIVATE ps2runtime)
add_test(NAME gs COMMAND ps2-gs-tests)
add_executable(ps2-ipu-tests tests/gs/test_ipu.c)
target_link_libraries(ps2-ipu-tests PRIVATE ps2runtime)
add_test(NAME ipu COMMAND ps2-ipu-tests)
add_executable(ps2-pipe-tests tests/gs/test_pipe.c)
target_link_libraries(ps2-pipe-tests PRIVATE ps2runtime)
add_test(NAME pipe COMMAND ps2-pipe-tests)

# CPU renderer of GS primitives (DEC-056): same tests as the Vulkan one,
# built on every platform.
add_executable(ps2-sw-tests tests/gs/test_render.c)
target_compile_definitions(ps2-sw-tests PRIVATE PS2_TEST_SW)
target_link_libraries(ps2-sw-tests PRIVATE ps2runtime)
add_test(NAME gs-cpu COMMAND ps2-sw-tests)

# Phase 5.2: GPU renderer of GS primitives (DEC-004/007), one core and one
# backend per graphics API (DEC-079): Vulkan, OpenGL 4.3, Direct3D 11
# (Windows). Shaders are compiled to SPIR-V at build time and embedded as C
# arrays (Vulkan; Direct3D 11 translates that SPIR-V to HLSL with
# SPIRV-Cross); OpenGL compiles the same GLSL source at run time. Each
# backend is skipped if its tools are absent: Vulkan SDK headers/loader and
# glslangValidator; SDL3 (OpenGL context); spirv-cross (Direct3D 11).
find_package(Vulkan)
find_program(PS2_GLSLANG glslangValidator)
find_package(SDL3 CONFIG)
set(PS2_SHADER_DIR ${CMAKE_BINARY_DIR}/shaders)
set(PS2_GPU_SOURCES)
set(PS2_GPU_DEFS)
set(PS2_GPU_LIBS)
set(PS2_SHADER_HEADERS)
if(PS2_GLSLANG)
  foreach(stage vert frag)
    set(out ${PS2_SHADER_DIR}/gs_draw_${stage}.h)
    add_custom_command(
      OUTPUT ${out}
      COMMAND ${CMAKE_COMMAND} -E make_directory ${PS2_SHADER_DIR}
      COMMAND ${PS2_GLSLANG} -V --quiet --vn gs_draw_${stage} -o ${out} ${CMAKE_SOURCE_DIR}/engine/graphics/shaders/gs_draw.${stage}
      DEPENDS ${CMAKE_SOURCE_DIR}/engine/graphics/shaders/gs_draw.${stage}
      COMMENT "Compiling gs_draw.${stage} to SPIR-V")
    list(APPEND PS2_SHADER_HEADERS ${out})
  endforeach()
  # fragment shader with the ordered pixel interlock (DEC-042)
  set(out ${PS2_SHADER_DIR}/gs_draw_frag_il.h)
  add_custom_command(
    OUTPUT ${out}
    COMMAND ${CMAKE_COMMAND} -E make_directory ${PS2_SHADER_DIR}
    COMMAND ${PS2_GLSLANG} -V --quiet -DPS2_INTERLOCK --vn gs_draw_frag_il -o ${out} ${CMAKE_SOURCE_DIR}/engine/graphics/shaders/gs_draw.frag
    DEPENDS ${CMAKE_SOURCE_DIR}/engine/graphics/shaders/gs_draw.frag
    COMMENT "Compiling gs_draw.frag (interlock) to SPIR-V")
  list(APPEND PS2_SHADER_HEADERS ${out})
  # DEC-126: the same pipeline as a compute shader over tiles (no interlock)
  set(out ${PS2_SHADER_DIR}/gs_draw_tile.h)
  add_custom_command(
    OUTPUT ${out}
    COMMAND ${CMAKE_COMMAND} -E make_directory ${PS2_SHADER_DIR}
    COMMAND ${PS2_GLSLANG} -V --quiet -S comp -DGS_TILE --vn gs_draw_tile -o ${out} ${CMAKE_SOURCE_DIR}/engine/graphics/shaders/gs_draw.frag
    DEPENDS ${CMAKE_SOURCE_DIR}/engine/graphics/shaders/gs_draw.frag
    COMMENT "Compiling gs_draw.frag (tiles, compute) to SPIR-V")
  list(APPEND PS2_SHADER_HEADERS ${out})
  # DEC-146: native drawing (hardware depth and ordered colour writes) and
  # the GS Z <-> depth conversions
  foreach(v draw_vert_native draw_frag_native draw_frag_blend draw_frag_dtex draw_frag_il_dtex draw_frag_native_dtex draw_frag_blend_dtex draw_frag_one draw_frag_one_dtex draw_frag_onez draw_frag_onez_dtex draw_vert_spec draw_frag_spec draw_frag_spec_one draw_frag_spec_onez draw_vert_hw draw_frag_hw draw_frag_hwz tex_decode to_vram pick zconv_vert zconv_frag_depth zconv_frag_zb)
    if(v STREQUAL "draw_vert_native")
      set(src gs_draw.vert)
      set(flags -DPS2_NATIVE)
    elseif(v STREQUAL "draw_frag_native")
      set(src gs_draw.frag)
      set(flags -DPS2_NATIVE)
    elseif(v STREQUAL "draw_frag_blend") # DEC-154
      set(src gs_draw.frag)
      set(flags -DPS2_BLEND)
    elseif(v STREQUAL "draw_frag_dtex") # DEC-155: the same, reading decoded textures (descriptor indexing)
      set(src gs_draw.frag)
      set(flags -DPS2_DTEX)
    elseif(v STREQUAL "draw_frag_il_dtex")
      set(src gs_draw.frag)
      set(flags -DPS2_DTEX -DPS2_INTERLOCK)
    elseif(v STREQUAL "draw_frag_native_dtex")
      set(src gs_draw.frag)
      set(flags -DPS2_DTEX -DPS2_NATIVE)
    elseif(v STREQUAL "draw_frag_blend_dtex")
      set(src gs_draw.frag)
      set(flags -DPS2_DTEX -DPS2_BLEND)
    elseif(v STREQUAL "draw_frag_one") # DEC-170: frame (and Z) read and written within one pass
      set(src gs_draw.frag)
      set(flags -DPS2_ONEPASS -DPS2_NOZ)
    elseif(v STREQUAL "draw_frag_one_dtex")
      set(src gs_draw.frag)
      set(flags -DPS2_ONEPASS -DPS2_NOZ -DPS2_DTEX)
    elseif(v STREQUAL "draw_frag_onez")
      set(src gs_draw.frag)
      set(flags -DPS2_ONEPASS)
    elseif(v STREQUAL "draw_frag_onez_dtex")
      set(src gs_draw.frag)
      set(flags -DPS2_ONEPASS -DPS2_DTEX)
    elseif(v STREQUAL "draw_vert_spec") # DEC-171: programs of one kind of primitive
      set(src gs_draw.vert)
      set(flags -DPS2_SPEC)
    elseif(v STREQUAL "draw_frag_spec")
      set(src gs_draw.frag)
      set(flags -DPS2_SPEC -DPS2_DTEX)
    elseif(v STREQUAL "draw_frag_spec_one")
      set(src gs_draw.frag)
      set(flags -DPS2_SPEC -DPS2_DTEX -DPS2_ONEPASS -DPS2_NOZ)
    elseif(v STREQUAL "draw_frag_spec_onez")
      set(src gs_draw.frag)
      set(flags -DPS2_SPEC -DPS2_DTEX -DPS2_ONEPASS)
    elseif(v STREQUAL "draw_vert_hw") # DEC-172: the device's own depth test and blending
      set(src gs_draw.vert)
      set(flags -DPS2_SPEC -DPS2_NATIVE -DPS2_HW)
    elseif(v STREQUAL "draw_frag_hw")
      set(src gs_draw.frag)
      set(flags -DPS2_SPEC -DPS2_DTEX -DPS2_NATIVE -DPS2_HW)
    elseif(v STREQUAL "draw_frag_hwz")
      set(src gs_draw.frag)
      set(flags -DPS2_SPEC -DPS2_DTEX -DPS2_NATIVE -DPS2_HW -DPS2_HWZ)
    elseif(v STREQUAL "tex_decode") # DEC-155
      set(src gs_draw.frag)
      set(flags -S comp -DGS_TILE -DTEX_DECODE)
    elseif(v STREQUAL "to_vram") # DEC-160
      set(src gs_to_vram.comp)
      set(flags)
    elseif(v STREQUAL "pick") # DEC-173
      set(src gs_pick.comp)
      set(flags)
    elseif(v STREQUAL "zconv_vert")
      set(src gs_zconv.vert)
      set(flags)
    elseif(v STREQUAL "zconv_frag_depth")
      set(src gs_zconv.frag)
      set(flags -DTO_DEPTH)
    else()
      set(src gs_zconv.frag)
      set(flags)
    endif()
    set(out ${PS2_SHADER_DIR}/gs_${v}.h)
    add_custom_command(
      OUTPUT ${out}
      COMMAND ${CMAKE_COMMAND} -E make_directory ${PS2_SHADER_DIR}
      COMMAND ${PS2_GLSLANG} -V --quiet ${flags} --vn gs_${v} -o ${out} ${CMAKE_SOURCE_DIR}/engine/graphics/shaders/${src}
      DEPENDS ${CMAKE_SOURCE_DIR}/engine/graphics/shaders/${src}
      COMMENT "Compiling ${src} (${v}) to SPIR-V")
    list(APPEND PS2_SHADER_HEADERS ${out})
  endforeach()
endif()
if(Vulkan_FOUND AND PS2_GLSLANG)
  list(APPEND PS2_GPU_SOURCES engine/graphics/ps2_gpu_vk.cpp)
  list(APPEND PS2_GPU_DEFS PS2_GPU_HAVE_VULKAN)
  list(APPEND PS2_GPU_LIBS Vulkan::Vulkan)
  if(NOT MSVC) # Vulkan idiom: Info{sType} zero-initialises the other members
    set_source_files_properties(engine/graphics/ps2_gpu_vk.cpp PROPERTIES COMPILE_OPTIONS "-Wno-missing-field-initializers")
  endif()
else()
  message(STATUS "Vulkan or glslangValidator not found: Vulkan renderer and gs-vulkan test not built")
endif()
if(SDL3_FOUND)
  # GLSL source embedded, compiled by the driver (DEC-079)
  foreach(stage vert frag)
    set(out ${PS2_SHADER_DIR}/gs_draw_${stage}_glsl.h)
    set(in ${CMAKE_SOURCE_DIR}/engine/graphics/shaders/gs_draw.${stage})
    add_custom_command(
      OUTPUT ${out}
      COMMAND ${CMAKE_COMMAND} -E make_directory ${PS2_SHADER_DIR}
      COMMAND ${CMAKE_COMMAND} -DIN=${in} -DOUT=${out} -DNAME=gs_draw_${stage}_glsl -P ${CMAKE_SOURCE_DIR}/scripts/embed_text.cmake
      DEPENDS ${in} ${CMAKE_SOURCE_DIR}/scripts/embed_text.cmake
      COMMENT "Embedding gs_draw.${stage} (OpenGL)")
    list(APPEND PS2_SHADER_HEADERS ${out})
    # DEC-146: the Z <-> depth conversions of native drawing
    set(out ${PS2_SHADER_DIR}/gs_zconv_${stage}_glsl.h)
    set(in ${CMAKE_SOURCE_DIR}/engine/graphics/shaders/gs_zconv.${stage})
    add_custom_command(
      OUTPUT ${out}
      COMMAND ${CMAKE_COMMAND} -E make_directory ${PS2_SHADER_DIR}
      COMMAND ${CMAKE_COMMAND} -DIN=${in} -DOUT=${out} -DNAME=gs_zconv_${stage}_glsl -P ${CMAKE_SOURCE_DIR}/scripts/embed_text.cmake
      DEPENDS ${in} ${CMAKE_SOURCE_DIR}/scripts/embed_text.cmake
      COMMENT "Embedding gs_zconv.${stage} (OpenGL)")
    list(APPEND PS2_SHADER_HEADERS ${out})
  endforeach()
  list(APPEND PS2_GPU_SOURCES engine/graphics/ps2_gpu_gl.cpp)
  list(APPEND PS2_GPU_DEFS PS2_GPU_HAVE_OPENGL)
  list(APPEND PS2_GPU_LIBS SDL3::SDL3)
else()
  message(STATUS "SDL3 not found: OpenGL renderer and gs-opengl test not built")
endif()
if(WIN32 AND PS2_GLSLANG)
  # Direct3D 11 (DEC-079): HLSL translated from the Vulkan SPIR-V by
  # SPIRV-Cross at build time, compiled by d3dcompiler_47.dll at run time
  find_program(PS2_SPIRV_CROSS spirv-cross)
  if(PS2_SPIRV_CROSS)
    # DEC-146: vert_native, frag_native and the Z <-> depth conversions
    foreach(v vert frag frag_il vert_native frag_native zconv_vert zconv_frag_depth zconv_frag_zb)
      if(v STREQUAL "vert")
        set(src gs_draw.vert)
        set(defs)
        set(model 50)
      elseif(v STREQUAL "vert_native")
        set(src gs_draw.vert)
        set(defs -DPS2_NATIVE)
        set(model 50)
      elseif(v STREQUAL "frag_native")
        set(src gs_draw.frag)
        set(defs -DPS2_NATIVE)
        set(model 50)
      elseif(v STREQUAL "zconv_vert")
        set(src gs_zconv.vert)
        set(defs)
        set(model 50)
      elseif(v STREQUAL "zconv_frag_depth")
        set(src gs_zconv.frag)
        set(defs -DTO_DEPTH)
        set(model 50)
      elseif(v STREQUAL "zconv_frag_zb")
        set(src gs_zconv.frag)
        set(defs)
        set(model 50)
      elseif(v STREQUAL "frag")
        set(src gs_draw.frag)
        set(defs)
        set(model 50)
      else()
        set(src gs_draw.frag)
        set(defs -DPS2_INTERLOCK)
        set(model 51) # rasterizer ordered views: shader model 5.1 (to confirm)
      endif()
      set(spv ${PS2_SHADER_DIR}/gs_draw_${v}.spv)
      set(hlsl ${PS2_SHADER_DIR}/gs_draw_${v}.hlsl)
      set(out ${PS2_SHADER_DIR}/gs_draw_${v}_hlsl.h)
      add_custom_command(
        OUTPUT ${out}
        COMMAND ${CMAKE_COMMAND} -E make_directory ${PS2_SHADER_DIR}
        COMMAND ${PS2_GLSLANG} -V --quiet ${defs} -o ${spv} ${CMAKE_SOURCE_DIR}/engine/graphics/shaders/${src}
        COMMAND ${PS2_SPIRV_CROSS} ${spv} --hlsl --shader-model ${model} --flip-vert-y --output ${hlsl}
        COMMAND ${CMAKE_COMMAND} -DIN=${hlsl} -DOUT=${out} -DNAME=gs_draw_${v}_hlsl -P ${CMAKE_SOURCE_DIR}/scripts/embed_text.cmake
        DEPENDS ${CMAKE_SOURCE_DIR}/engine/graphics/shaders/${src} ${CMAKE_SOURCE_DIR}/scripts/embed_text.cmake
        COMMENT "Translating ${src} ${defs} to HLSL")
      list(APPEND PS2_SHADER_HEADERS ${out})
    endforeach()
    list(APPEND PS2_GPU_SOURCES engine/graphics/ps2_gpu_d3d11.cpp)
    list(APPEND PS2_GPU_DEFS PS2_GPU_HAVE_D3D11)
    list(APPEND PS2_GPU_LIBS d3d11 dxgi)
  else()
    message(STATUS "spirv-cross not found: Direct3D 11 renderer and gs-d3d11 test not built")
  endif()
endif()
if(PS2_GPU_SOURCES)
  add_library(ps2gpu STATIC engine/graphics/ps2_gpu.cpp ${PS2_GPU_SOURCES} ${PS2_SHADER_HEADERS})
  target_include_directories(ps2gpu PUBLIC engine PRIVATE ${PS2_SHADER_DIR})
  target_compile_definitions(ps2gpu PRIVATE ${PS2_GPU_DEFS})
  target_link_libraries(ps2gpu PUBLIC ${PS2_GPU_LIBS} ps2runtime ps2texpack ps2texcache)

  # the same tests once per API (DEC-079); 77: no device for that API (skip)
  foreach(api vulkan opengl d3d11)
    if(api STREQUAL "vulkan")
      set(def PS2_GPU_HAVE_VULKAN)
      set(exe ps2-vk-tests)
      set(enum PS2_GPU_VULKAN)
    elseif(api STREQUAL "opengl")
      set(def PS2_GPU_HAVE_OPENGL)
      set(exe ps2-gl-tests)
      set(enum PS2_GPU_OPENGL)
    else()
      set(def PS2_GPU_HAVE_D3D11)
      set(exe ps2-d3d11-tests)
      set(enum PS2_GPU_D3D11)
    endif()
    if(NOT def IN_LIST PS2_GPU_DEFS)
      continue()
    endif()
    add_executable(${exe} tests/gs/test_render.c)
    target_compile_definitions(${exe} PRIVATE PS2_TEST_API=${enum})
    target_link_libraries(${exe} PRIVATE ps2gpu)
    if(NOT MSVC)
      target_link_libraries(${exe} PRIVATE m)
    endif()
    set_target_properties(${exe} PROPERTIES LINKER_LANGUAGE CXX)
    add_test(NAME gs-${api} COMMAND ${exe})
    # each GPU test in its own folder: they write and remove the same pack
    # files (vk_texpack_*.zip), which raced when ctest ran them in parallel
    foreach(t gs-${api} gs-vulkan-tiles gs-vulkan-staged)
      file(MAKE_DIRECTORY ${CMAKE_BINARY_DIR}/test-${t})
    endforeach()
    set_tests_properties(gs-${api} PROPERTIES WORKING_DIRECTORY ${CMAKE_BINARY_DIR}/test-gs-${api})
    # LeakSanitizer reports allocations made by the drivers' own threads
    # (lavapipe, llvmpipe, unknown module at exit): leak detection is off for these tests only.
    set_tests_properties(gs-${api} PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 600 ENVIRONMENT "ASAN_OPTIONS=detect_leaks=0")
    if(api STREQUAL "vulkan") # DEC-126: the same checks with the tile pass in place of the layers
      add_test(NAME gs-vulkan-tiles COMMAND ${exe} WORKING_DIRECTORY ${CMAKE_BINARY_DIR}/test-gs-vulkan-tiles)
      set_tests_properties(gs-vulkan-tiles PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 600 ENVIRONMENT "ASAN_OPTIONS=detect_leaks=0;PS2_GPU_TILES=1")
      # DEC-132: the uploads into device-local buffers (staging buffer and
      # copies), which lavapipe would otherwise skip (its memory is host-visible)
      add_test(NAME gs-vulkan-staged COMMAND ${exe} WORKING_DIRECTORY ${CMAKE_BINARY_DIR}/test-gs-vulkan-staged)
      set_tests_properties(gs-vulkan-staged PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 600 ENVIRONMENT "ASAN_OPTIONS=detect_leaks=0;PS2_VK_STAGED_UPLOADS=1")
    endif()
  endforeach()
  if(TARGET ps2-gl-tests)
    # no display needed: SDL's offscreen driver (EGL)
    set_property(TEST gs-opengl APPEND PROPERTY ENVIRONMENT "SDL_VIDEO_DRIVER=offscreen")
  endif()
  if(Vulkan_FOUND AND PS2_GLSLANG)
    # the homebrew test builds its own runner with the renderer (gs2d_draw)
    set(PS2_HOMEBREW_VK_ARGS ${CMAKE_CXX_COMPILER} ${PS2_SHADER_DIR} ${Vulkan_LIBRARY})
  endif()
endif()

# DEC-073: DEFLATE, PNG and .zip readers of community texture packs (no
# external library; inputs are untrusted).
add_library(ps2packformats STATIC engine/formats/ps2_inflate.c engine/formats/ps2_png.c engine/formats/ps2_zip.c
  engine/formats/ps2_json.c)
target_include_directories(ps2packformats PUBLIC engine)
if(NOT MSVC)
  target_link_libraries(ps2packformats PUBLIC m) # ps2_json.c: pow, floor
endif()
# DEC-101: game mods (mod.json manifest, memory patches, AFS files replaced on
# the disc, texture packs); nothing of a mod is ever executed.
add_library(ps2mods STATIC engine/runtime/ps2_mods.c)
target_link_libraries(ps2mods PUBLIC ps2packformats)
add_executable(ps2-pack-formats-tests tests/formats/test_pack_formats.c)
target_link_libraries(ps2-pack-formats-tests PRIVATE ps2packformats)
add_test(NAME pack-formats COMMAND ps2-pack-formats-tests)
add_library(ps2texpack STATIC engine/graphics/ps2_texpack.c)
target_link_libraries(ps2texpack PUBLIC ps2packformats ps2runtime)
add_executable(ps2-texpack-tests tests/formats/test_texpack.c)
target_link_libraries(ps2-texpack-tests PRIVATE ps2texpack)
add_test(NAME texpack COMMAND ps2-texpack-tests WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
# ISSUE-120: pack textures decoded on worker threads, preloaded, mip levels
add_library(ps2texcache STATIC engine/graphics/ps2_texcache.cpp)
target_include_directories(ps2texcache PUBLIC engine)
target_link_libraries(ps2texcache PUBLIC ps2texpack Threads::Threads)
add_executable(ps2-texcache-tests tests/formats/test_texcache.cpp)
target_link_libraries(ps2-texcache-tests PRIVATE ps2texcache)
add_test(NAME texcache COMMAND ps2-texcache-tests WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
# DEC-096: HD textures, the game's textures upscaled on the host (launcher option)
target_sources(ps2texpack PRIVATE engine/graphics/ps2_upscale.c)
add_executable(ps2-upscale-tests tests/gs/test_upscale.c)
target_link_libraries(ps2-upscale-tests PRIVATE ps2texpack)
add_test(NAME upscale COMMAND ps2-upscale-tests)
# DEC-102: formats of SLPS-25174's files (textures #AMT, models #AMO, bundles
# #AMB), read by the dbz-studio tool; files of the disc are untrusted input.
# every reader of the game's formats (PS2 #AMT/#AMO/#AMG..., GameCube gc/)
file(GLOB DBZ_ASSET_SOURCES CONFIGURE_DEPENDS games/dbz_budokai/assets/*.c games/dbz_budokai/assets/gc/*.c)
add_library(dbzassets STATIC ${DBZ_ASSET_SOURCES})
target_include_directories(dbzassets PUBLIC games)
add_executable(dbz-assets-tests tests/formats/test_dbz_assets.c)
target_link_libraries(dbz-assets-tests PRIVATE dbzassets ps2texpack ps2engine)
set_target_properties(dbz-assets-tests PROPERTIES LINKER_LANGUAGE CXX)
add_test(NAME dbz-assets COMMAND dbz-assets-tests)
# trophies (DEC-194): the watcher on made-up memory
add_executable(dbz-trophies-tests tests/formats/test_dbz_trophies.c)
target_include_directories(dbz-trophies-tests PRIVATE games)
target_link_libraries(dbz-trophies-tests PRIVATE ps2runtime)
add_test(NAME dbz-trophies COMMAND dbz-trophies-tests ${CMAKE_SOURCE_DIR}/launcher-qt/resources/trophies.json)
# language of the European versions (DEC-202), messages over the picture (DEC-199)
add_executable(dbz-language-tests tests/formats/test_dbz_language.c engine/host/ps2_toast.c)
target_include_directories(dbz-language-tests PRIVATE games engine engine/host)
target_link_libraries(dbz-language-tests PRIVATE ps2runtime)
if(NOT MSVC)
  target_link_libraries(dbz-language-tests PRIVATE m)
endif()
add_test(NAME dbz-language COMMAND dbz-language-tests)
# DEC-214 to DEC-216: PC panel of the controller page, sounds for the controller's speaker
add_executable(dbz-padpage-tests tests/formats/test_dbz_padpage.c)
target_include_directories(dbz-padpage-tests PRIVATE games)
target_link_libraries(dbz-padpage-tests PRIVATE ps2runtime)
add_test(NAME dbz-padpage COMMAND dbz-padpage-tests)
# DEC-153: the game's model program done natively (synthetic batches)
add_executable(dbz-draw3d-tests tests/formats/test_dbz_draw3d.c games/dbz_budokai/dbz_draw3d.c)
target_include_directories(dbz-draw3d-tests PRIVATE games games/dbz_budokai)
if(NOT MSVC)
  target_link_libraries(dbz-draw3d-tests PRIVATE m)
endif()
add_test(NAME dbz-draw3d COMMAND dbz-draw3d-tests)
# GameCube readers (GCM, GX textures, #ACT, .tpl, .bnr, #ACO, #ACB): synthetic
# data and mutations always; the user's discs with GC_TEST_ISO_GD7E70 /
# GC_TEST_ISO_GZBJB2 (skipped otherwise). FR : lecteurs GameCube (DEC-139).
if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/tests/tools/test_gamecube.cpp)
  add_executable(gamecube-tests tests/tools/test_gamecube.cpp)
  target_link_libraries(gamecube-tests PRIVATE dbzassets)
  add_test(NAME gamecube COMMAND gamecube-tests)
  add_test(NAME gamecube-real-iso COMMAND gamecube-tests --real)
  set_tests_properties(gamecube-real-iso PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 600)
endif()
add_executable(ps2-mods-tests tests/formats/test_mods.c)
target_link_libraries(ps2-mods-tests PRIVATE ps2mods ps2texpack)
add_test(NAME mods COMMAND ps2-mods-tests WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})

# Phase 5.2: SDL3 presentation window (DEC-007).
find_package(SDL3 CONFIG)
if(SDL3_FOUND)
  add_library(ps2window STATIC engine/platform/ps2_window.c)
  target_include_directories(ps2window PUBLIC engine)
  target_link_libraries(ps2window PUBLIC SDL3::SDL3 ps2touch)
  if(NOT MSVC)
    target_link_libraries(ps2window PUBLIC m) # DEC-095: HDR curve (powf)
  endif()
  add_executable(ps2-window-tests tests/gs/test_window.c)
  target_link_libraries(ps2-window-tests PRIVATE ps2window)
  add_test(NAME window COMMAND ps2-window-tests)
  # SDL's offscreen driver and the system libraries it loads are outside the
  # project: leak detection off for this test only (same as gs-vulkan).
  set_tests_properties(window PROPERTIES SKIP_RETURN_CODE 77 ENVIRONMENT "ASAN_OPTIONS=detect_leaks=0")
  # Phase 5.16: live presentation at every guest VBLANK, paced (DEC-028).
  add_library(ps2live STATIC engine/platform/ps2_live.c)
  target_link_libraries(ps2live PUBLIC ps2window ps2runtime)
  # DEC-122: hardware detection and profile
  add_library(ps2hwprofile STATIC engine/platform/ps2_hwprofile.c)
  target_include_directories(ps2hwprofile PUBLIC engine)
  target_link_libraries(ps2hwprofile PUBLIC SDL3::SDL3 Threads::Threads) # FR : ps2_thread (pthread), requis sous glibc < 2.34
  add_executable(ps2-hwprofile-tests tests/gs/test_hwprofile.c)
  target_link_libraries(ps2-hwprofile-tests PRIVATE ps2hwprofile)
  add_test(NAME hwprofile COMMAND ps2-hwprofile-tests)
  # DEC-147: diagnostic log (off unless PS2_DEBUG=light|full)
  add_library(ps2debug STATIC engine/platform/ps2_debug.c)
  target_include_directories(ps2debug PUBLIC engine)
  target_link_libraries(ps2debug PUBLIC Threads::Threads)
  if(ANDROID)
    target_link_libraries(ps2debug PUBLIC log) # warnings also in Logcat (DEC-148)
  endif()
  add_executable(ps2-debug-tests tests/gs/test_debug.c)
  target_link_libraries(ps2-debug-tests PRIVATE ps2debug)
  add_test(NAME debug-log COMMAND ps2-debug-tests ${CMAKE_CURRENT_BINARY_DIR}/debug-test-logs)
  # DEC-124: sampling profiler (development tool, PS2_RUNNER_SAMPLE)
  add_library(ps2sampler STATIC engine/platform/ps2_sampler.c)
  target_include_directories(ps2sampler PUBLIC engine)
  target_link_libraries(ps2sampler PUBLIC Threads::Threads ${CMAKE_DL_LIBS}) # dladdr: libdl before glibc 2.34
  if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    # timer_create lives in librt before glibc 2.34 (Ubuntu 20.04 package build)
    # FR : timer_create est dans librt avant glibc 2.34 (paquet Ubuntu 20.04)
    target_link_libraries(ps2sampler PUBLIC rt)
  endif()
  add_executable(ps2-sampler-tests tests/gs/test_sampler.c)
  target_link_libraries(ps2-sampler-tests PRIVATE ps2sampler)
  add_test(NAME sampler COMMAND ps2-sampler-tests)
  add_executable(ps2-live-tests tests/gs/test_live.c)
  target_link_libraries(ps2-live-tests PRIVATE ps2live)
  add_test(NAME live COMMAND ps2-live-tests)
  set_tests_properties(live PROPERTIES SKIP_RETURN_CODE 77 ENVIRONMENT "ASAN_OPTIONS=detect_leaks=0")
  # Phase 5.15: host keyboard and gamepads (DEC-027), tested with an SDL virtual gamepad.
  add_library(ps2hostinput STATIC engine/platform/ps2_host_input.c)
  target_include_directories(ps2hostinput PUBLIC engine)
  target_link_libraries(ps2hostinput PUBLIC SDL3::SDL3)
  add_executable(ps2-host-input-tests tests/input/test_host_input.c)
  target_link_libraries(ps2-host-input-tests PRIVATE ps2hostinput ps2runtime)
  add_test(NAME host-input COMMAND ps2-host-input-tests)
  set_tests_properties(host-input PROPERTIES SKIP_RETURN_CODE 77 ENVIRONMENT "ASAN_OPTIONS=detect_leaks=0")
  # Phase 5.28: host sound output (DEC-041), tested with SDL's dummy audio driver.
  add_library(ps2audio STATIC engine/platform/ps2_audio.c engine/platform/ps2_pad_speaker.c engine/platform/ps2_stretch.c)
  target_include_directories(ps2audio PUBLIC engine)
  target_link_libraries(ps2audio PUBLIC SDL3::SDL3)
  if(NOT WIN32)
    target_link_libraries(ps2audio PUBLIC m)
  endif()
  target_compile_definitions(dbz-padpage-tests PRIVATE TEST_PAD_SPEAKER)
  target_link_libraries(dbz-padpage-tests PRIVATE ps2audio)
  add_executable(ps2-audio-tests tests/gs/test_audio.c)
  target_link_libraries(ps2-audio-tests PRIVATE ps2audio)
  add_test(NAME audio COMMAND ps2-audio-tests)
  set_tests_properties(audio PROPERTIES SKIP_RETURN_CODE 77 ENVIRONMENT "ASAN_OPTIONS=detect_leaks=0")
  # DEC-101: mods of the mods folder, for the launcher and the game host
  add_library(ps2modsscan STATIC engine/platform/ps2_mods_scan.c)
  target_link_libraries(ps2modsscan PUBLIC ps2mods ps2texpack SDL3::SDL3)
  add_executable(ps2-mods-scan-tests tests/formats/test_mods_scan.c)
  target_link_libraries(ps2-mods-scan-tests PRIVATE ps2modsscan)
  add_test(NAME mods-scan COMMAND ps2-mods-scan-tests WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
else()
  message(STATUS "SDL3 not found: presentation window not built")
endif()

# DEC-063: game host for the launcher (Linux, and Windows: DEC-068). The
# recompiled game is not linked in: ps2-game loads it as a shared library
# built on the user's machine (PS2_RUNNER_GAMELIB) and exports the whole
# runtime to it. On Windows a DLL cannot leave symbols unresolved, so
# ps2-game.exe exports its symbols and ships the import library
# ps2-game.dll.a that game.dll is linked against.
if(((UNIX AND NOT APPLE) OR WIN32) AND SDL3_FOUND AND TARGET ps2gpu)
  set(PS2_GAME_SOURCES engine/host/ps2_runner.c engine/host/ps2_measure.c engine/host/ps2_toast.c games/dbz_budokai/dbz_graft.c games/dbz_budokai/dbz23_graft.c games/dbz_budokai/dbz_texplaces.c games/dbz_budokai/dbz_pctext.c games/dbz_budokai/dbz_padicons.c games/dbz_budokai/dbz_opening.c
      games/dbz_budokai/dbz_draw3d.c games/dbz_budokai/dbz_trophies.c games/dbz_budokai/dbz_exit.c games/dbz_budokai/dbz_language.c games/dbz_budokai/dbz_padpage.c)
  if(ANDROID)
    # DEC-109: libps2game.so, its main is SDL_main (GameActivity); game.so
    # needs it by name (DT_NEEDED) and takes the runtime from it
    add_library(ps2-game SHARED ${PS2_GAME_SOURCES})
    set_target_properties(ps2-game PROPERTIES OUTPUT_NAME ps2game)
  else()
    add_executable(ps2-game ${PS2_GAME_SOURCES})
  endif()
  target_include_directories(ps2-game PRIVATE games)
  target_compile_definitions(ps2-game PRIVATE PS2_RUNNER_GAMELIB PS2_RUNNER_DISC PS2_RUNNER_VU1 PS2_RUNNER_WINDOW
                             PS2_RUNNER_INPUT PS2_RUNNER_AUDIO PS2_RUNNER_PAD_SPEAKER PS2_RUNNER_VK PS2_RUNNER_GRAFTS PS2_RUNNER_MODS)
  target_link_libraries(ps2-game PRIVATE "$<LINK_LIBRARY:WHOLE_ARCHIVE,ps2runtime>" ps2engine ps2gpu ps2live ps2hwprofile ps2sampler ps2debug
                        ps2hostinput ps2audio ps2modsscan dbzassets ${CMAKE_DL_LIBS})
  if(UNIX)
    target_link_libraries(ps2-game PRIVATE m) # dbz_graft.c draws a few digits
  endif()
  set_target_properties(ps2-game PROPERTIES ENABLE_EXPORTS ON LINKER_LANGUAGE CXX)
  if(WIN32)
    # import library written by CMake next to the program: ps2-game.dll.a
    set_target_properties(ps2-game PROPERTIES IMPORT_PREFIX "" IMPORT_SUFFIX ".dll.a"
                          ARCHIVE_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR})
    target_link_options(ps2-game PRIVATE -Wl,--export-all-symbols)
  endif()
  ps2_win_app(ps2-game)

  # launcher: ISO choice, recompilation on this machine, start (DEC-063)
  find_package(Git QUIET)
  set(PS2_VERSION "dev")
  set(PS2_VERSION_OVERRIDE "" CACHE STRING "Version shown by the launcher when the source has no git history (packages)")
  if(PS2_VERSION_OVERRIDE)
    set(PS2_VERSION ${PS2_VERSION_OVERRIDE})
  elseif(GIT_FOUND)
    execute_process(COMMAND ${GIT_EXECUTABLE} describe --always --dirty WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
                    OUTPUT_VARIABLE PS2_GIT_VERSION OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
    if(PS2_GIT_VERSION)
      set(PS2_VERSION ${PS2_GIT_VERSION})
    endif()
  endif()
  if(ANDROID)
    # DEC-109: libps2launcher.so, its main is SDL_main (LauncherActivity)
    add_library(ps2-launcher SHARED launcher/ps2_launcher.c launcher/launcher_core.c)
    set_target_properties(ps2-launcher PROPERTIES OUTPUT_NAME ps2launcher)
    target_link_libraries(ps2-launcher PRIVATE log) # DEC-118: messages to logcat
  else()
    add_executable(ps2-launcher launcher/ps2_launcher.c launcher/launcher_core.c)
  endif()
  target_link_libraries(ps2-launcher PRIVATE ps2launchergames)
  target_compile_definitions(ps2-launcher PRIVATE PS2_VERSION="${PS2_VERSION}" PS2_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
  target_link_libraries(ps2-launcher PRIVATE ps2engine ps2packformats ps2modsscan SDL3::SDL3)
  set_target_properties(ps2-launcher PROPERTIES LINKER_LANGUAGE CXX)
  ps2_win_app(ps2-launcher)
  if(WIN32)
    set_target_properties(ps2-launcher PROPERTIES WIN32_EXECUTABLE ON) # no console window on double-click
  endif()
  # paths are cut on purpose by snprintf (messages on screen)
  target_compile_options(ps2-launcher PRIVATE $<$<C_COMPILER_ID:GNU>:-Wno-format-truncation -Wno-restrict>)
  add_dependencies(ps2-launcher ps2-game ps2-recomp ps2-vurecomp)
  # the launcher's own check of the compiler and of the game host (no ISO)
  add_test(NAME launcher-toolchain COMMAND ps2-launcher --check-toolchain)
  set_tests_properties(launcher-toolchain PROPERTIES ENVIRONMENT "XDG_DATA_HOME=${CMAKE_BINARY_DIR}/launcher-data")
endif()
add_executable(ps2-launcher-tests tests/launcher/test_launcher.c launcher/launcher_core.c)
target_include_directories(ps2-launcher-tests PRIVATE launcher)
target_link_libraries(ps2-launcher-tests PRIVATE ps2packformats ps2launchergames)
add_test(NAME launcher COMMAND ps2-launcher-tests)

# DBZ Studio media formats (ADX, WAV, FLAC, SFD, muxers): pure C, tested without Qt.
# FR : formats médias du studio (ADX, WAV, FLAC, SFD, conteneurs), testés sans Qt.
file(GLOB DBZ_MEDIA_CORE CONFIGURE_DEPENDS tools/dbz-studio/media/*.c)
# DEC-142: third-party decoders (pl_mpeg, minimp3; tools/dbz-studio/media/third_party/README.md),
# their own code compiled without warnings. FR : code tiers, sans avertissements.
set_source_files_properties(tools/dbz-studio/media/third_party_impl.c PROPERTIES COMPILE_OPTIONS "-w")
if(DBZ_MEDIA_CORE AND EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/tests/tools/test_media.cpp)
  add_executable(dbz-media-tests tests/tools/test_media.cpp ${DBZ_MEDIA_CORE})
  target_include_directories(dbz-media-tests PRIVATE tools/dbz-studio/media engine)
  target_link_libraries(dbz-media-tests PRIVATE ps2engine)
  if(NOT WIN32)
    target_link_libraries(dbz-media-tests PRIVATE m)
  endif()
  add_test(NAME dbz-media COMMAND dbz-media-tests)
endif()

# DEC-102: DBZ Studio, the modding tool (Qt 6 Widgets): textures, AFS
# archives, models, HD upscaling into a mod, mod editor. Optional: built only
# when Qt 6 is found (PS2_BUILD_STUDIO=OFF to skip it).
option(PS2_BUILD_STUDIO "Build DBZ Studio (needs Qt 6 Widgets and Concurrent)" ON)
if(PS2_BUILD_STUDIO AND TARGET ps2modsscan)
  find_package(Qt6 QUIET COMPONENTS Widgets Concurrent)
  if(Qt6_FOUND)
    # Modules of the studio, each in its own folder (pages registered with
    # pages/page_registry.h): pages, media (audio / video), model3d, gamecube,
    # modkit, menus. FR : modules du studio, un dossier chacun.
    file(GLOB DBZ_STUDIO_MODULES CONFIGURE_DEPENDS
         tools/dbz-studio/pages/*.cpp tools/dbz-studio/media/*.cpp tools/dbz-studio/media/*.c
         tools/dbz-studio/model3d/*.cpp tools/dbz-studio/gamecube/*.cpp tools/dbz-studio/modkit/*.cpp
         tools/dbz-studio/menus/*.cpp)
    add_executable(dbz-studio tools/dbz-studio/main.cpp tools/dbz-studio/studio_window.cpp tools/dbz-studio/game_data.cpp
                   tools/dbz-studio/mod_store.cpp ${DBZ_STUDIO_MODULES})
    set_target_properties(dbz-studio PROPERTIES AUTOMOC ON)
    set(DBZ_STUDIO_VERSION "0.1.0") # DEC-103: released on its own (tags studio-v*)
    target_compile_definitions(dbz-studio PRIVATE DBZ_STUDIO_VERSION="${DBZ_STUDIO_VERSION}")
    target_link_libraries(dbz-studio PRIVATE dbzassets ps2modsscan ps2texpack ps2engine Qt6::Widgets Qt6::Concurrent)
    ps2_win_app(dbz-studio)
    add_executable(dbz-studio-tests tests/tools/test_dbz_studio.cpp tools/dbz-studio/game_data.cpp tools/dbz-studio/mod_store.cpp
                   tools/dbz-studio/modkit/hd_check.cpp tools/dbz-studio/model3d/amo_mesh.cpp tools/dbz-studio/model3d/soft_raster.cpp
                   tools/dbz-studio/model3d/obj_io.cpp)
    target_include_directories(dbz-studio-tests PRIVATE tools/dbz-studio)
    target_link_libraries(dbz-studio-tests PRIVATE dbzassets ps2modsscan ps2texpack ps2engine Qt6::Gui)
    add_test(NAME dbz-studio COMMAND dbz-studio-tests)
    set_tests_properties(dbz-studio PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen;ASAN_OPTIONS=detect_leaks=0")
    if(WIN32)
      set_target_properties(dbz-studio PROPERTIES WIN32_EXECUTABLE ON)
    endif()
  else()
    message(STATUS "Qt 6 not found: DBZ Studio not built")
  endif()
endif()

# Real-game validation (needs PS2_TEST_ISO_SLPS25174, skipped otherwise).
if(Python3_FOUND)
  add_test(NAME recomp-game-probe
           COMMAND ${Python3_EXECUTABLE} -I ${CMAKE_SOURCE_DIR}/tests/recomp/run_game_probe.py
                   $<TARGET_FILE:ps2-recomp> ${CMAKE_C_COMPILER} ${CMAKE_SOURCE_DIR})
  set_tests_properties(recomp-game-probe PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 600)
  add_test(NAME vu-game
           COMMAND ${Python3_EXECUTABLE} -I ${CMAKE_SOURCE_DIR}/tests/vu/run_vu_game.py
                   $<TARGET_FILE:ps2-vurecomp> ${CMAKE_C_COMPILER} ${CMAKE_SOURCE_DIR})
  set_tests_properties(vu-game PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 900)
  add_test(NAME game-boot
           COMMAND ${Python3_EXECUTABLE} -I ${CMAKE_SOURCE_DIR}/tests/kernel/run_game_boot.py
                   $<TARGET_FILE:ps2-recomp> $<TARGET_FILE:ps2-vurecomp> ${CMAKE_C_COMPILER} ${CMAKE_CXX_COMPILER} ${CMAKE_SOURCE_DIR})
  set_tests_properties(game-boot PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 900)
endif()

# Phase 4: self-test homebrew built with clang/ld.lld (skipped if absent),
# recompiled and compared with the same source compiled for the host.
if(Python3_FOUND)
  add_test(NAME homebrew-selftest
           COMMAND ${Python3_EXECUTABLE} -I ${CMAKE_SOURCE_DIR}/tests/homebrew/run_homebrew.py
                   $<TARGET_FILE:ps2-recomp> $<TARGET_FILE:ps2-disasm> $<TARGET_FILE:ps2-vurecomp> ${CMAKE_C_COMPILER}
                   ${CMAKE_SOURCE_DIR} ${PS2_HOMEBREW_VK_ARGS})
  set_tests_properties(homebrew-selftest PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 900)
endif()

# DBZ Launcher (DEC-093): Qt 6 launcher next to the SDL3 one. Built only
# when Qt 6 is found; the engine and the old launcher never depend on it.
option(PS2_QT_LAUNCHER "Build the Qt 6 DBZ Launcher (launcher-qt/)" ON)
if(PS2_QT_LAUNCHER)
  find_package(Qt6 6.5 QUIET COMPONENTS Core Gui Widgets Network Concurrent Test)
  if(Qt6_FOUND)
    add_subdirectory(launcher-qt)
  else()
    message(STATUS "Qt 6 not found: DBZ Launcher (launcher-qt) not built")
  endif()
endif()
