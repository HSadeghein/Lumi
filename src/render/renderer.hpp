#pragma once

#include <SDL3/SDL.h>

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "assets/assets.hpp"
#include "core/math.hpp"
#include "input/input.hpp"
#include "render/camera.hpp"
#include "render/frame_state.hpp"
#include "render/gbuffer.hpp"
#include "render/gpu_resource.hpp"
#include "render/imgui_overlay.hpp"
#include "render/render_list.hpp"
#include "render/render_resources.hpp"
#include "render/sdl_backend.hpp"
#include "render/tonemap_settings.hpp"
#include "shared/pixel_art.h"
#include "shared/post_constants.h"

namespace lumi {

// One pipeline's compiled shader stages, kept alive between reloads so that
// editing a single .hlsl recompiles only that file and reuses the other stage
// as it is. The stamps are the write times the stages were compiled from, as a
// count of clock ticks; 0 means "never compiled".
struct pipeline_shaders {
    gpu_shader vertex;
    gpu_shader fragment;
    int64_t    vertex_stamp   = 0;
    int64_t    fragment_stamp = 0;
};

// A run of consecutive sprites sharing one texture, drawn as a single
// instanced draw starting at `first` in the frame's sprite buffer.
struct sprite_run {
    SDL_GPUTexture* texture = nullptr;
    uint32_t        first   = 0;
    uint32_t        count   = 0;
};

// Draws a render_list: geometry into the G-buffer, a full-screen composite
// pass that lights it into an HDR scene target, and a post pass that
// tonemaps that into the swapchain. Owns every GPU object
// that drawing needs except the uploaded assets (render_resources).
//
// The renderer never sees the simulation. Everything it draws arrives as pure
// data, so it can be pointed at any scene that produces a render_list.
//
// RAII: create() builds it, members release everything. Rule of zero. The
// sdl_backend and imgui_overlay it works with are passed into each call, never
// stored, so the renderer can be moved freely.
class renderer {
   public:
    // Creates the G-buffer, compiles the mesh, sprite and composite shaders,
    // builds their pipelines, and creates the draw-id and per-frame GPU
    // buffers sized by `config`. Returns empty on failure: a shader that does
    // not compile at startup has no previous pipeline to fall back on.
    [[nodiscard]] static std::optional<renderer> create(
        sdl_backend& backend, const frame_config& config);

    // Recompiles the shaders whose source files changed since they were last
    // compiled, and swaps in the rebuilt pipelines. Shaders that fail to
    // compile keep the pipeline already in place, so a typo mid-edit shows up
    // in the log rather than as a black screen. Returns true if any pipeline
    // was replaced.
    bool reload_shaders(sdl_backend& backend);

    // Starts a frame: begins the ImGui frame, draws the renderer's own debug
    // windows, and places this frame's camera - either the fixed-angle
    // orthographic camera framed by `focus` or the free-fly camera while it
    // is toggled on (see camera::free_mode). delta_seconds is real elapsed
    // time, used only to move the free camera.
    //
    // Split from draw() so the caller can build UI in between - the light
    // editor's gizmos, which need ImGui running and this frame's camera.
    //
    void begin_frame(sdl_backend& backend, imgui_overlay& overlay,
                     const camera_focus& focus, const input_state& input,
                     float delta_seconds);

    // Renders the frame begin_frame() started, from `list`: uploads the
    // boxes, mesh draws, sprites and lights it carries, draws the geometry
    // into the G-buffer through the camera placed there, lights it into the
    // HDR scene target, and tonemaps that into the swapchain with the overlay
    // on top.
    //
    // With `screenshot_path`, the frame is also written to that PNG without
    // the overlay (see render/screenshot.hpp); this stalls until the GPU
    // finishes. Returns false only when a requested screenshot could not be
    // written.
    bool draw(sdl_backend& backend, imgui_overlay& overlay,
              render_resources& resources, assets& asset_store,
              const render_list& list,
              const std::string* screenshot_path = nullptr);

    // The camera placed by the last begin_frame(). Mutable so the app can
    // toggle free_mode.
    [[nodiscard]] camera&       view_camera() { return m_camera; }
    [[nodiscard]] const camera& view_camera() const { return m_camera; }

    // How the post pass tonemaps the scene; see tonemap_settings. Mutable so
    // the app can apply command-line choices.
    [[nodiscard]] tonemap_settings& tonemap() { return m_tonemap; }

