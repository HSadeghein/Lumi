cmake_minimum_required(VERSION 3.20)
project(lumi LANGUAGES CXX C)

include(FetchContent)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# clangd and other editor tooling read compile_commands.json. .vscode/settings.json
# asks CMake Tools for the same thing, but setting it here means a plain terminal
# configure produces it as well, so the tooling does not depend on a gitignored file.
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# The renderer is Vulkan 1.3 on vulkan-hpp's RAII layer. Everything comes from
# the Vulkan SDK (VULKAN_SDK): the headers, VMA (Include/vma) and Slang, which
# compiles the HLSL shaders to SPIR-V at runtime. The loader itself is not
# linked: SDL loads it and hands vulkan-hpp vkGetInstanceProcAddr.
find_package(Vulkan REQUIRED)

# FindVulkan has no Slang component, so the SDK's copy is found here, next to
# the headers FindVulkan found. slang.dll is a small loader: it opens
# slang-compiler.dll at runtime, and the SPIR-V optimizer lives in
# slang-glslang.dll, so all three are copied next to lumi.exe.
get_filename_component(LUMI_VULKAN_SDK_DIR "${Vulkan_INCLUDE_DIR}" DIRECTORY)
find_library(LUMI_SLANG_LIBRARY NAMES slang REQUIRED NO_DEFAULT_PATH
    HINTS "${LUMI_VULKAN_SDK_DIR}/Lib")
set(LUMI_SLANG_RUNTIME_DLLS
    "${LUMI_VULKAN_SDK_DIR}/Bin/slang.dll"
    "${LUMI_VULKAN_SDK_DIR}/Bin/slang-compiler.dll"
    "${LUMI_VULKAN_SDK_DIR}/Bin/slang-glslang.dll")
foreach(dll IN LISTS LUMI_SLANG_RUNTIME_DLLS)
    if(NOT EXISTS "${dll}")
        message(FATAL_ERROR "The Vulkan SDK has no ${dll}: install its Slang component")
    endif()
endforeach()
# Slang 2026.1 (Vulkan SDK 1.4.341) crashes generating SPIR-V for the smoke
# shaders; 2026.17 (SDK 1.4.363) compiles them all. A build tree configured
# against an older SDK keeps its paths in the cache: delete CMakeCache.txt.
set(LUMI_SLANG_MIN_VERSION 2026.17)
file(STRINGS "${Vulkan_INCLUDE_DIR}/slang/slang-tag-version.h" LUMI_SLANG_VERSION
     REGEX "SLANG_VERSION_NUMERIC")
string(REGEX REPLACE ".*\"([0-9.]+)\".*" "\\1" LUMI_SLANG_VERSION "${LUMI_SLANG_VERSION}")
if(LUMI_SLANG_VERSION VERSION_LESS LUMI_SLANG_MIN_VERSION)
    message(FATAL_ERROR
        "Slang ${LUMI_SLANG_VERSION} in ${LUMI_VULKAN_SDK_DIR} is older than "
        "${LUMI_SLANG_MIN_VERSION}: install Vulkan SDK 1.4.363 or newer. If "
        "VULKAN_SDK already points at a newer SDK, delete build/CMakeCache.txt.")
endif()
add_library(lumi_slang SHARED IMPORTED)
set_target_properties(lumi_slang PROPERTIES
    IMPORTED_IMPLIB "${LUMI_SLANG_LIBRARY}"
    IMPORTED_LOCATION "${LUMI_VULKAN_SDK_DIR}/Bin/slang.dll"
    INTERFACE_INCLUDE_DIRECTORIES "${Vulkan_INCLUDE_DIR}")

# -----------------------------------------------------------------------------
# Prebuilt dependency: SDL3 (window, input, paths, the Vulkan surface).
#
# Configured, built and installed once into third_party/ by
# scripts/build_deps.ps1, and consumed here with find_package. Not
# add_subdirectory'd into this project because SDL3's
# file(GLOB ... CONFIGURE_DEPENDS) made CMake re-run on essentially every
# build.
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

