cmake_minimum_required(VERSION 3.20)
project(TestSDL LANGUAGES CXX)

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

# SDL_shadercross is vendored as a git submodule (extern/SDL_shadercross) instead of
# FetchContent so its nested submodules (SPIRV-Cross, SPIRV-Tools, DirectXShaderCompiler)
# can be managed with `git submodule update --init --recursive`.
set(SDLSHADERCROSS_VENDORED ON CACHE BOOL "" FORCE)
set(SDLSHADERCROSS_SPIRVCROSS_SHARED OFF CACHE BOOL "" FORCE)
set(SDLSHADERCROSS_DXC ON CACHE BOOL "" FORCE)
# Required for SDL_ShaderCross_CompileSPIRVFromHLSL: the vendored DXC must be built
# with SPIR-V codegen support, or HLSL->SPIRV compilation fails at runtime.
set(ENABLE_SPIRV_CODEGEN ON CACHE BOOL "" FORCE)
add_subdirectory(extern/SDL_shadercross)

add_executable(TestSDL
    src/main.cpp
    src/app/App.cpp
    src/game/Game.cpp
    src/input/Input.cpp
    src/render/Renderer.cpp
    src/render/Camera.cpp
    src/render/RenderResources.cpp
    src/render/SDLBackend.cpp
    src/assets/Assets.cpp
    src/assets/TextureData.cpp
    src/assets/ShaderData.cpp
    src/assets/BufferData.cpp
    src/assets/stb_impl.cpp
)

target_include_directories(TestSDL PRIVATE src ${stb_SOURCE_DIR})

target_link_libraries(TestSDL PRIVATE SDL3::SDL3-static SDL3_shadercross::SDL3_shadercross)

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
