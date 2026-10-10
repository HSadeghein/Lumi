#include "render/particle_system.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <initializer_list>

#include "platform/platform.hpp"
#include "render/gpu_upload.hpp"
#include "shared/color_space.h"

// lumi's particle enums are what the CPU speaks, the PARTICLE_* constants
// what the kernels switch on; an effect is baked by casting one to the other.
static_assert(static_cast<uint32_t>(lumi::particle_shape::rect_edge) ==
                      PARTICLE_SHAPE_RECT_EDGE &&
                  static_cast<uint32_t>(lumi::particle_shape::cone) ==
                      PARTICLE_SHAPE_CONE &&
                  lumi::PARTICLE_SHAPE_COUNT == 8,
              "a particle shape was added: mirror it in "
              "shared/particle_constants.h and particle_spawn_shape");
static_assert(static_cast<uint32_t>(lumi::particle_blend::solid) ==
                  PARTICLE_BLEND_SOLID &&
              static_cast<uint32_t>(lumi::particle_blend::volume) ==
                  PARTICLE_BLEND_VOLUME &&
              lumi::PARTICLE_BLEND_COUNT == 4);
static_assert(static_cast<uint32_t>(lumi::particle_orient::fixed_axis) ==
                  PARTICLE_ORIENT_FIXED_AXIS &&
              lumi::PARTICLE_ORIENT_COUNT == 4);
static_assert(static_cast<uint32_t>(lumi::particle_sprite_shape::spark) ==
                  PARTICLE_SPRITE_SPARK &&
              lumi::PARTICLE_SPRITE_SHAPE_COUNT == 5);
static_assert(static_cast<uint32_t>(lumi::particle_collision::stick) ==
                  PARTICLE_COLLISION_STICK &&
              lumi::PARTICLE_COLLISION_COUNT == 4);
static_assert(static_cast<uint32_t>(lumi::force_field_type::kill) ==
                  FORCE_FIELD_KILL &&
              lumi::FORCE_FIELD_TYPE_COUNT == 4);
static_assert(lumi::MAX_PARTICLE_EFFECTS < PARTICLE_NO_EFFECT,
              "effect indices share 16 bits with the particle state flags");

namespace lumi {

namespace {

// One file per kernel, so each has its own gap-free binding set (see the
// compute notes in shared/shader_shared.h). Indexed by kernel_id.
enum class kernel_id : uint32_t {
    init,
    kickoff,
    emit,
    emit_events,
    simulate,
    light_resolve,
    scan_reduce,
    scan_blocks,
    scan_scatter,
    sort_local,
    sort_global,
};
constexpr uint32_t    KERNEL_ID_COUNT               = 11;
constexpr const char* KERNEL_FILES[KERNEL_ID_COUNT] = {
    "particle_init.hlsl",         "particle_kickoff.hlsl",
    "particle_emit.hlsl",         "particle_emit_events.hlsl",
    "particle_simulate.hlsl",     "particle_light_resolve.hlsl",
    "particle_scan_reduce.hlsl",  "particle_scan_blocks.hlsl",
    "particle_scan_scatter.hlsl", "particle_sort_local.hlsl",
    "particle_sort_global.hlsl",
};
constexpr const char* KERNEL_ENTRY_POINT = "main";

// Baked curve rows, all effects together; row 0 is the constant 1.
constexpr uint32_t CURVE_ROWS = 1024;
// Side of the particle texture atlas, in texels.
constexpr uint32_t ATLAS_SIZE = 2048;
// The scan's block pass covers 256 threads x 4 blocks of 1024 slots.
constexpr uint32_t MAX_POOL = 1u << 20;
// Seconds the passes keep running past the last particle's expected death,
// so the frame it dies in still runs its sub-emitter events.
constexpr double ALIVE_MARGIN_SECONDS = 0.25;
// Bytes between two indirect argument records, as uint offsets.
constexpr uint32_t ARG_BYTES = sizeof(uint32_t);

constexpr float DEGREES_TO_RADIANS = 3.14159265f / 180.0f;

gpu_buffer make_buffer(sdl_backend& backend, SDL_GPUBufferUsageFlags usage,
                       uint32_t bytes)
{
    SDL_GPUBufferCreateInfo info{};
    info.usage = usage;
    info.size  = std::max(bytes, 16u);
    return {backend.device(), backend.create_buffer(info)};
}

uint32_t groups(uint32_t count, uint32_t threads)
{
    return (count + threads - 1) / threads;
}

uint32_t next_power_of_two(uint32_t value)
{
    uint32_t p = 1;
    while (p < value)
        p <<= 1;
    return p;
}

// Writes baked curve rows, PARTICLE_CURVE_SAMPLES samples each.
struct curve_writer {
    std::vector<float4>& rows;
    uint32_t&            count;
    uint32_t             capacity;
    bool                 full = false;