# Dear ImGui is vendored as a git submodule (extern/imgui), pinned to a release
# tag rather than tracking a branch — a UI library has no reason to float to
# whatever's newest on every `submodule update --remote`. It ships no
# CMakeLists of its own, so the target is built by hand: core sources plus
# just the two backends this project actually uses (SDL3 for
# window/input, Vulkan for rendering). imgui_demo.cpp is deliberately
# excluded — nothing here uses the demo window.
# ImGuizmo draws the editor's transform gizmos on top of ImGui. Pinned to a
# commit known to build against the vendored ImGui, since it reaches into
# ImGui's internals. Only ImGuizmo.cpp is compiled, straight into the ImGui
# target: its own CMakeLists builds several unrelated editor widgets and links
# no ImGui, so SOURCE_SUBDIR points at a directory with no CMakeLists to fetch
# the sources without adding that project.
FetchContent_Declare(
    imguizmo
    GIT_REPOSITORY https://github.com/CedricGuillemet/ImGuizmo
    GIT_TAG 18cef5e031d8c6973d80284c67f60549fafd78c1
    SOURCE_SUBDIR do-not-add-subdirectory
)
FetchContent_MakeAvailable(imguizmo)

add_library(ImGui STATIC
    extern/imgui/imgui.cpp
    extern/imgui/imgui_draw.cpp
    extern/imgui/imgui_tables.cpp
    extern/imgui/imgui_widgets.cpp
    extern/imgui/backends/imgui_impl_sdl3.cpp
    extern/imgui/backends/imgui_impl_vulkan.cpp
    ${imguizmo_SOURCE_DIR}/src/ImGuizmo.cpp
)
target_include_directories(ImGui PUBLIC extern/imgui extern/imgui/backends
                                        ${imguizmo_SOURCE_DIR}/src)
# No Vulkan prototypes anywhere (nothing links the loader): the ImGui backend
# loads its entry points through ImGui_ImplVulkan_LoadFunctions instead.
target_compile_definitions(ImGui PUBLIC VK_NO_PROTOTYPES)
target_link_libraries(ImGui PUBLIC SDL3::SDL3-static Vulkan::Headers)

# -----------------------------------------------------------------------------
# Engine layers. Each directory is its own library, and a library links only
# the layers below it, so a forbidden dependency (render -> sim, sim -> SDL)
# fails to compile or link instead of slipping through review. It also keeps
# rebuilds small: editing a system recompiles lumi_sim, not the renderer.
#
#   lumi_core    core/, shared/, input/        no SDL, no GPU
#   lumi_assets  assets/                       core + stb + tinygltf
#   lumi_sim     sim/                          core + EnTT (+ render_list.hpp)
#   lumi_render  render/, platform/            core + assets + SDL + Vulkan
#   lumi_editor  editor/                       sim + render + ImGui
#   lumi         app/, main.cpp                everything
#
# scripts/check_layers.py enforces the same table at the #include level (it
# runs as a ctest), because all targets share the src/ include root.
# -----------------------------------------------------------------------------
add_library(lumi_core STATIC
    src/input/input_source.cpp
    src/input/bindings.cpp
    src/input/action_tracker.cpp
    src/input/input_recording.cpp
    src/core/shadow_cascades.cpp
    src/core/particle_effect.cpp
    src/core/smoke_domain.cpp
    src/core/spirv_reflect.cpp
    src/core/shader_cache_entry.cpp
    src/core/profiler.cpp
    src/core/log.cpp
)
target_include_directories(lumi_core PUBLIC src)

