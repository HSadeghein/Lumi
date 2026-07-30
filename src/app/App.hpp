#pragma once

#include <SDL3/SDL.h>
#include <memory>

#include "assets/Assets.hpp"
#include "game/Game.hpp"
#include "input/Input.hpp"
#include "render/RenderResources.hpp"
#include "render/Renderer.hpp"

struct AppState {
    SDL_Window*    window       = nullptr;
    SDL_GPUDevice* device       = nullptr;
    bool           running      = true;
    int            windowWidth  = 800;
    int            windowHeight = 600;

    InputState     input{};
    GameState      game{};
    assets::Assets assets;
    // Constructed after the GPU device is created; reset before SDL_DestroyGPUDevice.
    std::unique_ptr<render::RenderResources> resources;
    // GPU pipeline/buffers used to draw the game; created via render::RendererInit.
    render::GpuRenderState renderState{};
};

bool AppInit(AppState& app);
void AppRun(AppState& app);
void AppShutdown(AppState& app);
