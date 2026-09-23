#pragma once

#include <memory>

#include "assets/assets.hpp"
#include "input/input.hpp"
#include "render/render_list.hpp"
#include "render/render_resources.hpp"
#include "render/renderer.hpp"
#include "render/sdl_backend.hpp"
#include "sim/world.hpp"

struct app_state {
    lumi::sdl_backend backend;
    bool              running       = true;
    int               window_width  = 1200;
    int               window_height = 800;

    lumi::input_state input{};

    // The simulation: the entities in the level plus its horizontal bounds.
    // Stepped by lumi::simulate at a fixed rate; the renderer never sees it.
    lumi::world world{};

    // This frame's draw data, rebuilt from `world` by lumi::extract_render_list
    // after the step loop and before the draw. The only thing the renderer
    // reads, which is what keeps the two halves independent.
    lumi::render_list render_list{};

    lumi::assets assets;
    // Constructed after the GPU device is created; reset before SDL_DestroyGPUDevice.
    std::unique_ptr<lumi::render_resources> resources;
    // GPU pipelines and per-frame buffers; created via lumi::renderer_init.
    lumi::gpu_render_state render_state{};
};

bool app_init(app_state& app);
void app_run(app_state& app);
void app_shutdown(app_state& app);
