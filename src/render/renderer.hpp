#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "assets/assets.hpp"
#include "core/math.hpp"
#include "core/profiler.hpp"
#include "core/shadow_cascades.hpp"
#include "input/action_tracker.hpp"
#include "render/camera.hpp"
#include "render/frame_state.hpp"
#include "render/gbuffer.hpp"
#include "render/gpu_resource.hpp"
#include "render/imgui_overlay.hpp"
#include "render/particle_settings.hpp"
#include "render/particle_system.hpp"
#include "render/render_list.hpp"
#include "render/render_resources.hpp"
#include "render/shadow_map.hpp"
#include "render/shadow_settings.hpp"
#include "render/smoke_settings.hpp"
#include "render/smoke_system.hpp"
#include "render/tonemap_settings.hpp"
#include "render/vulkan_backend.hpp"
#include "shared/composite_constants.h"
#include "shared/pixel_art.h"
#include "shared/post_constants.h"
#include "shared/smoke_constants.h"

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
    vk_texture* texture = nullptr;
    uint32_t    first   = 0;
    uint32_t    count   = 0;
};

// One draw the shadow pass may repeat: the frame's indirect command for it,
// its world-space box, and where that box lands as the sun sees it, which is
// what decides the cascades it is drawn into.
struct shadow_caster {
    gpu_indexed_indirect_command command{};
    bounds3                      bounds{};
    light_footprint              footprint{};
};

// Draws a render_list: the sun's cascaded shadow map, geometry into the
// G-buffer, a full-screen composite pass that lights it (and draws the sky)
// into an HDR scene target, and a post pass that tonemaps that into the
// swapchain. Owns every GPU object that drawing needs except the uploaded
// assets (render_resources).
//
// The renderer never sees the simulation. Everything it draws arrives as pure
// data, so it can be pointed at any scene that produces a render_list.
//
// RAII: create() builds it, members release everything. Rule of zero. The
// vulkan_backend and imgui_overlay it works with are passed into each call, never
// stored, so the renderer can be moved freely.
class renderer {
   public:
    // Creates the G-buffer and shadow atlas, compiles every pipeline's shaders,
    // builds their pipelines, and creates the draw-id and per-frame GPU
    // buffers sized by `config`. Returns empty on failure: a shader that does
    // not compile at startup has no previous pipeline to fall back on.
    [[nodiscard]] static std::optional<renderer> create(
        vulkan_backend& backend, const frame_config& config);

    // Recompiles the shaders whose source files changed since they were last
    // compiled, and swaps in the rebuilt pipelines. Shaders that fail to
    // compile keep the pipeline already in place, so a typo mid-edit shows up
    // in the log rather than as a black screen. Returns true if any pipeline
    // was replaced.
    bool reload_shaders(vulkan_backend& backend);

    // Starts a frame: begins the ImGui frame, draws the renderer's own debug
    // windows, and places this frame's camera - either the fixed-angle
    // orthographic camera framed by `focus` or the free-fly camera while it
    // is toggled on (see camera::free_mode). delta_seconds is real elapsed
    // time, used only to move the free camera.
    //
    // Split from draw() so the caller can build UI in between - the light
    // editor's gizmos, which need ImGui running and this frame's camera.
    //
    void begin_frame(vulkan_backend& backend, imgui_overlay& overlay,
                     const camera_focus&       focus,
                     const input::app_actions& actions, float delta_seconds);

    // Renders the frame begin_frame() started, from `list`: uploads the
    // boxes, mesh draws, sprites and lights it carries, draws every caster
    // into the sun's shadow cascades, draws the geometry into the G-buffer
    // through the camera placed there, lights it into the HDR scene target,
    // and tonemaps that into the swapchain with the overlay on top.
    //
    // Every pass is a GPU zone (vulkan_backend::begin_gpu_zone) and the CPU
    // side records its own zones into `prof`, which is what the profiler
    // panel shows.
    //
    // With `screenshot_path`, the frame is also written to that PNG without
    // the overlay (see render/screenshot.hpp); this stalls until the GPU
    // finishes. Returns false only when a requested screenshot could not be
    // written.
    bool draw(vulkan_backend& backend, imgui_overlay& overlay,
              render_resources& resources, assets& asset_store,
              const render_list& list, profiler& prof,
              const std::string* screenshot_path = nullptr);