    // The row holding `curve`, or 0 (the constant 1) when it has no keys or
    // there is no room left. Colours are sRGB keys and are linearized.
    uint32_t add(const particle_curve& curve, bool color)
    {
        if (curve.key_count == 0)
            return 0;
        if (count >= capacity) {
            full = true;
            return 0;
        }
        const uint32_t row = count++;
        for (uint32_t s = 0; s < PARTICLE_CURVE_SAMPLES; ++s) {
            const float t     = static_cast<float>(s) /
                                static_cast<float>(PARTICLE_CURVE_SAMPLES - 1);
            float4      value = sample_particle_curve(curve, t);
            if (color)
                value = srgb_to_linear(value);
            rows[row * PARTICLE_CURVE_SAMPLES + s] = value;
        }
        return row;
    }
};

float4 bake_track(const particle_track& track, curve_writer& rows,
                  float scale = 1.0f)
{
    const uint32_t a = rows.add(track.curve, false);
    const uint32_t b =
        track.random_between_curves ? rows.add(track.curve_b, false) : a;
    return {track.min * scale, track.max * scale, static_cast<float>(a),
            static_cast<float>(b)};
}

float3 unit_or(const float3& v, const float3& fallback)
{
    const float3 n = v.normalized();
    return n.length_squared() > 0.0f ? n : fallback;
}

uint32_t sub_index(const particle_sub_emitter& sub, size_t effect_count)
{
    return sub.effect.valid() && sub.effect.index < effect_count
               ? sub.effect.index
               : PARTICLE_NO_EFFECT;
}

gpu_effect_params bake_effect(const particle_effect& e, curve_writer& rows,
                              const float4& atlas_rect, bool textured,
                              size_t effect_count)
{
    gpu_effect_params p{};
    p.lifetime_speed = {std::max(e.lifetime.x, 0.0f),
                        std::max(e.lifetime.y, 0.0f), e.speed.x, e.speed.y};
    p.shape_size =
        float4::from(e.shape_size, std::clamp(e.shape_thickness, 0.0f, 1.0f));
    p.direction_spread = float4::from(unit_or(e.direction, {0.0f, 1.0f, 0.0f}),
                                      e.spread_degrees * DEGREES_TO_RADIANS);
    p.gravity_inherit  = float4::from(e.gravity, e.inherit_velocity);
    p.noise = {e.noise_frequency, e.noise_scroll,
               static_cast<float>(std::clamp(e.noise_octaves, 1u, 3u)), 0.0f};
    p.collision = {e.restitution, e.friction, e.collision_thickness, 0.0f};
    p.look      = {e.stretch, e.soft_fade, e.flipbook_fps, 0.0f};
    p.orient_axis =
        float4::from(unit_or(e.orient_axis, {0.0f, 0.0f, 1.0f}), 0.0f);
    p.rotation_size_axes = {e.rotation_degrees.x * DEGREES_TO_RADIANS,
                            e.rotation_degrees.y * DEGREES_TO_RADIANS,
                            e.size_axes.x, e.size_axes.y};
    p.atlas_rect         = atlas_rect;

    p.color_min               = srgb_to_linear(e.color.min);
    p.color_max               = srgb_to_linear(e.color.max);
    const uint32_t gradient_a = rows.add(e.color.gradient, true);
    const uint32_t gradient_b = e.color.random_between_gradients
                                    ? rows.add(e.color.gradient_b, true)
                                    : gradient_a;
    p.color_rows              = {static_cast<float>(gradient_a),
                                 static_cast<float>(gradient_b), 0.0f, 0.0f};

    p.size            = bake_track(e.size, rows);
    p.rotation_speed  = bake_track(e.rotation_speed, rows, DEGREES_TO_RADIANS);
    p.emission        = bake_track(e.emission_intensity, rows);
    p.light_intensity = bake_track(e.light_intensity, rows);
    p.light_radius    = bake_track(e.light_radius, rows);
    p.speed_scale     = bake_track(e.speed_scale, rows);
    p.drag            = bake_track(e.drag, rows);
    p.noise_strength  = bake_track(e.noise_strength, rows);

    uint32_t flags = 0;
    if (e.lane_locked)
        flags |= PARTICLE_EFFECT_LANE_LOCKED;
    if (e.lit)
        flags |= PARTICLE_EFFECT_LIT;
    if (e.pixel_snap)
        flags |= PARTICLE_EFFECT_PIXEL_SNAP;
    if (e.casts_shadow)
        flags |= PARTICLE_EFFECT_CASTS_SHADOW;
    if (e.frame_blend)
        flags |= PARTICLE_EFFECT_FRAME_BLEND;
    if (e.flipbook_mode == particle_flipbook_mode::fps)
        flags |= PARTICLE_EFFECT_FLIPBOOK_FPS;
    if (textured)
        flags |= PARTICLE_EFFECT_TEXTURED;
    if (std::max(std::abs(e.light_intensity.min),
                 std::abs(e.light_intensity.max)) > 0.0f)
        flags |= PARTICLE_EFFECT_EMITS_LIGHT;

    p.kind   = {static_cast<uint32_t>(e.shape), static_cast<uint32_t>(e.blend),
                static_cast<uint32_t>(e.orient), flags};
    p.sprite = {static_cast<uint32_t>(e.sprite_shape),
                std::max(e.flipbook_columns, 1u), std::max(e.flipbook_rows, 1u),
                std::max(e.flipbook_frames, 1u)};
    p.physics    = {static_cast<uint32_t>(e.collision), e.force_field_mask, 0u,
                    0u};
    p.sub_effect = {sub_index(e.on_spawn, effect_count),
                    sub_index(e.on_death, effect_count),
                    sub_index(e.on_collision, effect_count), 0u};
    p.sub_count  = {e.on_spawn.count, e.on_death.count, e.on_collision.count,
                    0u};

    p.volume_density   = bake_track(e.volume.density, rows);
    p.volume_heat      = bake_track(e.volume.heat, rows);
    p.volume_expansion = bake_track(e.volume.expansion, rows);
    p.volume_params    = {std::clamp(e.volume.soot, 0.0f, 1.0f),
                          1.0f / std::max(e.volume.half_life, 0.01f),
                          std::clamp(e.volume.transfer, 0.0f, 1.0f),
                          std::clamp(e.volume.follow, 0.0f, 1.0f)};
    return p;
}

// Begins a compute pass with these read-write buffers (and textures before
// them), in register order.
SDL_GPUComputePass* begin_pass(
    sdl_backend& backend, SDL_GPUCommandBuffer* cmd_buf,
    std::initializer_list<SDL_GPUBuffer*>  buffers,
    std::initializer_list<SDL_GPUTexture*> textures = {})
{
    SDL_GPUStorageBufferReadWriteBinding  buffer_bindings[8]{};
    SDL_GPUStorageTextureReadWriteBinding texture_bindings[4]{};
    Uint32                                buffer_count  = 0;
    Uint32                                texture_count = 0;
    for (SDL_GPUBuffer* buffer : buffers)
        buffer_bindings[buffer_count++].buffer = buffer;
    for (SDL_GPUTexture* texture : textures)
        texture_bindings[texture_count++].texture = texture;
    return backend.begin_compute_pass(cmd_buf, texture_bindings, texture_count,
                                      buffer_bindings, buffer_count);
}

void bind_read(sdl_backend& backend, SDL_GPUComputePass* pass,
               std::initializer_list<SDL_GPUBuffer*> buffers)
{
    backend.bind_compute_storage_buffers(pass, 0, std::data(buffers),
                                         static_cast<Uint32>(buffers.size()));
}

}  // namespace

std::optional<particle_system> particle_system::create(
    sdl_backend& backend, const frame_config& config)
{
    const uint32_t pool = std::clamp(
        groups(std::max(config.max_particles, 1u), PARTICLE_SCAN_BLOCK) *
            PARTICLE_SCAN_BLOCK,
        PARTICLE_SCAN_BLOCK, MAX_POOL);
    const uint32_t sort = next_power_of_two(
        std::max(config.particle_sort_capacity, PARTICLE_SORT_BLOCK));
    const uint32_t batches = std::max(config.max_particle_spawns, 1u);
    const uint32_t fields  = std::max(config.max_force_fields, 1u);
    const uint32_t dims[3] = {std::max(config.particle_light_cells_x, 1u),
                              std::max(config.particle_light_cells_y, 1u),
                              std::max(config.particle_light_cells_z, 1u)};
    const uint32_t cells   = dims[0] * dims[1] * dims[2];

    const uint32_t effect_bytes =
        MAX_PARTICLE_EFFECTS * sizeof(gpu_effect_params);
    const uint32_t curve_bytes =
        CURVE_ROWS * PARTICLE_CURVE_SAMPLES * sizeof(float4);
    const uint32_t batch_bytes = batches * sizeof(gpu_spawn_batch);
    const uint32_t field_bytes = fields * sizeof(gpu_force_field);

    std::optional<upload_arena> uploads =
        upload_arena::create(backend, effect_bytes + curve_bytes + batch_bytes +
                                          field_bytes + 4 * UPLOAD_ALIGNMENT);
    if (!uploads)
        return std::nullopt;

    particle_system ps(std::move(*uploads));
    ps.m_pool           = pool;
    ps.m_sort_capacity  = sort;
    ps.m_max_batches    = batches;
    ps.m_max_fields     = fields;
    ps.m_curve_capacity = CURVE_ROWS;
    std::copy(dims, dims + 3, ps.m_light_dims);

    constexpr SDL_GPUBufferUsageFlags RW =
        SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_READ |
        SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_WRITE;
    constexpr SDL_GPUBufferUsageFlags DRAWN =
        RW | SDL_GPU_BUFFERUSAGE_GRAPHICS_STORAGE_READ;
    ps.m_particles = make_buffer(backend, RW, pool * sizeof(gpu_particle));
    ps.m_render =
        make_buffer(backend, DRAWN, pool * sizeof(gpu_particle_render));
    ps.m_flags      = make_buffer(backend, RW, pool * sizeof(uint32_t));
    ps.m_alive_list = make_buffer(backend, RW, pool * sizeof(uint32_t));
    ps.m_dead_list  = make_buffer(backend, RW, pool * sizeof(uint32_t));
    ps.m_draw_lists = make_buffer(backend, DRAWN, 3 * pool * sizeof(uint32_t));
    ps.m_sort_keys  = make_buffer(backend, DRAWN, sort * 2 * sizeof(uint32_t));
    ps.m_events = make_buffer(backend, RW, pool * sizeof(gpu_particle_event));
    ps.m_block_sums = make_buffer(
        backend, RW, 2 * (pool / PARTICLE_SCAN_BLOCK) * sizeof(uint4));
    ps.m_counters =
        make_buffer(backend, RW, PARTICLE_COUNTER_COUNT * sizeof(uint32_t));
    ps.m_args        = make_buffer(backend, RW | SDL_GPU_BUFFERUSAGE_INDIRECT,
                                   PARTICLE_ARGS_COUNT * sizeof(uint32_t));
    ps.m_light_accum = make_buffer(
        backend, RW, 2 * cells * PARTICLE_LIGHT_CELL_UINTS * sizeof(uint32_t));
    ps.m_effects = make_buffer(backend,
                               SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_READ |
                                   SDL_GPU_BUFFERUSAGE_GRAPHICS_STORAGE_READ,
                               effect_bytes);
    ps.m_curves = make_buffer(backend, SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_READ,
                              curve_bytes);
    ps.m_batches = make_buffer(
        backend, SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_READ, batch_bytes);
    ps.m_fields = make_buffer(backend, SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_READ,
                              field_bytes);

    const gpu_buffer* all_buffers[] = {
        &ps.m_particles,  &ps.m_render,     &ps.m_flags,     &ps.m_alive_list,
        &ps.m_dead_list,  &ps.m_draw_lists, &ps.m_sort_keys, &ps.m_events,
        &ps.m_block_sums, &ps.m_counters,   &ps.m_args,      &ps.m_light_accum,
        &ps.m_effects,    &ps.m_curves,     &ps.m_batches,   &ps.m_fields};
    for (const gpu_buffer* buffer : all_buffers) {
        if (!*buffer) {
            SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                         "particles: failed to create buffers: %s",
                         SDL_GetError());
            return std::nullopt;
        }
    }

