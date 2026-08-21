#pragma once

#include <memory>

#include "assets/assets.hpp"
#include "game/game.hpp"
#include "input/input.hpp"
#include "render/render_resources.hpp"
#include "render/renderer.hpp"
#include "render/sdl_backend.hpp"

struct app_state {
    lumi::sdl_backend backend;
    bool              running       = true;
    int               window_width  = 800;
    int               window_height = 600;

    lumi::input_state input{};
    game_state        game{};
    lumi::assets      assets;
    // Constructed after the GPU device is created; reset before SDL_DestroyGPUDevice.
    std::unique_ptr<lumi::render_resources> resources;
    // GPU pipeline/buffers used to draw the game; created via lumi::renderer_init.
    lumi::gpu_render_state render_state{};
};

bool app_init(app_state& app);
void app_run(app_state& app);
void app_shutdown(app_state& app);