add_library(lumi_assets STATIC
    src/assets/assets.cpp
    src/assets/texture_data.cpp
    src/assets/shader_data.cpp
    src/assets/buffer_data.cpp
    src/assets/stb_impl.cpp
    src/assets/mesh_data.cpp
    src/assets/gltf.cpp
    src/assets/palette_data.cpp
    src/assets/particle_effect_io.cpp
    ${tinygltf_SOURCE_DIR}/tiny_gltf_v3.c
)
# tinygltf v3 is C11; only the .c file is affected by these.
set_target_properties(lumi_assets PROPERTIES C_STANDARD 11 C_STANDARD_REQUIRED ON)
# Gives tg3_parse_file() its stdio-backed filesystem callbacks, which is also
# what resolves a .gltf's external .bin buffers and image files.
set_source_files_properties(${tinygltf_SOURCE_DIR}/tiny_gltf_v3.c
    PROPERTIES COMPILE_DEFINITIONS TINYGLTF3_ENABLE_FS)
target_include_directories(lumi_assets PUBLIC ${stb_SOURCE_DIR} ${tinygltf_SOURCE_DIR})
target_link_libraries(lumi_assets PUBLIC lumi_core)

add_library(lumi_sim STATIC
    src/sim/world.cpp
    src/sim/prefab.cpp
    src/sim/prefab_io.cpp
    src/sim/component_fields.cpp
    src/sim/world_snapshot.cpp
    src/sim/scene_io.cpp
    src/sim/edit_history.cpp
    src/sim/systems.cpp
    src/sim/schedule.cpp
    src/sim/extract_render_list.cpp
)
target_link_libraries(lumi_sim PUBLIC lumi_core EnTT::EnTT)

add_library(lumi_render STATIC
    src/platform/platform.cpp
    src/platform/sdl_input.cpp
    src/render/renderer.cpp
    src/render/camera.cpp
    src/render/render_resources.cpp
    src/render/frame_state.cpp
    src/render/gbuffer.cpp
    src/render/upload_arena.cpp
    src/render/imgui_overlay.cpp
    src/render/screenshot.cpp
    src/render/shadow_map.cpp
    src/render/particle_system.cpp
    src/render/smoke_system.cpp
    src/render/vk_device.cpp
    src/render/vk_resources.cpp
    src/render/vk_pipelines.cpp
    src/render/vk_commands.cpp
    src/render/vk_shader_compiler.cpp
    src/render/vk_mem_alloc.cpp
)
# vulkan-hpp without exceptions: every vk::raii factory returns
# std::expected<handle, vk::Result> (C++23), and an out-of-date swapchain is a
# result to handle, not an error. Set for the whole target so every file that
# includes vulkan-hpp agrees.
target_compile_definitions(lumi_render PUBLIC VK_NO_PROTOTYPES)
target_compile_definitions(lumi_render PRIVATE
    VULKAN_HPP_NO_EXCEPTIONS
    VULKAN_HPP_USE_STD_EXPECTED
    VULKAN_HPP_HANDLE_ERROR_OUT_OF_DATE_AS_SUCCESS
    VULKAN_HPP_DISPATCH_LOADER_DYNAMIC=1
    # vk::raii::Context takes SDL's vkGetInstanceProcAddr rather than
    # loading vulkan-1.dll itself.
    VULKAN_HPP_ENABLE_DYNAMIC_LOADER_TOOL=0
    VULKAN_HPP_NO_SMART_HANDLE
    # vk:: structs as aggregates, so they take designated initializers.
    VULKAN_HPP_NO_CONSTRUCTORS)
# VMA's implementation is compiled once, in its own file, without the
# precompiled header (which already includes vk_mem_alloc.h without it).
set_source_files_properties(src/render/vk_mem_alloc.cpp
    PROPERTIES SKIP_PRECOMPILE_HEADERS ON)
# Shader hot reload (press Y) recompiles from the source tree, so an edit takes
# effect without a rebuild re-staging the files. The platform layer falls back
# to the staged copies next to the executable when these directories are
# absent, which is what a build run from anywhere but this machine sees.
target_compile_definitions(lumi_render PRIVATE
    LUMI_SHADER_SOURCE_DIR="${CMAKE_SOURCE_DIR}/assets/shaders"
    LUMI_SHADER_INCLUDE_SOURCE_DIR="${CMAKE_SOURCE_DIR}/src/shared"
    LUMI_PREFAB_SOURCE_DIR="${CMAKE_SOURCE_DIR}/assets/prefabs"
    LUMI_PARTICLE_SOURCE_DIR="${CMAKE_SOURCE_DIR}/assets/particles"
    LUMI_SCENE_SOURCE_DIR="${CMAKE_SOURCE_DIR}/assets/scenes"
    LUMI_INPUT_SOURCE_DIR="${CMAKE_SOURCE_DIR}/assets/input")
