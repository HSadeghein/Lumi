#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <vector>

#include <SDL3/SDL.h>

#include "assets/assets.hpp"
#include "core/math.hpp"
#include "render/frame_state.hpp"
#include "render/gpu_resource.hpp"
#include "render/particle_settings.hpp"
#include "render/render_list.hpp"
#include "render/sdl_backend.hpp"
#include "render/smoke_system.hpp"
#include "render/upload_arena.hpp"
#include "shared/particle_constants.h"

namespace lumi {

// What the particle passes need from the frame's camera and from last frame's
// G-buffer, which collision reads. Filled by the renderer.
struct particle_view {
    float4x4 view_projection = float4x4::identity();
    // View depth of world point p is dot(p, xyz) + w.
    float4   view_depth{};
    float4x4 previous_view_projection         = float4x4::identity();
    float4x4 previous_inverse_view_projection = float4x4::identity();
    float4   previous_view_depth{};
    // False on the first frame and after a resize: last frame's G-buffer is
    // then not what the previous matrices saw, so nothing collides.
    bool            previous_valid = false;
    SDL_GPUTexture* depth          = nullptr;
    SDL_GPUTexture* normal         = nullptr;
    SDL_GPUTexture* material       = nullptr;
    // Nearest-neighbour, for reading the G-buffer texel for texel.
    SDL_GPUSampler* point_sampler = nullptr;
    uint32_t        width         = 0;
    uint32_t        height        = 0;
    // Where the light volume centres: the camera's target.
    float3 focus{};
    // Where volume particles splat their smoke and what carries them; see
    // render/smoke_system.hpp.
    smoke_brush_target smoke{};
};

// The GPU particle system: every particle buffer, the compute kernels that
// emit, simulate and sort them, the particle light volume, and the effects
// baked into GPU form. The design is in docs/particles.md.
//
// Particles live only on the GPU. Each frame the CPU uploads the spawn
// batches the simulation queued (a few KB) and the force fields; everything
// else - which slot a particle gets, where it moves, whether it lives, which
// draw list it lands in - happens in compute passes, and the draws are
// indirect, so the CPU never reads a count back.
//
// RAII: owns its buffers, textures, samplers, kernels and its upload arena,
// which stages the particle streams and baked effects - kept apart from
// frame_state's because baked effects are large and rare. Rule of zero.
class particle_system {
   public:
    // Creates every buffer for `config`'s capacities and compiles the
    // kernels. Returns empty when a kernel does not compile: there is no
    // previous one to fall back on.
    [[nodiscard]] static std::optional<particle_system> create(
        sdl_backend& backend, const frame_config& config);

    // Recompiles the kernels whose files changed, or all of them with
    // `force` (a shared header changed). A kernel that fails keeps the one
    // in place. Returns true when any was rebuilt.
    bool reload_shaders(sdl_backend& backend, bool force);

    // Kills every particle: the next frame starts from an empty pool.
    void clear()
    {
        m_initialized = false;
        m_alive_until = -1.0;
        m_smoke_until = -1.0;
    }

    // The CPU half of a frame, before its copy pass: re-bakes the effects
    // (and the texture atlas) when the asset store's version changed, stages
    // this frame's spawn batches and force fields, and decides whether the
    // passes run at all - they do not once every particle is known dead.
    void prepare(sdl_backend& backend, const assets& asset_store,
                 const render_list& list, const particle_settings& settings,
                 const particle_view& view);

    // Records the staged copies into the frame's copy pass. Call once for
    // every prepare().
    void upload(sdl_backend& backend, SDL_GPUCopyPass* pass);

    // Records the compute passes: emit, simulate, light resolve, the scan
    // that builds every list, and the alpha sort. After the copy pass and
    // before the shadow pass, which may draw particle shadows.
    void simulate(sdl_backend& backend, SDL_GPUCommandBuffer* cmd_buf);

    // Whether the passes ran this frame, so the particle draws have
    // something to draw.
    [[nodiscard]] bool active() const { return m_active; }

    // How composite and lit particles read the light volume this frame;
    // origin.w is 0 when it holds no light.
    [[nodiscard]] const particle_light_constants& light_constants() const
    {
        return m_light;
    }
    // The volume's L1 harmonics for red, green and blue (channel 0..2).
    [[nodiscard]] SDL_GPUTexture* light_texture(uint32_t channel) const
    {
        return m_light_textures[channel].get();
    }
    [[nodiscard]] SDL_GPUSampler* linear_sampler() const
    {
        return m_linear_sampler.get();
    }
    [[nodiscard]] SDL_GPUSampler* point_sampler() const
    {
        return m_point_sampler.get();
    }

    // What the draw passes read.
    [[nodiscard]] SDL_GPUTexture* atlas() const { return m_atlas.get(); }
    [[nodiscard]] SDL_GPUBuffer*  render_buffer() const
    {
        return m_render.get();
    }
    [[nodiscard]] SDL_GPUBuffer* effect_buffer() const
    {
        return m_effects.get();
    }
    // Three lists of pool_size() entries: additive, solid, shadow.
    [[nodiscard]] SDL_GPUBuffer* draw_lists() const
    {
        return m_draw_lists.get();
    }
    [[nodiscard]] SDL_GPUBuffer* sort_keys() const { return m_sort_keys.get(); }
    // Indirect draw arguments at PARTICLE_ARGS_DRAW_* (uint offsets).
    [[nodiscard]] SDL_GPUBuffer* args() const { return m_args.get(); }
    [[nodiscard]] uint32_t       pool_size() const { return m_pool; }

