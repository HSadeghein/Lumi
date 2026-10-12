#pragma once

#include <array>
#include <cstdint>
#include <optional>

#include <SDL3/SDL.h>

#include "core/math.hpp"
#include "core/smoke_domain.hpp"
#include "render/frame_state.hpp"
#include "render/gpu_resource.hpp"
#include "render/render_list.hpp"
#include "render/smoke_settings.hpp"
#include "render/upload_arena.hpp"
#include "render/vulkan_backend.hpp"
#include "shared/particle_constants.h"
#include "shared/shadow_constants.h"
#include "shared/smoke_constants.h"

namespace lumi {

// Where volume particles (blend = volume) splat this frame and what carries
// them: handed from smoke_system::place to particle_system::prepare. The
// accumulator and the flow texture are owned by the smoke system; the
// particle kernel only adds to the one and samples the other.
struct smoke_brush_target {
    vk_buffer*  brush   = nullptr;
    vk_texture* flow    = nullptr;
    vk_sampler* sampler = nullptr;
    // Smoke is on: brushes splat (when one can exist; the particle system
    // knows that).
    bool enabled = false;
    // xyz = the brush grid's min corner, w = brush cell size.
    float4 brush_origin{};
    // xyz = brush cells per axis, w = the accumulator half (cell offset).
    uint4 brush_dims{};
    // Last step's velocity field: xyz = its domain's min corner, w = 1 when
    // it holds one; and 1 / its extent.
    float4 flow_origin{};
    float4 flow_inv_extent{};
};

// What the smoke passes need from the frame. Filled by the renderer; every
// colour linear.
struct smoke_view {
    // Where the game camera looks: the domain centres on it. The game
    // camera's, never the free camera's, so flying around keeps the smoke.
    float3   focus{};
    float4x4 inverse_view_projection = float4x4::identity();
    // The full-resolution target's size and the art pixel, for the march.
    uint32_t width      = 0;
    uint32_t height     = 0;
    float    pixel_size = 2.0f;
    // One of the GBUFFER_VIEW_* values.
    uint32_t view = 0;
    // The sun (direction towards it, colour x intensity, 0 when off) and the
    // hemisphere ambient.
    float3 sun_to_light{0.0f, 1.0f, 0.0f};
    float3 sun_color{};
    float3 ambient_sky{};
    float3 ambient_ground{};
};

// What the light kernels read from elsewhere in the frame: the sun's shadow
// atlas, the frame's lights and the particle light volume.
struct smoke_light_inputs {
    vk_texture*                     shadow_atlas   = nullptr;
    vk_sampler*                     shadow_sampler = nullptr;
    const shadow_constants*         shadow         = nullptr;
    vk_buffer*                      lights         = nullptr;
    uint32_t                        light_count    = 0;
    std::array<vk_texture*, 3>      particle_light{};
    vk_sampler*                     particle_sampler = nullptr;
    const particle_light_constants* particle_volume  = nullptr;
};

// The volumetric smoke (docs/volumetric_smoke.md): a camera-anchored 3D
// grid of density, heat, soot and velocity, simulated as an incompressible
// fluid around the scene's obstacles, lit per cell (sun and sky
// transmittance, local light and its bounces) and raymarched over the scene
// after composite.
//
// Like the particles, the smoke lives only on the GPU. The CPU uploads the
// obstacles, impulses and carves the simulation extracted (a few KB) and
// decides whether the passes run at all: smoke exists only while volume
// particles can be alive or their smoke has not yet faded, which the
// particle system knows from its spawns.
//
// RAII: owns its textures, buffers, samplers, kernels and upload arena. Rule
// of zero.
class smoke_system {
   public:
    // Creates every field for `config`'s cell counts and a view
    // `view_width` world units wide (see fit_view), and compiles the
    // kernels. Returns empty when a kernel does not compile or the device
    // cannot hold a field.
    [[nodiscard]] static std::optional<smoke_system> create(
        vulkan_backend& backend, const frame_config& config, float view_width);

