# FR : Compilation Windows x86-64 depuis Linux avec llvm-mingw.
# Cross-compilation of the Windows x86-64 build from Linux (DEC-081), with
# llvm-mingw (https://github.com/mstorsjo/llvm-mingw, UCRT, ubuntu x86_64
# host) and the SDL3 MinGW development package (SDL3-devel-*-mingw):
#
#   LLVM_MINGW=/path/to/llvm-mingw-<ver>-ucrt-ubuntu-22.04-x86_64 \
#   SDL3_MINGW=/path/to/SDL3-<ver>/x86_64-w64-mingw32 \
#   cmake -S . -B build/win64 -DCMAKE_BUILD_TYPE=Release \
#     -DCMAKE_TOOLCHAIN_FILE=scripts/llvm-mingw-x86_64.cmake \
#     -DPS2_SPIRV_CROSS=/path/to/host/spirv-cross
#
# Host programs (glslangValidator, spirv-cross, python) are taken from Linux.
# Vulkan is never taken from the Linux system: with VULKAN_MINGW (prefix of
# Vulkan-Headers and of a Vulkan-Loader built with this file: include/,
# lib/libvulkan-1.dll.a, bin/vulkan-1.dll; DEC-083) the Vulkan renderer is
# built too, otherwise only OpenGL and Direct3D 11. The targets
# that run a program they just built (VU and EE test cases) fail: they need
# Windows. Nothing built here is run on Linux.
set(CMAKE_SYSTEM_NAME Windows)
set(CMAKE_SYSTEM_PROCESSOR x86_64)

if(NOT DEFINED ENV{LLVM_MINGW} OR NOT DEFINED ENV{SDL3_MINGW})
  message(FATAL_ERROR "set LLVM_MINGW and SDL3_MINGW (see the top of this file)")
endif()
set(_tc "$ENV{LLVM_MINGW}")
set(CMAKE_C_COMPILER "${_tc}/bin/x86_64-w64-mingw32-clang")
set(CMAKE_CXX_COMPILER "${_tc}/bin/x86_64-w64-mingw32-clang++")
set(CMAKE_RC_COMPILER "${_tc}/bin/x86_64-w64-mingw32-windres")

set(CMAKE_FIND_ROOT_PATH "${_tc}/x86_64-w64-mingw32" "$ENV{SDL3_MINGW}")
if(DEFINED ENV{VULKAN_MINGW})
  list(APPEND CMAKE_FIND_ROOT_PATH "$ENV{VULKAN_MINGW}")
endif()
# Qt 6 built for Windows with this file (DBZ Studio, DEC-103): QT6_MINGW is
# its prefix; the host Qt (moc, rcc) is given with -DQT_HOST_PATH
if(DEFINED ENV{QT6_MINGW})
  list(APPEND CMAKE_FIND_ROOT_PATH "$ENV{QT6_MINGW}")
endif()
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)