    // The camera placed by the last begin_frame(). Mutable so the app can
    // toggle free_mode.
    [[nodiscard]] camera&       view_camera() { return m_camera; }
    [[nodiscard]] const camera& view_camera() const { return m_camera; }

    // How the post pass tonemaps the scene; see tonemap_settings. Mutable so
    // the app can apply command-line choices.
    [[nodiscard]] tonemap_settings& tonemap() { return m_tonemap; }

    // Sun shadow quality and cost; see shadow_settings. Mutable so the app
    // can apply --cascades and the tools window can tune it.
    [[nodiscard]] shadow_settings& shadows() { return m_shadow_settings; }
    // What the last frame's shadow pass did, for the tools window.
    [[nodiscard]] const shadow_stats& last_shadow_stats() const
    {
        return m_shadow_stats;
    }

    // How the GPU particles run and light the scene; see particle_settings.
    [[nodiscard]] particle_settings& particles() { return m_particle_settings; }
    // What the last frame's particle passes did, for the tools window.
    [[nodiscard]] const particle_stats& last_particle_stats() const
    {
        return m_particles.stats();
    }
    // Kills every particle alive and drops the smoke, as when a level
    // restarts.
    void clear_particles()
    {
        m_particles.clear();
        m_smoke.clear();
    }

    // How the volumetric smoke simulates, lights and looks; see
    // smoke_settings. Mutable so the tools window can tune it.
    [[nodiscard]] smoke_settings& smoke() { return m_smoke_settings; }
    // What the last frame's smoke passes did, for the tools window.
    [[nodiscard]] const smoke_stats& last_smoke_stats() const
    {
        return m_smoke.stats();
    }

    // Whether a screenshot includes the ImGui overlay (--screenshot-ui), to
    // check the tools and the profiler unattended. Off by default: the FPS
    // counter would make every capture differ.
    [[nodiscard]] bool& screenshot_overlay() { return m_screenshot_overlay; }

    // Debug-view and pixel-art settings, edited by the tools window.
    [[nodiscard]] uint32_t&            gbuffer_view() { return m_gbuffer_view; }
    [[nodiscard]] pixel_art_constants& pixel_art() { return m_pixel_art; }

   private:
    renderer(gbuffer&& targets, shadow_map&& shadows, frame_state&& frame,
             particle_system&& particles, smoke_system&& smoke);

    // Calls f(recipe, shaders, pipeline) for every pipeline, in the order
    // they are built. Defined in renderer.cpp, the only place it is used.
    template <typename F>
    void for_each_pipeline(F&& f);

    // Fits this frame's cascades around `scene` for the sun in `environment`
    // and fills `shadow_draws` with each cascade's casters from
    // m_shadow_casters. Leaves m_shadow_stats.cascades.count at 0 - no shadow
    // pass, everything lit - when the sun casts no shadow this frame.
    void build_shadow_draws(const light_environment& environment,
                            const bounds3& scene, bool scene_empty,
                            shadow_draw_list& shadow_draws);

    // Records the shadow pass: one render pass over the atlas, each cascade
    // drawn into its own tile, meshes and boxes first, then sprites.
    void draw_shadows(vulkan_backend& backend, vk_command_buffer* cmd_buf,
                      const render_resources&  resources,
                      const shadow_draw_list&  shadow_draws,
                      const light_environment& environment) const;

    // Records the composite pass's full-screen draw into `pass`, lit with the
    // constants already pushed for this command buffer.
    void draw_composite(vulkan_backend& backend, vk_render_pass* pass) const;

    // The particle draw constants for the list starting at `list_offset` in
    // the particle draw lists (`sorted`: the alpha sort keys instead).
    [[nodiscard]] particle_draw_constants particle_constants(
        const composite_constants& composite, uint32_t light_count, bool sorted,
        uint32_t list_offset) const;

    // How composite and the particle draws see the smoke this frame.
    [[nodiscard]] smoke_volume_constants smoke_volume() const;

    // Binds what the particle and particle G-buffer pipelines' vertex stage
    // reads: the render data, effects, lists, lights and light volume.
    void bind_particle_vertex_inputs(vulkan_backend& backend,
                                     vk_render_pass* pass) const;

    // Records the solid particles into the open geometry pass.
    void draw_solid_particles(vulkan_backend&    backend,
                              vk_command_buffer* cmd_buf, vk_render_pass* pass,
                              const particle_draw_constants& constants) const;