    // The light volume: three RGBA16F atlases of the z slices side by side,
    // written by the resolve kernel and sampled by composite.
    SDL_GPUTextureCreateInfo light_info{};
    light_info.type   = SDL_GPU_TEXTURETYPE_2D;
    light_info.format = SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;
    light_info.usage  = SDL_GPU_TEXTUREUSAGE_SAMPLER |
                        SDL_GPU_TEXTUREUSAGE_COMPUTE_STORAGE_WRITE;
    light_info.width  = dims[0] * dims[2];
    light_info.height = dims[1];
    light_info.layer_count_or_depth = 1;
    light_info.num_levels           = 1;
    for (gpu_texture& texture : ps.m_light_textures) {
        texture =
            gpu_texture(backend.device(), backend.create_texture(light_info));
        if (!texture) {
            SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                         "particles: failed to create the light volume: %s",
                         SDL_GetError());
            return std::nullopt;
        }
    }

    SDL_GPUSamplerCreateInfo sampler{};
    sampler.min_filter     = SDL_GPU_FILTER_LINEAR;
    sampler.mag_filter     = SDL_GPU_FILTER_LINEAR;
    sampler.mipmap_mode    = SDL_GPU_SAMPLERMIPMAPMODE_NEAREST;
    sampler.address_mode_u = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
    sampler.address_mode_v = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
    sampler.address_mode_w = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
    ps.m_linear_sampler =
        gpu_sampler(backend.device(), backend.create_sampler(sampler));
    sampler.min_filter = SDL_GPU_FILTER_NEAREST;
    sampler.mag_filter = SDL_GPU_FILTER_NEAREST;
    ps.m_point_sampler =
        gpu_sampler(backend.device(), backend.create_sampler(sampler));
    if (!ps.m_linear_sampler || !ps.m_point_sampler) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                     "particles: failed to create samplers: %s",
                     SDL_GetError());
        return std::nullopt;
    }

    ps.m_effect_params.resize(MAX_PARTICLE_EFFECTS);
    ps.m_curve_rows.resize(static_cast<size_t>(CURVE_ROWS) *
                           PARTICLE_CURVE_SAMPLES);
    ps.m_chain_lifetime.resize(MAX_PARTICLE_EFFECTS, 0.0f);
    ps.m_chain_smoke.resize(MAX_PARTICLE_EFFECTS, -1.0f);
    ps.m_atlas_rects.resize(assets::MAX_TEXTURES);

    // Until an effect names a texture, the atlas is one white texel: it is
    // always bound, so it must always exist.
    SDL_GPUTextureCreateInfo atlas_info{};
    atlas_info.type                 = SDL_GPU_TEXTURETYPE_2D;
    atlas_info.format               = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM_SRGB;
    atlas_info.usage                = SDL_GPU_TEXTUREUSAGE_SAMPLER;
    atlas_info.width                = 1;
    atlas_info.height               = 1;
    atlas_info.layer_count_or_depth = 1;
    atlas_info.num_levels           = 1;
    ps.m_atlas =
        gpu_texture(backend.device(), backend.create_texture(atlas_info));
    if (!ps.m_atlas)
        return std::nullopt;
    const uint8_t white[4] = {255, 255, 255, 255};
    upload_to_gpu_texture_rgba8(backend.device(), ps.m_atlas.get(), 1, 1,
                                white);

    ps.reload_shaders(backend, true);
    for (const compute_kernel& kernel : ps.m_kernels)
        if (!kernel.pipeline)
            return std::nullopt;

    SDL_Log("particles: pool %u, sort %u, light volume %ux%ux%u", pool, sort,
            dims[0], dims[1], dims[2]);
    return ps;
}