    [[nodiscard]] const particle_stats& stats() const { return m_stats; }

    // Seconds the volumetric smoke can still exist: until the last volume
    // particle spawned (or due from a spawned chain) dies and its smoke has
    // faded. Negative once there is none, which turns the smoke passes off.
    [[nodiscard]] float smoke_seconds_left() const
    {
        return static_cast<float>(m_smoke_until - m_clock);
    }

   private:
    explicit particle_system(upload_arena&& uploads)
        : m_uploads(std::move(uploads))
    {}

    static constexpr uint32_t KERNEL_COUNT = 11;

    // One compute pipeline and the write time of the file it came from.
    struct compute_kernel {
        gpu_compute_pipeline pipeline;
        int64_t              stamp = 0;
    };

    // Re-bakes every effect into m_effect_params and m_curve_rows.
    void bake_effects(const assets& asset_store);
    // Re-packs the textures the effects use into the atlas when that set
    // changed. Load and edit time only: it uploads synchronously.
    void rebuild_atlas(sdl_backend& backend, const assets& asset_store);
    void dispatch_sort(sdl_backend& backend, SDL_GPUCommandBuffer* cmd_buf);

    upload_arena m_uploads;

    // ---- Persistent GPU state; see shared/particle_constants.h ----------
    gpu_buffer m_particles;    // gpu_particle[pool]
    gpu_buffer m_render;       // gpu_particle_render[pool]
    gpu_buffer m_flags;        // uint[pool]
    gpu_buffer m_alive_list;   // uint[pool]
    gpu_buffer m_dead_list;    // uint[pool]
    gpu_buffer m_draw_lists;   // uint[3 * pool]
    gpu_buffer m_sort_keys;    // uint2[sort capacity]
    gpu_buffer m_events;       // gpu_particle_event[pool]
    gpu_buffer m_block_sums;   // uint4[2 * pool / PARTICLE_SCAN_BLOCK]
    gpu_buffer m_counters;     // uint[PARTICLE_COUNTER_COUNT]
    gpu_buffer m_args;         // uint[PARTICLE_ARGS_COUNT]
    gpu_buffer m_light_accum;  // uint[2 * cells * PARTICLE_LIGHT_CELL_UINTS]
    gpu_buffer m_effects;      // gpu_effect_params[MAX_PARTICLE_EFFECTS]
    gpu_buffer m_curves;       // float4[curve rows * PARTICLE_CURVE_SAMPLES]
    gpu_buffer m_batches;      // gpu_spawn_batch[max spawns]
    gpu_buffer m_fields;       // gpu_force_field[max fields]

    std::array<gpu_texture, 3> m_light_textures;
    gpu_texture                m_atlas;
    gpu_sampler                m_linear_sampler;
    gpu_sampler                m_point_sampler;

    std::array<compute_kernel, KERNEL_COUNT> m_kernels;

    // ---- Capacities --------------------------------------------------------
    uint32_t m_pool           = 0;
    uint32_t m_sort_capacity  = 0;
    uint32_t m_max_batches    = 0;
    uint32_t m_max_fields     = 0;
    uint32_t m_curve_capacity = 0;  // rows
    uint32_t m_light_dims[3]{};

    // ---- Baked effects (CPU copies, re-baked on change) --------------------
    std::vector<gpu_effect_params> m_effect_params;
    std::vector<float4>            m_curve_rows;
    uint32_t                       m_curve_row_count = 0;
    // Longest an effect's particles and all their sub-emitter descendants
    // can live: how long a spawn keeps the passes running.
    std::vector<float> m_chain_lifetime;
    // How long a spawn of each effect keeps volumetric smoke around: the
    // lives of its volume particles and their descendants plus their smoke's
    // fade. Negative for an effect whose chain has no volume particle.
    std::vector<float> m_chain_smoke;
    uint32_t           m_baked_version = UINT32_MAX;
    bool               m_bake_pending  = false;
    bool               m_any_alpha     = false;
    bool               m_any_light     = false;
    // The textures packed into the atlas, and where: uv min xy, max zw,
    // indexed by texture handle.
    std::vector<uint32_t> m_atlas_textures;
    std::vector<float4>   m_atlas_rects;

    // ---- This frame ---------------------------------------------------------
    particle_view                m_view{};
    particle_frame_constants     m_frame{};
    particle_resolve_constants   m_resolve{};
    particle_light_constants     m_light{};
    upload_span<gpu_spawn_batch> m_batch_span;
    upload_span<gpu_force_field> m_field_span;
    uint32_t                     m_batch_count   = 0;
    uint32_t                     m_field_count   = 0;
    bool                         m_active        = false;
    bool                         m_sort          = false;
    bool                         m_resolve_light = false;
    // Which half of the light accumulator this frame's particles add to.
    uint32_t m_accum_half = 0;
    // The pool has been reset by the init kernel.
    bool m_initialized = false;
    // Simulated seconds since startup, and when the last particle known to
    // exist dies.
    double m_clock       = 0.0;
    double m_alive_until = -1.0;
    // When the last smoke a volume particle made is known to have faded.
    double m_smoke_until = -1.0;

    particle_stats m_stats{};
};

}  // namespace lumi