    // Makes the grid wide enough for a view `view_width` world units wide
    // plus the margin, at `settings`' cell size: rebuilds the fields (and
    // starts the smoke over) only when the cell count across changes - a
    // window resize or a new cell size. Call before place(). False, after
    // logging, when the new fields could not be made: the old grid stays.
    bool fit_view(vulkan_backend& backend, const smoke_settings& settings,
                  float view_width);

    // Recompiles the kernels whose files changed, or all of them with
    // `force`. A kernel that fails keeps the one in place.
    bool reload_shaders(vulkan_backend& backend, bool force);

    // Drops all smoke: the next frame it is needed starts from empty air.
    void clear() { m_initialized = false; }

    // Places this frame's domain around `focus` and says where volume
    // particles splat. Call first, before particle_system::prepare.
    [[nodiscard]] smoke_brush_target place(const smoke_settings& settings,
                                           const float3&         focus);

    // The CPU half of the frame, before its copy pass: stages the obstacles,
    // impulses, carves and force fields in `list` and decides whether the
    // passes run - they do while `seconds_left` (from the particle system)
    // is not negative. Resizes the march target to `view` when needed.
    void prepare(vulkan_backend& backend, const render_list& list,
                 const smoke_settings& settings, float seconds_left,
                 const smoke_view& view);

    // Records the staged copies into the frame's copy pass.
    void upload(vulkan_backend& backend, vk_copy_pass* pass);

    // Before the particle passes: empties every field when the smoke starts
    // (again), so this frame's brushes land in a clear accumulator.
    void begin(vulkan_backend& backend, vk_command_buffer* cmd_buf);

    // After the particle passes, before the shadow pass: one simulation
    // step - obstacles, forces, advection, the pressure solve, the medium.
    void simulate(vulkan_backend& backend, vk_command_buffer* cmd_buf);

    // After the shadow pass: the light caches the march and composite read.
    void light(vulkan_backend& backend, vk_command_buffer* cmd_buf,
               const smoke_light_inputs& inputs);

    // After composite: marches the smoke into the march target. The renderer
    // then lays it over the scene with its resolve pipeline.
    void march(vulkan_backend& backend, vk_command_buffer* cmd_buf,
               vk_texture* scene_depth, vk_sampler* point_sampler);

    // Whether the passes ran this frame: there is smoke to draw and to read.
    [[nodiscard]] bool active() const { return m_active; }

    // How composite and the particle draws find the smoke (the renderer packs
    // these into smoke_volume_constants): xyz = domain min corner, w = 1 when
    // active; xyz = 1 / domain extent.
    [[nodiscard]] float4 volume_origin() const;
    [[nodiscard]] float4 volume_inv_extent() const;
    // Extinction per world unit at density 1, as drawn.
    [[nodiscard]] float extinction() const { return m_extinction; }

    // The current medium and light environment, and the linear clamp
    // sampler to read them with.
    [[nodiscard]] vk_texture* medium_texture() const
    {
        return m_medium[m_field].get();
    }
    [[nodiscard]] vk_texture* light_env_texture() const
    {
        return m_light_env.get();
    }
    [[nodiscard]] vk_sampler* linear_sampler() const
    {
        return m_linear_sampler.get();
    }
    [[nodiscard]] vk_sampler* point_sampler() const
    {
        return m_point_sampler.get();
    }

    // The march target and the scene depth it marched to; the resolve
    // reads both. Their size, in texels.
    [[nodiscard]] vk_texture* march_texture() const { return m_march.get(); }
    [[nodiscard]] vk_texture* march_depth_texture() const
    {
        return m_march_depth.get();
    }
    [[nodiscard]] uint32_t march_width() const { return m_march_width; }
    [[nodiscard]] uint32_t march_height() const { return m_march_height; }

    [[nodiscard]] const smoke_stats& stats() const { return m_stats; }

   private:
    explicit smoke_system(upload_arena&& uploads)
        : m_uploads(std::move(uploads))
    {}

    static constexpr uint32_t KERNEL_COUNT = 15;

    // One compute pipeline and the write time of the file it came from.
    struct compute_kernel {
        gpu_compute_pipeline pipeline;
        int64_t              stamp = 0;
    };

