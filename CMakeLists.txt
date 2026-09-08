cmake_minimum_required(VERSION 3.20)
project(TestSDL LANGUAGES CXX C)

include(FetchContent)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

find_package(Vulkan REQUIRED)

FetchContent_Declare(
    SDL3
    GIT_REPOSITORY https://github.com/libsdl-org/SDL
    GIT_TAG release-3.4.4
    GIT_SHALLOW TRUE
)
set(SDL_VULKAN OFF CACHE BOOL "" FORCE)
set(SDL_STATIC ON CACHE BOOL "" FORCE)
set(SDL_SHARED OFF CACHE BOOL "" FORCE)
FetchContent_MakeAvailable(SDL3)

FetchContent_Declare(
    stb
    GIT_REPOSITORY https://github.com/nothings/stb
    GIT_TAG master
    GIT_SHALLOW TRUE
)
FetchContent_MakeAvailable(stb)

# tinygltf v3: the mainline loader is a C11 library shipped as loose sources
# (tiny_gltf_v3.c + headers) with no library target of its own, so the .c file is
# compiled straight into Lumi below.
FetchContent_Declare(
    tinygltf
    GIT_REPOSITORY https://github.com/syoyo/tinygltf
    GIT_TAG v3.0.1
    GIT_SHALLOW TRUE
)
set(TINYGLTF3_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(TINYGLTF3_INSTALL OFF CACHE BOOL "" FORCE)
FetchContent_MakeAvailable(tinygltf)

# SDL_shadercross is vendored as a git submodule (extern/SDL_shadercross) instead of
# FetchContent so its nested submodules (SPIRV-Cross, SPIRV-Tools, DirectXShaderCompiler)
# can be managed with `git submodule update --init --recursive`.
set(SDLSHADERCROSS_VENDORED ON CACHE BOOL "" FORCE)
set(SDLSHADERCROSS_SPIRVCROSS_SHARED OFF CACHE BOOL "" FORCE)
set(SDLSHADERCROSS_DXC ON CACHE BOOL "" FORCE)
# Required for SDL_ShaderCross_CompileSPIRVFromHLSL: the vendored DXC must be built
# with SPIR-V codegen support, or HLSL->SPIRV compilation fails at runtime.
set(ENABLE_SPIRV_CODEGEN ON CACHE BOOL "" FORCE)
# DXC's LLVM CMake hands clang-cl the GNU-style "-Wall", but clang-cl parses that as
# MSVC's /Wall, which is clang's -Weverything; DXC then forces /WX on Debug builds, so
# every vendored LLVM header trips something (-Wc++98-compat, -Wsign-conversion, ...)
# and the build dies. Nothing here consumes DXC's warnings, so turn them off and stop
# its /WX from promoting whatever clang still reports by default (-Wswitch, ...).
# The -Wno-error is scoped to the vendored tree by restoring COMPILE_OPTIONS after.
# set(LLVM_ENABLE_WARNINGS OFF CACHE BOOL "" FORCE)
# get_directory_property(LUMI_SAVED_COMPILE_OPTIONS COMPILE_OPTIONS)
# add_compile_options(-Wno-error)
# EXCLUDE_FROM_ALL keeps shadercross.exe, dxc.exe, the spirv-* CLI tools and the
# SPIRV-Tools examples out of the default build target; the static lib and
# dxcompiler/dxil DLLs are still built because Lumi links them.
add_subdirectory(extern/SDL_shadercross EXCLUDE_FROM_ALL)
# set_directory_properties(PROPERTIES COMPILE_OPTIONS "${LUMI_SAVED_COMPILE_OPTIONS}")

# Dear ImGui is vendored as a git submodule (extern/imgui), pinned to a release
# tag rather than tracking a branch — a UI library has no reason to float to
# whatever's newest on every `submodule update --remote`. It ships no
# CMakeLists of its own, so the target is built by hand: core sources plus
# just the two backends this project actually uses (SDL3 for
# window/input, SDL_GPU for rendering). imgui_demo.cpp is deliberately
# excluded — nothing here uses the demo window.
add_library(ImGui STATIC
    extern/imgui/imgui.cpp
    extern/imgui/imgui_draw.cpp
    extern/imgui/imgui_tables.cpp
    extern/imgui/imgui_widgets.cpp
    extern/imgui/backends/imgui_impl_sdl3.cpp
    extern/imgui/backends/imgui_impl_sdlgpu3.cpp
)
target_include_directories(ImGui PUBLIC extern/imgui extern/imgui/backends)
target_link_libraries(ImGui PUBLIC SDL3::SDL3-static)

# Engine: SDL backend, rendering, assets, and input. Platform/GPU-facing code
# that knows nothing about this specific game; games link against it and only
# provide gameplay logic (game.cpp) and the App/main wiring.
add_library(Lumi STATIC
    src/input/input.cpp
    src/render/renderer.cpp
    src/render/camera.cpp
    src/render/render_resources.cpp
    src/render/gpu_upload.cpp
    src/render/sdl_backend.cpp
    src/render/imgui_overlay.cpp
    src/assets/assets.cpp
    src/assets/texture_data.cpp
    src/assets/shader_data.cpp
    src/assets/buffer_data.cpp
    src/assets/stb_impl.cpp
    src/assets/mesh_data.cpp
    src/assets/gltf.cpp
    ${tinygltf_SOURCE_DIR}/tiny_gltf_v3.c
)

# tinygltf v3 is C11; only the .c file is affected by these.
set_target_properties(Lumi PROPERTIES C_STANDARD 11 C_STANDARD_REQUIRED ON)
# Gives tg3_parse_file() its stdio-backed filesystem callbacks, which is also
# what resolves a .gltf's external .bin buffers and image files.
set_source_files_properties(${tinygltf_SOURCE_DIR}/tiny_gltf_v3.c
    PROPERTIES COMPILE_DEFINITIONS TINYGLTF3_ENABLE_FS)

target_include_directories(Lumi PUBLIC src ${stb_SOURCE_DIR} ${tinygltf_SOURCE_DIR})

# Shader hot reload (press Y) recompiles from the source tree, so an edit takes
# effect without a rebuild re-staging the files. sdl_backend falls back to the
# staged copies next to the executable when these directories are absent, which
# is what a build run from anywhere but this machine sees.
target_compile_definitions(Lumi PRIVATE
    LUMI_SHADER_SOURCE_DIR="${CMAKE_SOURCE_DIR}/assets/shaders"
    LUMI_SHADER_INCLUDE_SOURCE_DIR="${CMAKE_SOURCE_DIR}/src/shared")
target_link_libraries(Lumi PUBLIC SDL3::SDL3-static SDL3_shadercross::SDL3_shadercross ImGui)

add_executable(TestSDL
    src/main.cpp
    src/app/app.cpp
    src/game/game.cpp
)

target_link_libraries(TestSDL PRIVATE Lumi)

# Models/textures are loaded relative to the executable (sdl_backend::get_base_path),
# so the art tree is staged next to it rather than being read out of the source dir.
add_custom_command(TARGET TestSDL POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        "${CMAKE_SOURCE_DIR}/art"
        "$<TARGET_FILE_DIR:TestSDL>/art"
    COMMENT "Staging art/ next to TestSDL.exe"
    VERBATIM
)

# Shader source is compiled at runtime from assets/shaders, so the .hlsl files
# are staged where sdl_backend::get_shader_dir() looks for them.
add_custom_command(TARGET TestSDL POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        "${CMAKE_SOURCE_DIR}/assets/shaders"
        "$<TARGET_FILE_DIR:TestSDL>/shaders"
    COMMENT "Staging assets/shaders next to TestSDL.exe"
    VERBATIM
)

# Those shaders #include the shared CPU/GPU headers (src/shared), so they are
# staged where sdl_backend::get_shader_include_dir() looks for them and handed
# to the HLSL compiler as its include directory.
add_custom_command(TARGET TestSDL POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        "${CMAKE_SOURCE_DIR}/src/shared"
        "$<TARGET_FILE_DIR:TestSDL>/shaders/include"
    COMMENT "Staging shared CPU/GPU shader headers next to TestSDL.exe"
    VERBATIM
)

if(WIN32)
    # Ensure runtime uses the vendored DXC built with SPIR-V codegen support.
    set(DXC_RUNTIME_BIN_DIR "${CMAKE_BINARY_DIR}/extern/SDL_shadercross/external/DirectXShaderCompiler/bin")
    add_custom_command(TARGET TestSDL POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${DXC_RUNTIME_BIN_DIR}/dxcompiler.dll"
            "$<TARGET_FILE_DIR:TestSDL>/dxcompiler.dll"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${DXC_RUNTIME_BIN_DIR}/dxil.dll"
            "$<TARGET_FILE_DIR:TestSDL>/dxil.dll"
        COMMENT "Copying vendored DXC runtime DLLs (dxcompiler/dxil) next to TestSDL.exe"
        VERBATIM
    )
endif()
