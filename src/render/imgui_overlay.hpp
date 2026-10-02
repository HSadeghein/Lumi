#pragma once

#include <SDL3/SDL.h>

#include <cstdint>
#include <optional>

#include "render/sdl_backend.hpp"
#include "shared/pixel_art.h"

namespace lumi {

// Dear ImGui wrapping layer, in the same spirit as render_resources.hpp/
// gpu_upload.hpp (see the note at the top of sdl_backend.hpp): this file is
// allowed to call ImGui:: and SDL_* directly so renderer.cpp and app.cpp
// don't have to.
//
// RAII: create() makes the ImGui context and starts its SDL3 and SDL_GPU
// backends; the destructor shuts them down. ImGui's context is global, so at
// most one overlay may exist at a time. Like sdl_backend it owns global
// state rather than a handle, so it writes its own destructor and moves.
class imgui_overlay {
   public:
    [[nodiscard]] static std::optional<imgui_overlay> create(
        sdl_backend& backend);

    imgui_overlay(const imgui_overlay&)            = delete;
    imgui_overlay& operator=(const imgui_overlay&) = delete;
    imgui_overlay(imgui_overlay&& other) noexcept;
    imgui_overlay& operator=(imgui_overlay&& other) noexcept;
    ~imgui_overlay();

    // Forward every SDL event here too, alongside input_handle_event
    // (platform/sdl_input.hpp).
    void process_event(const SDL_Event& event);

    // Once per frame, before building any UI.
    void new_frame();

    // Small always-on-top, undecorated text window in the corner, showing
    // ImGui's own smoothed frame rate.
    void draw_fps();

    // Small window under the FPS counter with a dropdown that picks what the
    // composite pass shows: the final image, or one G-buffer target on its
    // own. `view` holds a GBUFFER_VIEW_* value and is updated in place.
    void draw_gbuffer_view(uint32_t& view);

    // Collapsible "Pixel art" window with sliders for the pixel-art surface
    // style; `style` is updated in place.
    void draw_pixel_art(pixel_art_constants& style);

    // Must run OUTSIDE any render/copy pass (uploads ImGui's vertex/index
    // data), after all of this frame's UI has been built.
    void prepare(SDL_GPUCommandBuffer* cmd_buf);

    // Records ImGui's draws into `render_pass`. Call last, so the overlay
    // ends up on top of the scene.
    void render(SDL_GPUCommandBuffer* cmd_buf, SDL_GPURenderPass* render_pass);

   private:
    imgui_overlay() = default;
    void release();

    // Which ImGui pieces this instance started and must shut down. All false
    // once moved from.
    bool m_owns_context     = false;
    bool m_owns_sdl_backend = false;
    bool m_owns_gpu_backend = false;
};

}  // namespace lumi
