# Dependencies that are too expensive to configure on every build.
#
# SDL3 and SDL_shadercross live in their own CMake project, built once and
# installed into third_party/ by scripts/build_deps.ps1. The main project then
# consumes them with find_package, so its configure step never walks their
# CMakeLists.
#
# Why they were split out: SDL_shadercross pulls in SPIRV-Cross, SPIRV-Tools and
# the DirectXShaderCompiler LLVM fork, whose CMakeLists run hundreds of compiler
# probes on every configure. SDL3 additionally uses file(GLOB ... CONFIGURE_DEPENDS),
# which made CMake re-run on essentially every build even when nothing changed.
#
# Nothing in the main build references this project. Re-run the script after
# editing this file or bumping a version; rebuilds are incremental.

cmake_minimum_required(VERSION 3.20)
project(lumi_deps LANGUAGES C CXX)

include(FetchContent)

# Matches the main project, which asks for Vulkan too.
find_package(Vulkan REQUIRED)

# Install next to the source tree unless the caller says otherwise.
if(CMAKE_INSTALL_PREFIX_INITIALIZED_TO_DEFAULT)
    set(CMAKE_INSTALL_PREFIX "${CMAKE_CURRENT_SOURCE_DIR}/../third_party"
        CACHE PATH "Where the prebuilt dependencies are installed" FORCE)
endif()

# --- SDL3 --------------------------------------------------------------------
FetchContent_Declare(
    SDL3
    GIT_REPOSITORY https://github.com/libsdl-org/SDL
    GIT_TAG release-3.4.4
    GIT_SHALLOW TRUE
)
# SDL_INSTALL defaults to off because this is not SDL's own top-level project,
# and without it no SDL3Config.cmake is installed for find_package to find.
# Tests and examples are off so the install tree stays small.
set(SDL_INSTALL ON CACHE BOOL "" FORCE)
set(SDL_TESTS OFF CACHE BOOL "" FORCE)
set(SDL_EXAMPLES OFF CACHE BOOL "" FORCE)
set(SDL_VULKAN OFF CACHE BOOL "" FORCE)
set(SDL_STATIC ON CACHE BOOL "" FORCE)
set(SDL_SHARED OFF CACHE BOOL "" FORCE)
FetchContent_MakeAvailable(SDL3)

# --- SDL_shadercross ---------------------------------------------------------
# Vendored as a git submodule (extern/SDL_shadercross) rather than FetchContent,
# so its nested submodules (SPIRV-Cross, SPIRV-Tools, DirectXShaderCompiler) can
# be managed with `git submodule update --init --recursive`.
set(SDLSHADERCROSS_VENDORED ON CACHE BOOL "" FORCE)
set(SDLSHADERCROSS_SPIRVCROSS_SHARED OFF CACHE BOOL "" FORCE)
set(SDLSHADERCROSS_DXC ON CACHE BOOL "" FORCE)
# The shadercross CLI is unused by the engine; leaving it out skips building
# shadercross.exe as well as its static variant.
set(SDLSHADERCROSS_CLI OFF CACHE BOOL "" FORCE)
# Defaults to off for a subproject, and there is no SDL3_shadercrossConfig.cmake
# without it.
set(SDLSHADERCROSS_INSTALL ON CACHE BOOL "" FORCE)
# Required for SDL_ShaderCross_CompileSPIRVFromHLSL: the vendored DXC must be
# built with SPIR-V codegen support, or HLSL->SPIRV compilation fails at runtime.
set(ENABLE_SPIRV_CODEGEN ON CACHE BOOL "" FORCE)
# Keeps LLVM's install rules to toolchain-only, so the intermediate LLVM/Clang
# static libraries are not copied into the install tree. dxcompiler.dll/dxil.dll
# and their import libraries are still installed, because SDL_shadercross
# installs the vendored targets it exports itself.
set(LLVM_INSTALL_TOOLCHAIN_ONLY ON CACHE BOOL "" FORCE)

# NOTE: no EXCLUDE_FROM_ALL here, deliberately. Two reasons, both of which
# silently produced an empty install tree:
#   1. CMake excludes an EXCLUDE_FROM_ALL subdirectory's install() rules from the
#      parent's install script entirely, so nothing under third_party/ was
#      written even though the script reported success.
#   2. Its targets are dropped from the ALL target, so SDL3_shadercross-static
#      (and every vendored dependency behind it) was never compiled.
# SPIRV-Cross, SPIRV-Tools and DirectXShaderCompiler are still added with
# EXCLUDE_FROM_ALL from inside SDL_shadercross, so only what the static library
# actually links gets built here.
add_subdirectory(
    "${CMAKE_CURRENT_SOURCE_DIR}/../extern/SDL_shadercross"
    "${CMAKE_CURRENT_BINARY_DIR}/SDL_shadercross"
)
