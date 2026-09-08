#pragma once

#include <SDL3/SDL.h>

#include "render/sdl_backend.hpp"

namespace lumi {

// Dear ImGui wrapping layer, in the same spirit as render_resources.hpp/
// gpu_upload.hpp (see the note at the top of sdl_backend.hpp): this file is
// allowed to call ImGui:: and SDL_* directly so renderer.cpp and app.cpp
// don't have to.

[[nodiscard]] bool imgui_overlay_init(sdl_backend& backend);
void               imgui_overlay_shutdown();

// Forward every SDL event here too, alongside input_handle_event.
void imgui_overlay_process_event(const SDL_Event& event);

// Once per frame, before building any UI.
void imgui_overlay_new_frame();

// Small always-on-top, undecorated text window in the corner, showing
// ImGui's own smoothed frame rate — no need to compute FPS ourselves, ImGui
// already tracks it once NewFrame runs every frame.
void imgui_overlay_draw_fps();

// Must run OUTSIDE any render/copy pass (uploads ImGui's vertex/index data)
// — call right after the frame's own copy pass ends, before the render pass
// begins.
void imgui_overlay_prepare(SDL_GPUCommandBuffer* cmd_buf);

// Call inside the render pass, after everything else has drawn, so the
// overlay always draws on top.
void imgui_overlay_render(SDL_GPUCommandBuffer* cmd_buf,
                          SDL_GPURenderPass*    render_pass);

}  // namespace lumi