    // (Re)creates the march target at width x height; false when it could
    // not, which leaves the march off this frame.
    bool resize_march(vulkan_backend& backend, uint32_t width, uint32_t height);
    // Bakes the detail noise once.
    void bake_noise(vulkan_backend& backend);

    upload_arena m_uploads;

    // ---- Fields; see shared/smoke_constants.h --------------------------
    // All but the noise are sized by the grid and remade by fit_view.
    // Ping-ponged each step; m_field says which holds the latest.
    std::array<gpu_texture, 2> m_velocity;  // RGBA16F: xyz, w expansion
    std::array<gpu_texture, 2> m_medium;  // RGBA16F: density, heat, soot, decay
    std::array<gpu_texture, 2> m_pressure;    // R32F
    gpu_texture                m_divergence;  // R32F
    gpu_texture                m_curl;        // RGBA16F: curl, |curl|
    gpu_texture m_light_env;              // RGBA16F: sun, sky, ground, shadow
    gpu_texture m_bounce_source;          // RGBA16F, half grid
    std::array<gpu_texture, 2> m_bounce;  // RGBA16F, half grid
    gpu_texture                m_occupancy;    // R16F, one per brick
    gpu_texture                m_noise;        // RGBA8, 64^3, tiling
    gpu_texture                m_march;        // RGBA16F, march target
    gpu_texture                m_march_depth;  // R32F, march target

    gpu_buffer m_obstacle_cells;  // uint per cell
    gpu_buffer m_obstacles;       // gpu_smoke_obstacle[SMOKE_MAX_OBSTACLES]
    gpu_buffer m_impulses;        // gpu_smoke_impulse[max impulses]
    gpu_buffer m_carves;          // gpu_smoke_carve[max carves]
    gpu_buffer m_fields;          // gpu_force_field[max fields]
    gpu_buffer m_brush;           // uint[2 * half cells * SMOKE_BRUSH_UINTS]

    gpu_sampler m_linear_sampler;  // clamped
    gpu_sampler m_point_sampler;   // clamped
    gpu_sampler m_wrap_sampler;    // linear, wrapping: the detail noise

    std::array<compute_kernel, KERNEL_COUNT> m_kernels;

    // ---- Capacities ------------------------------------------------------
    // m_dims[0] follows the view (fit_view); y and z are fixed.
    uint32_t m_dims[3]{};
    uint32_t m_half_dims[3]{};
    float    m_margin_x     = 0.0f;
    uint32_t m_max_cells_x  = 0;
    uint32_t m_max_impulses = 0;
    uint32_t m_max_carves   = 0;
    uint32_t m_max_fields   = 0;

    // ---- This frame -------------------------------------------------------
    smoke_domain                    m_domain{};
    smoke_domain                    m_previous_domain{};
    smoke_settings                  m_settings{};
    smoke_view                      m_view{};
    upload_span<gpu_smoke_obstacle> m_obstacle_span;
    upload_span<gpu_smoke_impulse>  m_impulse_span;
    upload_span<gpu_smoke_carve>    m_carve_span;
    upload_span<gpu_force_field>    m_field_span;
    uint32_t                        m_obstacle_count = 0;
    uint32_t                        m_impulse_count  = 0;
    uint32_t                        m_carve_count    = 0;
    uint32_t                        m_field_count    = 0;
    float                           m_dt             = 0.0f;
    float                           m_time           = 0.0f;
    float                           m_extinction     = 0.0f;
    uint32_t                        m_march_width    = 0;
    uint32_t                        m_march_height   = 0;
    bool                            m_active         = false;
    // Which of each ping-ponged pair holds the latest field, and which
    // half of the brush accumulator this frame's brushes add to.
    uint32_t m_field       = 0;
    uint32_t m_pressure_at = 0;
    uint32_t m_bounce_at   = 0;
    uint32_t m_brush_half  = 0;
    // The fields hold this frame's predecessor; false until begin() has
    // cleared them, and again once the smoke stops.
    bool m_initialized = false;
    bool m_noise_baked = false;

    smoke_stats m_stats{};
};

}  // namespace lumi