target_link_libraries(lumi_render PUBLIC lumi_core lumi_assets SDL3::SDL3-static
                                         Vulkan::Headers ImGui
                                  PRIVATE lumi_slang)

add_library(lumi_editor STATIC
    src/editor/component_widgets.cpp
    src/editor/scene_hierarchy.cpp
    src/editor/entity_inspector.cpp
    src/editor/light_editor.cpp
    src/editor/prefab_browser.cpp
    src/editor/scene_editor.cpp
    src/editor/play_mode.cpp
    src/editor/particle_editor.cpp
    src/editor/profiler_panel.cpp
)
target_link_libraries(lumi_editor PUBLIC lumi_sim lumi_render ImGui)

# Heavy, rarely-changing headers compiled once per target instead of once per
# .cpp. Only std/EnTT/SDL here: an engine header in this list would make every
# edit to it rebuild the whole target.
target_precompile_headers(lumi_sim PRIVATE
    <vector> <cstdint> <entt/entity/registry.hpp>)
# vulkan_raii.hpp alone is several seconds per file; precompiled, every
# render file can include it for free.
target_precompile_headers(lumi_render PRIVATE
    <vector> <string> <cstdint> <SDL3/SDL.h> <vulkan/vulkan_raii.hpp>
    <vma/vk_mem_alloc.h>)

add_executable(lumi
    src/main.cpp
    src/app/app.cpp
    src/app/app_options.cpp
    src/app/demo_level.cpp
)

target_link_libraries(lumi PRIVATE lumi_sim lumi_render lumi_editor)

# -----------------------------------------------------------------------------
# Tests. lumi_tests links only the GPU-free layers, so it runs headless in well
# under a second: `ctest --test-dir build`. See tests/ and CLAUDE.md.
# -----------------------------------------------------------------------------
FetchContent_Declare(
    doctest
    GIT_REPOSITORY https://github.com/doctest/doctest
    GIT_TAG v2.4.12
    GIT_SHALLOW TRUE
    SOURCE_SUBDIR do-not-add-subdirectory
)
FetchContent_MakeAvailable(doctest)

enable_testing()

add_executable(lumi_tests
    tests/test_main.cpp
    tests/test_systems.cpp
    tests/test_extract.cpp
    tests/test_allocations.cpp
    tests/test_math.cpp
    tests/test_shared_layout.cpp
    tests/test_palette.cpp
    tests/test_prefab.cpp
    tests/test_prefab_io.cpp
    tests/test_world_snapshot.cpp
    tests/test_scene_io.cpp
    tests/test_shadow_cascades.cpp
    tests/test_particles.cpp
    tests/test_smoke.cpp
    tests/test_gpu_core.cpp
    tests/test_input.cpp
    tests/test_key_repeat.cpp
    tests/test_log.cpp
)
target_include_directories(lumi_tests PRIVATE ${doctest_SOURCE_DIR}/doctest tests)
# Include the real <tuple>/<string> instead of doctest forward-declaring std
# types, which newer MSVC rejects (warning C5285).
target_compile_definitions(lumi_tests PRIVATE DOCTEST_CONFIG_USE_STD_HEADERS
    # The shipped prefab, particle effect and scene files, which tests load
    # so they cannot go stale.
    LUMI_PREFAB_SOURCE_DIR="${CMAKE_SOURCE_DIR}/assets/prefabs"
    LUMI_PARTICLE_SOURCE_DIR="${CMAKE_SOURCE_DIR}/assets/particles"
    LUMI_SCENE_SOURCE_DIR="${CMAKE_SOURCE_DIR}/assets/scenes"
    LUMI_INPUT_SOURCE_DIR="${CMAKE_SOURCE_DIR}/assets/input")