    // Records the additive and alpha particles into the HDR scene target,
    // after composite: alpha back to front first, then additive on top.
    void draw_particles(vulkan_backend& backend, vk_command_buffer* cmd_buf,
                        const composite_constants& composite,
                        uint32_t                   light_count) const;

    // Lays the smoke's march target over the HDR scene target, after
    // composite and before the particles.
    void draw_smoke(vulkan_backend& backend, vk_command_buffer* cmd_buf) const;

    // Records the post pass's full-screen draw into `pass`, with the post and
    // palette constants already pushed for this command buffer.
    void draw_post(vulkan_backend& backend, vk_render_pass* pass) const;

    // Fills m_palette_constants for the selected palette when it changed and
    // returns how many colours to snap to: 0 when snapping is off or the
    // palette is missing.
    uint32_t pack_palette(const assets& asset_store);

    // What the geometry pass writes and the composite pass reads: albedo,
    // emissive, material id, normal and depth, recreated to match the window.
    gbuffer m_gbuffer;
    // The sun's cascaded shadow atlas the shadow pass writes and the
    // composite pass reads; recreated when the resolution setting changes.
    shadow_map m_shadow_map;
    // Buffers rebuilt every frame and the upload arena that stages them; see
    // render/frame_state.hpp.
    frame_state m_frame;
    // Every GPU particle buffer and kernel; see render/particle_system.hpp.
    particle_system m_particles;
    // The volumetric smoke's fields and kernels; see render/smoke_system.hpp.
    smoke_system m_smoke;
    camera       m_camera{};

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
    // see post/post.hlsl.
    gpu_graphics_pipeline m_post_pipeline;
    pipeline_shaders      m_post_shaders;
    // Depth-only passes into the shadow atlas: the frame's own indirect
    // mesh/box draws through a cascade's light matrix (shadow/mesh.hlsl), and the
    // sprites as alpha-tested cut-outs facing the sun (shadow/sprite.hlsl).
    gpu_graphics_pipeline m_shadow_pipeline;
    pipeline_shaders      m_shadow_shaders;
    gpu_graphics_pipeline m_shadow_sprite_pipeline;
    pipeline_shaders      m_shadow_sprite_shaders;
    // Particles (particles/draw.hlsl): additive and premultiplied alpha into the
    // HDR scene target, and solid ones into the G-buffer; and particles as
    // cut-outs in the shadow atlas (shadow/particle.hlsl).
    gpu_graphics_pipeline m_particle_pipeline;
    pipeline_shaders      m_particle_shaders;
    gpu_graphics_pipeline m_particle_gbuffer_pipeline;
    pipeline_shaders      m_particle_gbuffer_shaders;
    gpu_graphics_pipeline m_particle_shadow_pipeline;
    pipeline_shaders      m_particle_shadow_shaders;
    // The smoke's march target over the HDR scene target (smoke/render/resolve.hlsl):
    // scene x transmittance + scattered light, in one blend.
    gpu_graphics_pipeline m_smoke_resolve_pipeline;
    pipeline_shaders      m_smoke_resolve_shaders;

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
    // This frame's mesh and box draws as shadow casters. Reserved to
    // max_draws at create(), one entry per draw, so it never reallocates.
    std::vector<shadow_caster> m_shadow_casters;

    // One of the GBUFFER_VIEW_* values in shared/composite_constants.h,
    // picked from the debug overlay.
    uint32_t m_gbuffer_view       = 0;
    bool     m_screenshot_overlay = false;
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
    tonemap_settings  m_tonemap{};
    shadow_settings   m_shadow_settings{};
    shadow_stats      m_shadow_stats{};
    particle_settings m_particle_settings{};
    smoke_settings    m_smoke_settings{};

    // Last frame's camera and G-buffer size: particle collision reads last
    // frame's G-buffer through what last frame's camera saw.
    float4x4 m_previous_view_projection = float4x4::identity();
    float4   m_previous_view_depth{};
    uint32_t m_previous_width  = 0;
    uint32_t m_previous_height = 0;
    // The snap palette as the post pass reads it, and which assets palette it
    // was packed from, so it is only converted again when that changes.
    palette_constants m_palette_constants{};
    palette_handle    m_packed_palette{};
    // Newest write time across the shared CPU/GPU headers. Every shader can
    // #include them, so a change there makes all stages stale at once.
    int64_t m_shared_header_stamp = 0;
};

}  // namespace lumi