bool particle_system::reload_shaders(sdl_backend& backend, bool force)
{
    static_assert(KERNEL_ID_COUNT == KERNEL_COUNT);
    bool rebuilt = false;
    for (uint32_t i = 0; i < KERNEL_COUNT; ++i) {
        compute_kernel& kernel = m_kernels[i];
        const int64_t   stamp  = get_shader_write_time(KERNEL_FILES[i]);
        if (kernel.pipeline && !force && stamp == kernel.stamp)
            continue;
        kernel.stamp = stamp;

        SDL_GPUComputePipeline* pipeline =
            backend.compile_compute_pipeline_hlsl_file(KERNEL_FILES[i],
                                                       KERNEL_ENTRY_POINT);
        if (!pipeline) {
            SDL_Log("Shader reload failed for %s; keeping the previous kernel",
                    KERNEL_FILES[i]);
            continue;
        }
        kernel.pipeline = gpu_compute_pipeline(backend.device(), pipeline);
        rebuilt         = true;
    }
    return rebuilt;
}

void particle_system::rebuild_atlas(sdl_backend&  backend,
                                    const assets& asset_store)
{
    std::vector<uint32_t> textures;
    for (size_t i = 0; i < asset_store.particle_effect_count(); ++i) {
        const particle_effect* effect =
            asset_store.get_particle_effect({static_cast<uint32_t>(i)});
        const texture_data* data = asset_store.get_texture(effect->texture);
        if (data && data->is_valid() && data->channels() == 4 &&
            std::find(textures.begin(), textures.end(),
                      effect->texture.index) == textures.end())
            textures.push_back(effect->texture.index);
    }
    std::sort(textures.begin(), textures.end());
    if (textures == m_atlas_textures)
        return;
    m_atlas_textures = textures;
    std::fill(m_atlas_rects.begin(), m_atlas_rects.end(), float4{});
    if (textures.empty())
        return;

    SDL_GPUTextureCreateInfo info{};
    info.type                 = SDL_GPU_TEXTURETYPE_2D;
    info.format               = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM_SRGB;
    info.usage                = SDL_GPU_TEXTUREUSAGE_SAMPLER;
    info.width                = ATLAS_SIZE;
    info.height               = ATLAS_SIZE;
    info.layer_count_or_depth = 1;
    info.num_levels           = 1;
    gpu_texture atlas(backend.device(), backend.create_texture(info));
    if (!atlas) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                     "particles: failed to create the atlas: %s",
                     SDL_GetError());
        m_atlas_textures.clear();
        return;
    }

    // Shelf packing, tallest first, a texel of gap so filtering never reads
    // a neighbour.
    std::vector<uint32_t> order = textures;
    std::sort(order.begin(), order.end(), [&](uint32_t a, uint32_t b) {
        return asset_store.get_texture({a})->height() >
               asset_store.get_texture({b})->height();
    });
    uint32_t x = 0, y = 0, shelf = 0;
    for (const uint32_t index : order) {
        const texture_data& data = *asset_store.get_texture({index});
        const uint32_t      w    = data.width();
        const uint32_t      h    = data.height();
        if (x + w > ATLAS_SIZE) {
            y += shelf + 1;
            x     = 0;
            shelf = 0;
        }
        if (w > ATLAS_SIZE || y + h > ATLAS_SIZE) {
            SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                         "particles: texture %u does not fit the %u atlas; "
                         "its effects draw their shape instead",
                         index, ATLAS_SIZE);
            continue;
        }
        upload_to_gpu_texture_region_rgba8(backend.device(), atlas.get(), x, y,
                                           w, h, data.pixels().data());
        const float inv      = 1.0f / static_cast<float>(ATLAS_SIZE);
        m_atlas_rects[index] = {
            static_cast<float>(x) * inv, static_cast<float>(y) * inv,
            static_cast<float>(x + w) * inv, static_cast<float>(y + h) * inv};
        x += w + 1;
        shelf = std::max(shelf, h);
    }
    m_atlas = std::move(atlas);
}

