#pragma once

#include <SDL3/SDL.h>

#include <cstdint>
#include <optional>

#include "assets/assets.hpp"
#include "render/camera.hpp"
#include "render/particle_settings.hpp"
#include "render/shadow_settings.hpp"
#include "render/smoke_settings.hpp"
#include "render/tonemap_settings.hpp"
#include "render/vulkan_backend.hpp"
#include "shared/pixel_art.h"

namespace lumi {

// Dear ImGui wrapping layer, in the same spirit as render_resources.hpp/
// gpu_upload.hpp (see the note at the top of vulkan_backend.hpp): this file
// is allowed to call ImGui:: and SDL_* directly so renderer.cpp and app.cpp
// don't have to.
//
// RAII: create() makes the ImGui context and starts its SDL3 and Vulkan
// backends; the destructor shuts them down. ImGui's context is global, so at
// most one overlay may exist at a time. Like vulkan_backend it owns global
// state rather than a handle, so it writes its own destructor and moves.
class imgui_overlay {
   public:
    [[nodiscard]] static std::optional<imgui_overlay> create(
        vulkan_backend& backend);

    imgui_overlay(const imgui_overlay&)            = delete;
    imgui_overlay& operator=(const imgui_overlay&) = delete;
    imgui_overlay(imgui_overlay&& other) noexcept;
    imgui_overlay& operator=(imgui_overlay&& other) noexcept;
    ~imgui_overlay();

    // Forward every SDL event here too, alongside input_collect_event
    // (platform/sdl_input.hpp).
    void process_event(const SDL_Event& event);

    // Once per frame, before building any UI.
    void new_frame();

    // Whether a text field had keyboard focus last frame, so typed keys are
    // meant for it and not for the game.
    [[nodiscard]] bool wants_text_input() const;

    // The one "Tools" window that holds every in-game panel as a tab. Hidden
    // until F1 is pressed; F1 (or its close button) hides it again. Usage:
    //   if (begin_tools()) {
    //       if (begin_tab("View")) { ...; end_tab(); }
    //       end_tools();
    //   }
    // begin_tools returns false while hidden, and then nothing may be drawn.
    [[nodiscard]] bool begin_tools();
    void               end_tools();
    [[nodiscard]] bool begin_tab(const char* name);
    void               end_tab();

    // Whether the tools window is open, so in-scene gizmos can follow it.
    [[nodiscard]] bool tools_visible() const { return m_tools_visible; }

    // Opens the tools window on the tab named `name` (a string literal, as
    // passed to begin_tab) from the next frame.
    void show_tab(const char* name)
    {
        m_tools_visible = true;
        m_pending_tab   = name;
    }

    // The panels below draw plain widgets: call them between begin_tab and
    // end_tab. Each one updates its argument in place.

    // Dropdown that picks what the composite pass shows: the final image, or
    // one G-buffer target on its own. `view` holds a GBUFFER_VIEW_* value.
    void draw_gbuffer_view(uint32_t& view);

    // Sliders for the pixel-art surface style.
    void draw_pixel_art(pixel_art_constants& style);

    // Operator, AgX look, exposure, and the palette snap with its palette
    // (from `asset_store`) and dither.
    void draw_tonemap(tonemap_settings& settings, const assets& asset_store);

    // Cascade count, resolution, filtering and bias for the sun's shadows,
    // plus what the last frame's shadow pass did (`stats`).
    void draw_shadows(shadow_settings& settings, const shadow_stats& stats);

    // GPU particle quality and cost: collision, the light volume and its
    // resolution and reach, and the alpha sort.
    void draw_particles(particle_settings& settings);
    // The volumetric smoke's simulation, medium, lighting and look, and
    // what it did last frame.
    void draw_smoke(smoke_settings& settings, const smoke_stats& stats);

    // The free camera's input-capture checkbox.
    void draw_camera(camera& cam);

    // Ends this frame's UI: after all of it has been built, before render().
    // Also needed on frames that show nothing (hidden runs), so ImGui's
    // frame keeps advancing.
    void prepare();

    // Records ImGui's draws into `render_pass` (a pass on the swapchain
    // image). Call last, so the overlay ends up on top of the scene.
    void render(vk_render_pass* render_pass);

   private:
    imgui_overlay() = default;
    void release();

    // Which ImGui pieces this instance started and must shut down. All false
    // once moved from.
    bool m_owns_context     = false;
    bool m_owns_sdl_backend = false;
    bool m_owns_gpu_backend = false;
    // The backend's device state, which outlives the overlay (app declares
    // the backend first); a raw handle, as gpu_resource keeps one.
    gpu_device* m_device = nullptr;
    // Starts hidden; survives moves.
    bool m_tools_visible = false;
    // The tab show_tab asked for, selected the next time begin_tab draws it.
    const char* m_pending_tab = nullptr;
};

}  // namespace lumi