    // Debug-view and pixel-art settings, edited by the tools window.
    [[nodiscard]] uint32_t&            gbuffer_view() { return m_gbuffer_view; }
    [[nodiscard]] pixel_art_constants& pixel_art() { return m_pixel_art; }

   private:
    renderer(gbuffer&& targets, frame_state&& frame);

    // Records the composite pass's full-screen draw into `pass`, lit with the
    // constants already pushed for this command buffer.
    void draw_composite(sdl_backend& backend, SDL_GPURenderPass* pass) const;

    // Records the post pass's full-screen draw into `pass`, with the post and
    // palette constants already pushed for this command buffer.
    void draw_post(sdl_backend& backend, SDL_GPURenderPass* pass) const;

    // Fills m_palette_constants for the selected palette when it changed and
    // returns how many colours to snap to: 0 when snapping is off or the
    // palette is missing.
    uint32_t pack_palette(const assets& asset_store);

    // What the geometry pass writes and the composite pass reads: albedo,
    // emissive, material id, normal and depth, recreated to match the window.
    gbuffer m_gbuffer;
    // Buffers rebuilt every frame and the upload arena that stages them; see
    // render/frame_state.hpp.
    frame_state m_frame;
    camera      m_camera{};

    // Sequential draw ids (0..max_draws-1), bound as an instance-rate vertex
    // buffer so the vertex shader can index the object buffer with DrawID.
    // Every draw command's first_instance is its own index, so instance-rate
    // fetch hands each draw its id - SV_InstanceID would not, since on some
    // backends it ignores first_instance. Filled once at init, never changes.
    gpu_buffer m_draw_id_buffer;

    // The one scene pipeline. Loaded meshes and procedural boxes (the unit
    // cube in render_resources, scaled per draw) both go through it, batched
    // into a single indirect multi-draw per frame. Writes the G-buffer.
    gpu_graphics_pipeline m_mesh_pipeline;
    pipeline_shaders      m_mesh_shaders;
    // Camera-facing textured quads, drawn after the meshes. No vertex buffer:
    // each quad is expanded in the vertex shader from the frame's sprite
    // buffer. Alpha-tested rather than blended, so sprites need no sorting.
    gpu_graphics_pipeline m_sprite_pipeline;
    pipeline_shaders      m_sprite_shaders;
    // Full-screen pass that reads the G-buffer, lights it with the frame's
    // lights and writes the HDR scene target, or shows one target on its own
    // per m_gbuffer_view.
    gpu_graphics_pipeline m_composite_pipeline;
    pipeline_shaders      m_composite_shaders;
    // Full-screen pass that tonemaps the scene target into the swapchain;
    // see post.hlsl.
    gpu_graphics_pipeline m_post_pipeline;
    pipeline_shaders      m_post_shaders;

    // Nearest-neighbour, clamped: pixel art stays crisp at any scale and a
    // frame never samples its neighbour on the sheet.
    gpu_sampler m_sprite_sampler;
    // Nearest-neighbour, clamped: the composite pass reads each target texel
    // for texel, never between two.
    gpu_sampler m_gbuffer_sampler;

    // This frame's per-texture sprite draws. Reserved to max_sprites at
    // create(), which is also the most runs a frame can produce, so it never
    // reallocates while drawing.
    std::vector<sprite_run> m_sprite_runs;

    // One of the GBUFFER_VIEW_* values in shared/composite_constants.h,
    // picked from the debug overlay.
    uint32_t m_gbuffer_view = 0;
    // The pixel-art surface style (see shared/pixel_art.h), tuned live from
    // the overlay and pushed to both the geometry and the composite pass.
    pixel_art_constants m_pixel_art{
        .pixel_size    = 2.0f,
        .light_bands   = 4.0f,
        .dither        = 1.0f,
        .texture_noise = 0.06f,
        .edge_strength = 0.18f,
        .depth_stretch = 1.0f,
    };
    tonemap_settings m_tonemap{};
    // The snap palette as the post pass reads it, and which assets palette it
    // was packed from, so it is only converted again when that changes.
    palette_constants m_palette_constants{};
    palette_handle    m_packed_palette{};
    // Newest write time across the shared CPU/GPU headers. Every shader can
    // #include them, so a change there makes all stages stale at once.
    int64_t m_shared_header_stamp = 0;
};

}  // namespace lumi