void particle_system::bake_effects(const assets& asset_store)
{
    const size_t count = std::min<size_t>(asset_store.particle_effect_count(),
                                          MAX_PARTICLE_EFFECTS);
    // Row 0 is the constant 1 every keyless curve points at.
    std::fill_n(m_curve_rows.begin(), PARTICLE_CURVE_SAMPLES,
                float4{1.0f, 1.0f, 1.0f, 1.0f});
    m_curve_row_count = 1;
    curve_writer rows{m_curve_rows, m_curve_row_count, m_curve_capacity};

    m_any_alpha = false;
    m_any_light = false;
    std::vector<float> lifetime(count, 0.0f);
    std::vector<float> smoke(count, -1.0f);
    for (size_t i = 0; i < count; ++i) {
        const particle_effect& effect =
            *asset_store.get_particle_effect({static_cast<uint32_t>(i)});
        const bool textured = effect.texture.valid() &&
                              effect.texture.index < m_atlas_rects.size() &&
                              m_atlas_rects[effect.texture.index].z > 0.0f;
        m_effect_params[i]  = bake_effect(
            effect, rows,
            textured ? m_atlas_rects[effect.texture.index] : float4{}, textured,
            count);
        m_any_alpha |= effect.blend == particle_blend::alpha;
        m_any_light |=
            (m_effect_params[i].kind.w & PARTICLE_EFFECT_EMITS_LIGHT) != 0;
        lifetime[i] = particle_effect_max_lifetime(effect);
        if (effect.blend == particle_blend::volume)
            smoke[i] = lifetime[i] + particle_effect_smoke_tail(effect);
    }
    if (rows.full)
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                     "particles: more than %u curves; the rest are flat",
                     m_curve_capacity);

    // How long a spawn keeps particles around, sub-emitters included: a
    // child is born at most when its parent dies. Relaxed a few times so
    // chains settle; a cycle stops growing after that.
    // Smoke from a chain likewise: a volume child's smoke outlasts its
    // parent by the child's own smoke time.
    for (size_t i = 0; i < count; ++i) {
        m_chain_lifetime[i] = lifetime[i];
        m_chain_smoke[i]    = smoke[i];
    }
    for (int pass = 0; pass < 4; ++pass) {
        for (size_t i = 0; i < count; ++i) {
            const gpu_effect_params& p = m_effect_params[i];
            for (const uint32_t sub :
                 {p.sub_effect.x, p.sub_effect.y, p.sub_effect.z}) {
                if (sub >= count)
                    continue;
                m_chain_lifetime[i] = std::max(
                    m_chain_lifetime[i], lifetime[i] + m_chain_lifetime[sub]);
                if (m_chain_smoke[sub] >= 0.0f)
                    m_chain_smoke[i] = std::max(
                        m_chain_smoke[i], lifetime[i] + m_chain_smoke[sub]);
            }
        }
    }
}