target_link_libraries(lumi_tests PRIVATE lumi_sim lumi_assets)
add_test(NAME lumi_tests COMMAND lumi_tests)

find_package(Python3 COMPONENTS Interpreter)
if(Python3_Interpreter_FOUND)
    add_test(NAME layer_check
             COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/scripts/check_layers.py
             WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
endif()

# Models/textures are loaded relative to the executable (platform get_base_path),
# so the art tree is staged next to it rather than being read out of the source dir.
add_custom_command(TARGET lumi POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        "${CMAKE_SOURCE_DIR}/art"
        "$<TARGET_FILE_DIR:lumi>/art"
    COMMENT "Staging art/ next to lumi.exe"
    VERBATIM
)

# Shader source is compiled at runtime from assets/shaders, so the .hlsl files
# are staged where get_shader_dir() (platform/platform.hpp) looks for them.
# Their compiled SPIR-V is cached in shader_cache/ next to the executable
# (get_shader_cache_dir), outside the source tree. The staged folder is cleared
# first so a moved or deleted shader does not linger there; the shared headers
# are staged into it again further down.
add_custom_command(TARGET lumi POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E rm -rf "$<TARGET_FILE_DIR:lumi>/shaders"
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        "${CMAKE_SOURCE_DIR}/assets/shaders"
        "$<TARGET_FILE_DIR:lumi>/shaders"
    COMMENT "Staging assets/shaders next to lumi.exe"
    VERBATIM
)

# Prefab files, for builds that cannot see the source tree; see get_prefab_dir.
add_custom_command(TARGET lumi POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        "${CMAKE_SOURCE_DIR}/assets/prefabs"
        "$<TARGET_FILE_DIR:lumi>/prefabs"
    COMMENT "Staging assets/prefabs next to lumi.exe"
    VERBATIM
)

# Scene files, likewise; see get_scene_dir.
add_custom_command(TARGET lumi POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        "${CMAKE_SOURCE_DIR}/assets/scenes"
        "$<TARGET_FILE_DIR:lumi>/scenes"
    COMMENT "Staging assets/scenes next to lumi.exe"
    VERBATIM
)

# Particle effect files, likewise; see get_particle_dir.
add_custom_command(TARGET lumi POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        "${CMAKE_SOURCE_DIR}/assets/particles"
        "$<TARGET_FILE_DIR:lumi>/particles"
    COMMENT "Staging assets/particles next to lumi.exe"
    VERBATIM
)

# Input bindings, likewise; see get_input_dir.
add_custom_command(TARGET lumi POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        "${CMAKE_SOURCE_DIR}/assets/input"
        "$<TARGET_FILE_DIR:lumi>/input"
    COMMENT "Staging assets/input next to lumi.exe"
    VERBATIM
)

# Those shaders #include the shared CPU/GPU headers (src/shared), so they are
# staged where get_shader_include_dir() looks for them and handed to the HLSL
# compiler as its include directory.
add_custom_command(TARGET lumi POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        "${CMAKE_SOURCE_DIR}/src/shared"
        "$<TARGET_FILE_DIR:lumi>/shaders/include"
    COMMENT "Staging shared CPU/GPU shader headers next to lumi.exe"
    VERBATIM
)

if(WIN32)
    # The shader compiler is the Vulkan SDK's Slang, loaded at runtime from
    # the DLLs next to the executable (Ninja does not copy imported DLLs the
    # way MSBuild does).
    add_custom_command(TARGET lumi POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            ${LUMI_SLANG_RUNTIME_DLLS}
            "$<TARGET_FILE_DIR:lumi>"
        COMMENT "Copying the Vulkan SDK's Slang DLLs next to lumi.exe"
        VERBATIM
    )
endif()
