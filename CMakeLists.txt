cmake_minimum_required(VERSION 3.20)
project(TestSDL LANGUAGES CXX C)

include(FetchContent)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# clangd and other editor tooling read compile_commands.json. .vscode/settings.json
# asks CMake Tools for the same thing, but setting it here means a plain terminal
# configure produces it as well, so the tooling does not depend on a gitignored file.
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

find_package(Vulkan REQUIRED)

# -----------------------------------------------------------------------------
# Prebuilt dependencies: SDL3 and SDL_shadercross.
#
# These are configured, built and installed once into third_party/ by
# scripts/build_deps.ps1, and consumed here with find_package. They are not
# add_subdirectory'd into this project because together they dominate configure
# time: SDL_shadercross pulls in SPIRV-Cross, SPIRV-Tools and the
# DirectXShaderCompiler LLVM fork, whose CMakeLists run hundreds of compiler
# probes, and SDL3's file(GLOB ... CONFIGURE_DEPENDS) made CMake re-run on
# essentially every build.
#
# See deps/CMakeLists.txt for the build side of the split.
# -----------------------------------------------------------------------------
set(LUMI_DEPS_PREFIX "${CMAKE_CURRENT_SOURCE_DIR}/third_party"
    CACHE PATH "Install prefix of the prebuilt dependency tree")

list(PREPEND CMAKE_PREFIX_PATH "${LUMI_DEPS_PREFIX}")

if(NOT EXISTS "${LUMI_DEPS_PREFIX}/cmake/SDL3Config.cmake")
    message(FATAL_ERROR
        "Prebuilt dependencies not found in ${LUMI_DEPS_PREFIX}.\n"
        "Build them once with:\n"
        "    pwsh -File scripts/build_deps.ps1\n"
        "or point -DLUMI_DEPS_PREFIX=... at an existing install prefix.")
endif()

find_package(SDL3 CONFIG REQUIRED)
find_package(SDL3_shadercross CONFIG REQUIRED)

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

# EnTT is the entity/component store the simulation layer is built on. Fetched
# rather than vendored as a submodule so a fresh clone builds without an extra
# `git submodule` step; pinned to a 3.x tag because the component/system code
# in src/sim uses the 3.x API surface.
FetchContent_Declare(
    entt
    GIT_REPOSITORY https://github.com/skypjack/entt
    GIT_TAG v3.16.0
    GIT_SHALLOW TRUE
)
FetchContent_MakeAvailable(entt)

# SDL_shadercross (and the vendored SPIRV-Cross / SPIRV-Tools / DirectXShaderCompiler
# it needs) is built by the deps project, not here. The options that drive it --
# SDLSHADERCROSS_VENDORED, SDLSHADERCROSS_DXC, ENABLE_SPIRV_CODEGEN and friends --
# live in deps/CMakeLists.txt.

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

# Engine: SDL backend, rendering, assets, input, and the simulation layer.
# Games link against it and provide only their own content (spawning entities,
# world bounds) plus the App/main wiring.
add_library(Lumi STATIC
    src/input/input.cpp
    src/render/renderer.cpp
    src/render/camera.cpp
    src/render/render_resources.cpp
    src/render/frame_state.cpp
    src/render/upload_arena.cpp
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
    src/sim/world.cpp
    src/sim/systems.cpp
    src/sim/schedule.cpp
    src/sim/extract_render_list.cpp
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
target_link_libraries(Lumi PUBLIC SDL3::SDL3-static SDL3_shadercross::SDL3_shadercross
                                 ImGui EnTT::EnTT)

add_executable(TestSDL
    src/main.cpp
    src/app/app.cpp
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
    # scripts/build_deps.ps1 installs it into the deps prefix's bin/ directory
    # along with the rest of the prebuilt dependency tree.
    set(DXC_RUNTIME_BIN_DIR "${LUMI_DEPS_PREFIX}/bin")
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