void particle_system::prepare(sdl_backend& backend, const assets& asset_store,
                              const render_list&       list,
                              const particle_settings& settings,
                              const particle_view&     view)
{
    m_stats       = {};
    m_active      = false;
    m_batch_count = 0;
    m_field_count = 0;
    m_light       = {};
    m_view        = view;
    m_uploads.begin(backend);

    if (asset_store.particle_effects_version() != m_baked_version) {
        rebuild_atlas(backend, asset_store);
        bake_effects(asset_store);
        m_baked_version = asset_store.particle_effects_version();
        m_bake_pending  = true;
    }

    if (!settings.enabled) {
        clear();
        return;
    }
    m_clock += list.particle_seconds;

    // Spawn batches, with each one's first particle: the prefix sum the emit
    // kernel searches. A frame asking for more than the pool holds is cut.
    const size_t effect_count = asset_store.particle_effect_count();
    m_batch_span              = m_uploads.alloc<gpu_spawn_batch>(m_max_batches);
    uint32_t total            = 0;
    for (const particle_spawn_draw& spawn : list.particle_spawns) {
        if (!m_batch_span.data || m_batch_count >= m_max_batches)
            break;
        if (!spawn.effect.valid() || spawn.effect.index >= effect_count)
            continue;
        const uint32_t count = std::min(spawn.count, m_pool - total);
        if (count == 0)
            continue;
        gpu_spawn_batch& batch = m_batch_span.data[m_batch_count++];
        batch.position_from =
            float4::from(spawn.position_from, spawn.step_seconds);
        batch.position_to =
            float4::from(spawn.position_to, spawn.seconds_to_frame_end);
        batch.velocity = float4::from(spawn.velocity, 0.0f);
        batch.info     = {spawn.effect.index, count, total, spawn.seed};
        batch.serial   = {spawn.serial, 0u, 0u, 0u};
        total += count;
        m_alive_until = std::max(
            m_alive_until, m_clock + static_cast<double>(
                                         m_chain_lifetime[spawn.effect.index]));
        if (m_chain_smoke[spawn.effect.index] >= 0.0f)
            m_smoke_until = std::max(
                m_smoke_until,
                m_clock +
                    static_cast<double>(m_chain_smoke[spawn.effect.index]));
    }
    m_stats.batches   = m_batch_count;
    m_stats.requested = total;

    m_field_span = m_uploads.alloc<gpu_force_field>(m_max_fields);
    for (const force_field_draw& field : list.force_fields) {
        if (!m_field_span.data || m_field_count >= m_max_fields)
            break;
        gpu_force_field& f   = m_field_span.data[m_field_count++];
        f.position_radius    = float4::from(field.centre, field.radius);
        f.direction_strength = float4::from(field.direction, field.strength);
        f.box_min            = float4::from(field.box_min, 0.0f);
        f.box_max            = float4::from(field.box_max, 0.0f);
        f.info = {static_cast<uint32_t>(field.type), 1u << (field.layer & 31u),
                  0u, 0u};
    }

    // Nothing alive and nothing to spawn: skip every pass.
    if (total == 0 && m_clock > m_alive_until + ALIVE_MARGIN_SECONDS)
        return;
    m_active       = true;
    m_stats.active = true;
    m_sort         = settings.sort && m_any_alpha;

    const bool collide      = settings.collision && view.previous_valid &&
                              view.depth && view.width > 0 && view.height > 0;
    m_frame.view_projection = view.view_projection;
    m_frame.previous_view_projection = view.previous_view_projection;
    m_frame.previous_inverse_view_projection =
        view.previous_inverse_view_projection;
    m_frame.view_depth          = view.view_depth;
    m_frame.previous_view_depth = view.previous_view_depth;
    m_frame.time      = {list.particle_seconds, list.particle_time, 0.0f, 0.0f};
    const float width = static_cast<float>(std::max(view.width, 1u));
    const float height = static_cast<float>(std::max(view.height, 1u));
    m_frame.depth_size = {width, height, 1.0f / width, 1.0f / height};
    m_frame.counts = {m_batch_count, total, m_field_count, collide ? 1u : 0u};
    m_frame.pool   = {m_pool, m_sort_capacity, 0u, 0u};

    // Volume particles splat into the smoke while it runs: the smoke system
    // decides that from the same smoke_seconds_left(), so the two agree.
    const smoke_brush_target& smoke = view.smoke;
    const bool                splat = smoke.enabled && m_smoke_until >= m_clock;
    m_frame.smoke_brush_origin      = splat ? smoke.brush_origin : float4{};
    m_frame.smoke_brush_dims        = smoke.brush_dims;
    m_frame.smoke_flow_origin       = splat ? smoke.flow_origin : float4{};
    m_frame.smoke_flow_inv_extent   = smoke.flow_inv_extent;

    // The light volume, centred on the camera's target and snapped to whole
    // cells so the light does not swim as the camera moves.
    const uint32_t cells = m_light_dims[0] * m_light_dims[1] * m_light_dims[2];
    m_resolve_light      = settings.light_volume && m_any_light;
    const float3 cell{std::max(settings.light_cell_size, 1.0f),
                      std::max(settings.light_cell_size, 1.0f),
                      std::max(settings.light_cell_depth, 1.0f)};
    const float3 dims{static_cast<float>(m_light_dims[0]),
                      static_cast<float>(m_light_dims[1]),
                      static_cast<float>(m_light_dims[2])};
    const float3 corner =
        view.focus -
        float3{dims.x * cell.x, dims.y * cell.y, dims.z * cell.z} * 0.5f;
    const float3 origin{std::floor(corner.x / cell.x) * cell.x,
                        std::floor(corner.y / cell.y) * cell.y,
                        std::floor(corner.z / cell.z) * cell.z};
    const float  radius  = std::max(settings.max_light_radius, 1.0f);
    const auto   reach_x = static_cast<uint32_t>(
        std::clamp(std::ceil(radius / cell.x), 1.0f, 4.0f));
    const auto reach_z = static_cast<uint32_t>(
        std::clamp(std::ceil(radius / cell.z), 0.0f, 3.0f));

    m_frame.light_origin = float4::from(
        origin, m_resolve_light ? std::max(settings.light_scale, 0.0f) : 0.0f);
    m_frame.light_cell = float4::from(cell, radius);
    m_frame.light_dims = {m_light_dims[0], m_light_dims[1], m_light_dims[2],
                          m_accum_half * cells};
    m_resolve          = {float4::from(origin, 0.0f),
                          float4::from(cell, 0.0f),
                          {m_light_dims[0], m_light_dims[1], m_light_dims[2],
                           m_accum_half * cells},
                          {reach_x, reach_z, (1u - m_accum_half) * cells, 0u}};
    if (m_resolve_light)
        m_light = {float4::from(origin, 1.0f), float4::from(cell, 0.0f),
                   float4::from(dims, 0.0f)};
}

