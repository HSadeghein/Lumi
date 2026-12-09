# Dependencies that are too expensive to configure on every build.
#
# SDL3 lives in its own CMake project, built once and installed into
# third_party/ by scripts/build_deps.ps1. The main project then consumes it
# with find_package, so its configure step never walks SDL's CMakeLists.
#
# Why it was split out: SDL3 uses file(GLOB ... CONFIGURE_DEPENDS), which made
# CMake re-run on essentially every build even when nothing changed. (This
# project also used to build SDL_shadercross and its LLVM-based DXC fork for
# the SDL_GPU renderer; the Vulkan renderer compiles shaders with the Vulkan
# SDK's Slang instead, so that is gone.)
#
# Nothing in the main build references this project. Re-run the script after
# editing this file or bumping a version; rebuilds are incremental.

cmake_minimum_required(VERSION 3.20)
project(lumi_deps LANGUAGES C CXX)

include(FetchContent)

# SDL's Vulkan support needs the headers; the renderer needs the rest of the
# SDK, but that is the main project's concern.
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
# The renderer creates its Vulkan surface through SDL (SDL_WINDOW_VULKAN,
# SDL_Vulkan_CreateSurface) and gets the loader's vkGetInstanceProcAddr from
# it.
set(SDL_VULKAN ON CACHE BOOL "" FORCE)
set(SDL_STATIC ON CACHE BOOL "" FORCE)
set(SDL_SHARED OFF CACHE BOOL "" FORCE)
FetchContent_MakeAvailable(SDL3)