void particle_system::upload(sdl_backend& backend, SDL_GPUCopyPass* pass)
{
    if (m_bake_pending) {
        const uint32_t                 effects = MAX_PARTICLE_EFFECTS;
        upload_span<gpu_effect_params> params =
            m_uploads.alloc<gpu_effect_params>(effects);
        upload_span<float4> rows =
            m_uploads.alloc<float4>(m_curve_row_count * PARTICLE_CURVE_SAMPLES);
        if (params.data && rows.data) {
            std::memcpy(params.data, m_effect_params.data(),
                        effects * sizeof(gpu_effect_params));
            std::memcpy(rows.data, m_curve_rows.data(),
                        rows.capacity * sizeof(float4));
            m_uploads.copy(params, effects, m_effects.get());
            m_uploads.copy(rows, rows.capacity, m_curves.get());
            m_bake_pending = false;
        }
    }
    m_uploads.copy(m_batch_span, m_batch_count, m_batches.get());
    m_uploads.copy(m_field_span, m_field_count, m_fields.get());
    m_uploads.flush(backend, pass);
}

void particle_system::simulate(sdl_backend&          backend,
                               SDL_GPUCommandBuffer* cmd_buf)
{
    if (!m_active)
        return;

    const uint32_t blocks = m_pool / PARTICLE_SCAN_BLOCK;
    const uint32_t cells  = m_light_dims[0] * m_light_dims[1] * m_light_dims[2];
    uint32_t&      passes = m_stats.compute_passes;
    const auto     kernel = [&](kernel_id id) {
        return m_kernels[static_cast<uint32_t>(id)].pipeline.get();
    };
    backend.push_compute_uniform_data(cmd_buf, 0, &m_frame, sizeof(m_frame));

    // ---- Reset the pool, once. -------------------------------------------
    if (!m_initialized) {
        SDL_GPUComputePass* pass =
            begin_pass(backend, cmd_buf,
                       {m_dead_list.get(), m_flags.get(), m_counters.get(),
                        m_light_accum.get()});
        backend.bind_compute_pipeline(pass, kernel(kernel_id::init));
        backend.dispatch_compute(
            pass,
            groups(std::max(m_pool, 2 * cells * PARTICLE_LIGHT_CELL_UINTS),
                   PARTICLE_THREADS),
            1, 1);
        backend.end_compute_pass(pass);
        ++passes;
        m_initialized = true;
        m_accum_half  = 0;
    }

    // ---- Kickoff: this frame's counts and dispatch sizes. -----------------
    {
        SDL_GPUComputePass* pass =
            begin_pass(backend, cmd_buf, {m_counters.get(), m_args.get()});
        backend.bind_compute_pipeline(pass, kernel(kernel_id::kickoff));
        backend.dispatch_compute(pass, 1, 1, 1);
        backend.end_compute_pass(pass);
        ++passes;
    }

    // ---- Emit: the spawn batches, then last frame's sub-emitter events. ---
    if (m_frame.counts.y > 0) {
        SDL_GPUComputePass* pass = begin_pass(
            backend, cmd_buf, {m_particles.get(), m_alive_list.get()});
        backend.bind_compute_pipeline(pass, kernel(kernel_id::emit));
        bind_read(backend, pass,
                  {m_batches.get(), m_effects.get(), m_dead_list.get(),
                   m_counters.get()});
        backend.dispatch_compute(
            pass, groups(m_frame.counts.y, PARTICLE_THREADS), 1, 1);
        backend.end_compute_pass(pass);
        ++passes;
    }
    {
        SDL_GPUComputePass* pass = begin_pass(
            backend, cmd_buf, {m_particles.get(), m_alive_list.get()});
        backend.bind_compute_pipeline(pass, kernel(kernel_id::emit_events));
        bind_read(backend, pass,
                  {m_events.get(), m_effects.get(), m_dead_list.get(),
                   m_counters.get()});
        backend.dispatch_compute_indirect(
            pass, m_args.get(), PARTICLE_ARGS_EMIT_EVENTS * ARG_BYTES);
        backend.end_compute_pass(pass);
        ++passes;
    }

    // ---- Simulate. ------------------------------------------------------------
    {
        SDL_GPUComputePass* pass =
            begin_pass(backend, cmd_buf,
                       {m_particles.get(), m_render.get(), m_flags.get(),
                        m_light_accum.get(), m_view.smoke.brush});
        backend.bind_compute_pipeline(pass, kernel(kernel_id::simulate));
        const SDL_GPUTextureSamplerBinding gbuffer[] = {
            {m_view.depth, m_view.point_sampler},
            {m_view.normal, m_view.point_sampler},
            {m_view.material, m_view.point_sampler},
            {m_view.smoke.flow, m_view.smoke.sampler},
        };
        backend.bind_compute_samplers(pass, 0, gbuffer, 4);
        bind_read(backend, pass,
                  {m_effects.get(), m_curves.get(), m_fields.get(),
                   m_alive_list.get(), m_counters.get()});
        backend.dispatch_compute_indirect(pass, m_args.get(),
                                          PARTICLE_ARGS_SIMULATE * ARG_BYTES);
        backend.end_compute_pass(pass);
        ++passes;
    }

    // ---- Light volume: this frame's half resolved, the other cleared. -----
    if (m_resolve_light) {
        backend.push_compute_uniform_data(cmd_buf, 0, &m_resolve,
                                          sizeof(m_resolve));
        SDL_GPUComputePass* pass =
            begin_pass(backend, cmd_buf, {m_light_accum.get()},
                       {m_light_textures[0].get(), m_light_textures[1].get(),
                        m_light_textures[2].get()});
        backend.bind_compute_pipeline(pass, kernel(kernel_id::light_resolve));
        backend.dispatch_compute(pass, groups(cells, PARTICLE_LIGHT_THREADS), 1,
                                 1);
        backend.end_compute_pass(pass);
        ++passes;
        m_accum_half ^= 1u;
        backend.push_compute_uniform_data(cmd_buf, 0, &m_frame,
                                          sizeof(m_frame));
    }

    // ---- Scan: every list, in slot order. --------------------------------
    {
        SDL_GPUComputePass* pass =
            begin_pass(backend, cmd_buf, {m_block_sums.get()});
        backend.bind_compute_pipeline(pass, kernel(kernel_id::scan_reduce));
        bind_read(backend, pass, {m_flags.get()});
        backend.dispatch_compute(pass, blocks, 1, 1);
        backend.end_compute_pass(pass);
    }
    {
        SDL_GPUComputePass* pass =
            begin_pass(backend, cmd_buf,
                       {m_block_sums.get(), m_counters.get(), m_args.get()});
        backend.bind_compute_pipeline(pass, kernel(kernel_id::scan_blocks));
        backend.dispatch_compute(pass, 1, 1, 1);
        backend.end_compute_pass(pass);
    }
    {
        SDL_GPUComputePass* pass =
            begin_pass(backend, cmd_buf,
                       {m_flags.get(), m_alive_list.get(), m_dead_list.get(),
                        m_draw_lists.get(), m_sort_keys.get(), m_events.get()});
        backend.bind_compute_pipeline(pass, kernel(kernel_id::scan_scatter));
        bind_read(backend, pass,
                  {m_block_sums.get(), m_particles.get(), m_effects.get()});
        backend.dispatch_compute(pass, blocks, 1, 1);
        backend.end_compute_pass(pass);
    }
    passes += 3;

    if (m_sort)
        dispatch_sort(backend, cmd_buf);
}

void particle_system::dispatch_sort(sdl_backend&          backend,
                                    SDL_GPUCommandBuffer* cmd_buf)
{
    const uint32_t n   = m_sort_capacity;
    const auto     run = [&](kernel_id id, uint32_t k, uint32_t j,
                             uint32_t group_count) {
        const particle_sort_constants constants{k, j, n, 0u};
        backend.push_compute_uniform_data(cmd_buf, 0, &constants,
                                          sizeof(constants));
        SDL_GPUComputePass* pass =
            begin_pass(backend, cmd_buf, {m_sort_keys.get()});
        backend.bind_compute_pipeline(
            pass, m_kernels[static_cast<uint32_t>(id)].pipeline.get());
        if (id == kernel_id::sort_local)
            bind_read(backend, pass, {m_counters.get()});
        backend.dispatch_compute(pass, group_count, 1, 1);
        backend.end_compute_pass(pass);
        ++m_stats.compute_passes;
    };

    // Each block sorted in shared memory, then every longer stage: its long
    // distances one global pass each, its short ones back in a block.
    const uint32_t blocks = n / PARTICLE_SORT_BLOCK;
    run(kernel_id::sort_local, 0, 0, blocks);
    for (uint32_t k = PARTICLE_SORT_BLOCK * 2; k <= n; k <<= 1) {
        for (uint32_t j = k >> 1; j >= PARTICLE_SORT_BLOCK; j >>= 1)
            run(kernel_id::sort_global, k, j, groups(n / 2, 256));
        run(kernel_id::sort_local, k, 0, blocks);
    }
    backend.push_compute_uniform_data(cmd_buf, 0, &m_frame, sizeof(m_frame));
}

}  // namespace lumi
