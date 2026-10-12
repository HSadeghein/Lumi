#include "render/smoke_system.hpp"

#include <algorithm>
#include <cmath>
#include <initializer_list>

#include "platform/platform.hpp"
#include "shared/color_space.h"

// lumi's smoke impulse types are what the CPU speaks, the SMOKE_IMPULSE_*
// constants what the kernels switch on.
static_assert(static_cast<uint32_t>(lumi::smoke_impulse_type::blast) ==
                      SMOKE_IMPULSE_BLAST &&
                  static_cast<uint32_t>(lumi::smoke_impulse_type::shot) ==
                      SMOKE_IMPULSE_SHOT &&
                  lumi::SMOKE_IMPULSE_TYPE_COUNT == 2,
              "a smoke impulse type was added: mirror it in "
              "shared/smoke_constants.h and the smoke kernels");

namespace lumi {

namespace {

// One file per kernel, under assets/shaders/smoke/ Indexed by kernel_id.
enum class kernel_id : uint32_t {
    init,
    voxelize,
    curl,
    forces,
    advect_velocity,
    divergence,
    pressure,
    project,
    advect_medium,
    occupancy,
    light_env,
    light_local,
    light_bounce,
    march,
    noise,
};
constexpr uint32_t    KERNEL_ID_COUNT               = 15;
constexpr const char* KERNEL_FILES[KERNEL_ID_COUNT] = {
    "smoke/simulate/init.hlsl",
    "smoke/simulate/voxelize.hlsl",
    "smoke/simulate/curl.hlsl",
    "smoke/simulate/forces.hlsl",
    "smoke/simulate/advect_velocity.hlsl",
    "smoke/simulate/divergence.hlsl",
    "smoke/simulate/pressure.hlsl",
    "smoke/simulate/project.hlsl",
    "smoke/simulate/advect_medium.hlsl",
    "smoke/simulate/occupancy.hlsl",
    "smoke/light/env.hlsl",
    "smoke/light/local.hlsl",
    "smoke/light/bounce.hlsl",
    "smoke/render/march.hlsl",
    "smoke/render/noise.hlsl",
};
constexpr const char* KERNEL_ENTRY_POINT = "main";

// Side of the baked detail noise, in texels; smoke/render/noise.hlsl matches.
constexpr uint32_t NOISE_SIZE = 64;
// Steps up and down for the sky and ground visibility, two cells each.
constexpr uint32_t SKY_STEPS = 8;
// Fewest cells per axis: the border alone takes two.
constexpr uint32_t MIN_CELLS = 16;

gpu_buffer make_buffer(vulkan_backend& backend, gpu_buffer_usage usage,
                       uint32_t bytes)
{
    gpu_buffer_desc info{};
    info.usage = usage;
    info.size  = std::max(bytes, 16u);
    return {backend.device(), backend.create_buffer(info)};
}

// A texture the kernels write and later passes sample, or nothing (after
// logging) when the device cannot make one of this format.
gpu_texture make_texture(vulkan_backend& backend, gpu_texture_type type,
                         VkFormat format, uint32_t width, uint32_t height,
                         uint32_t depth, const char* what)
{
    const gpu_texture_usage usage =
        GPU_TEXTUREUSAGE_SAMPLER | GPU_TEXTUREUSAGE_STORAGE;
    if (!backend.texture_supports_format(format, type, usage)) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                     "smoke: the device cannot write the %s texture format",
                     what);
        return {};
    }
    gpu_texture_desc info{};
    info.type   = type;
    info.format = format;
    info.usage  = usage;
    info.width  = width;
    info.height = height;
    info.depth  = depth;
    info.name   = what;
    gpu_texture texture(backend.device(), backend.create_texture(info));
    if (!texture)
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                     "smoke: failed to create the %s texture", what);
    return texture;
}

gpu_texture make_volume(vulkan_backend& backend, VkFormat format,
                        const uint32_t dims[3], const char* what)
{
    return make_texture(backend, gpu_texture_type::tex3d, format, dims[0],
                        dims[1], dims[2], what);
}

uint32_t groups(uint32_t count, uint32_t threads)
{
    return (count + threads - 1) / threads;
}

// Begins a compute pass writing these textures and then these buffers, in
// register order.
vk_compute_pass* begin_pass(vulkan_backend& backend, vk_command_buffer* cmd_buf,
                            std::initializer_list<vk_texture*> textures,
                            std::initializer_list<vk_buffer*>  buffers = {})
{
    return backend.begin_compute_pass(
        cmd_buf, std::data(textures), static_cast<uint32_t>(textures.size()),
        std::data(buffers), static_cast<uint32_t>(buffers.size()));
}

void bind_samplers(vulkan_backend& backend, vk_compute_pass* pass,
                   std::initializer_list<gpu_texture_sampler_binding> samplers)
{
    backend.bind_compute_samplers(pass, 0, std::data(samplers),
                                  static_cast<uint32_t>(samplers.size()));
}

void bind_read(vulkan_backend& backend, vk_compute_pass* pass,
               std::initializer_list<vk_buffer*> buffers)
{
    backend.bind_compute_storage_buffers(pass, 0, std::data(buffers),
                                         static_cast<uint32_t>(buffers.size()));
}

uint32_t round_to_bricks(uint32_t cells)
{
    const uint32_t at_least = std::max(cells, MIN_CELLS);
    return groups(at_least, SMOKE_BRICK) * SMOKE_BRICK;
}

}  // namespace

std::optional<smoke_system> smoke_system::create(vulkan_backend&     backend,
                                                 const frame_config& config,
                                                 float               view_width)
{
    const uint32_t impulses = std::max(config.max_smoke_impulses, 1u);
    const uint32_t carves   = std::max(config.max_smoke_carves, 1u);
    const uint32_t fields   = std::max(config.max_force_fields, 1u);

    const uint32_t obstacle_bytes =
        SMOKE_MAX_OBSTACLES * sizeof(gpu_smoke_obstacle);
    const uint32_t impulse_bytes = impulses * sizeof(gpu_smoke_impulse);
    const uint32_t carve_bytes   = carves * sizeof(gpu_smoke_carve);
    const uint32_t field_bytes   = fields * sizeof(gpu_force_field);

    std::optional<upload_arena> uploads = upload_arena::create(
        backend, obstacle_bytes + impulse_bytes + carve_bytes + field_bytes +
                     4 * UPLOAD_ALIGNMENT);
    if (!uploads)
        return std::nullopt;

    smoke_system s(std::move(*uploads));
    s.m_dims[1]      = round_to_bricks(config.smoke_cells_y);
    s.m_dims[2]      = round_to_bricks(config.smoke_cells_z);
    s.m_margin_x     = config.smoke_margin_x;
    s.m_max_cells_x  = round_to_bricks(config.max_smoke_cells_x);
    s.m_max_impulses = impulses;
    s.m_max_carves   = carves;
    s.m_max_fields   = fields;
    if (!s.fit_view(backend, smoke_settings{}, view_width))
        return std::nullopt;

    const uint32_t noise[3] = {NOISE_SIZE, NOISE_SIZE, NOISE_SIZE};
    s.m_noise = make_volume(backend, VK_FORMAT_R8G8B8A8_UNORM, noise, "noise");
    if (!s.m_noise)
        return std::nullopt;

    constexpr gpu_buffer_usage READ = GPU_BUFFERUSAGE_STORAGE;
    s.m_obstacles = make_buffer(backend, READ, obstacle_bytes);
    s.m_impulses  = make_buffer(backend, READ, impulse_bytes);
    s.m_carves    = make_buffer(backend, READ, carve_bytes);
    s.m_fields    = make_buffer(backend, READ, field_bytes);
    const gpu_buffer* all_buffers[] = {&s.m_obstacles, &s.m_impulses,
                                       &s.m_carves, &s.m_fields};
    for (const gpu_buffer* buffer : all_buffers) {
        if (!*buffer) {
            SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                         "smoke: failed to create buffers");
            return std::nullopt;
        }
    }

    gpu_sampler_desc sampler{};
    sampler.min_filter     = VK_FILTER_LINEAR;
    sampler.mag_filter     = VK_FILTER_LINEAR;
    sampler.mipmap_mode    = VK_SAMPLER_MIPMAP_MODE_NEAREST;
    sampler.address_mode_u = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    sampler.address_mode_v = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    sampler.address_mode_w = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    s.m_linear_sampler =
        gpu_sampler(backend.device(), backend.create_sampler(sampler));
    sampler.address_mode_u = VK_SAMPLER_ADDRESS_MODE_REPEAT;
    sampler.address_mode_v = VK_SAMPLER_ADDRESS_MODE_REPEAT;
    sampler.address_mode_w = VK_SAMPLER_ADDRESS_MODE_REPEAT;
    s.m_wrap_sampler =
        gpu_sampler(backend.device(), backend.create_sampler(sampler));
    sampler.min_filter     = VK_FILTER_NEAREST;
    sampler.mag_filter     = VK_FILTER_NEAREST;
    sampler.address_mode_u = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    sampler.address_mode_v = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    sampler.address_mode_w = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    s.m_point_sampler =
        gpu_sampler(backend.device(), backend.create_sampler(sampler));
    if (!s.m_linear_sampler || !s.m_wrap_sampler || !s.m_point_sampler) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                     "smoke: failed to create samplers");
        return std::nullopt;
    }

    s.reload_shaders(backend, true);
    for (const compute_kernel& kernel : s.m_kernels)
        if (!kernel.pipeline)
            return std::nullopt;

    return s;
}

bool smoke_system::fit_view(vulkan_backend&       backend,
                            const smoke_settings& settings, float view_width)
{
    const uint32_t cells_x = round_to_bricks(smoke_cells_across(
        view_width, m_margin_x, settings.cell_size, m_max_cells_x));
    if (cells_x == m_dims[0])
        return true;

    const uint32_t dims[3]    = {cells_x, m_dims[1], m_dims[2]};
    const uint32_t half[3]    = {dims[0] / SMOKE_HALF, dims[1] / SMOKE_HALF,
                                 dims[2] / SMOKE_HALF};
    const uint32_t bricks[3]  = {dims[0] / SMOKE_BRICK, dims[1] / SMOKE_BRICK,
                                 dims[2] / SMOKE_BRICK};
    const uint32_t cells      = dims[0] * dims[1] * dims[2];
    const uint32_t half_cells = half[0] * half[1] * half[2];

    // Built aside and swapped in whole, so a failure keeps the grid in
    // place. The old fields are released safely with frames in flight.
    constexpr VkFormat         RGBA16F = VK_FORMAT_R16G16B16A16_SFLOAT;
    constexpr VkFormat         R32F    = VK_FORMAT_R32_SFLOAT;
    std::array<gpu_texture, 2> velocity, medium, pressure, bounce;
    for (uint32_t i = 0; i < 2; ++i) {
        velocity[i] = make_volume(backend, RGBA16F, dims, "velocity");
        medium[i]   = make_volume(backend, RGBA16F, dims, "medium");
        pressure[i] = make_volume(backend, R32F, dims, "pressure");
        bounce[i]   = make_volume(backend, RGBA16F, half, "bounce");
    }
    gpu_texture divergence = make_volume(backend, R32F, dims, "divergence");
    gpu_texture curl       = make_volume(backend, RGBA16F, dims, "curl");
    gpu_texture light_env  = make_volume(backend, RGBA16F, dims, "light env");
    gpu_texture bounce_source =
        make_volume(backend, RGBA16F, half, "bounce source");
    gpu_texture occupancy =
        make_volume(backend, VK_FORMAT_R16_SFLOAT, bricks, "occupancy");
    const gpu_texture* all_textures[] = {
        &velocity[0], &velocity[1],   &medium[0], &medium[1],  &pressure[0],
        &pressure[1], &bounce[0],     &bounce[1], &divergence, &curl,
        &light_env,   &bounce_source, &occupancy};
    for (const gpu_texture* texture : all_textures)
        if (!*texture)
            return false;

    constexpr gpu_buffer_usage RW = GPU_BUFFERUSAGE_STORAGE;
    gpu_buffer                 obstacle_cells =
        make_buffer(backend, RW, cells * sizeof(uint32_t));
    gpu_buffer brush = make_buffer(
        backend, RW, 2 * half_cells * SMOKE_BRUSH_UINTS * sizeof(uint32_t));
    if (!obstacle_cells || !brush) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                     "smoke: failed to create buffers");
        return false;
    }

    m_velocity       = std::move(velocity);
    m_medium         = std::move(medium);
    m_pressure       = std::move(pressure);
    m_bounce         = std::move(bounce);
    m_divergence     = std::move(divergence);
    m_curl           = std::move(curl);
    m_light_env      = std::move(light_env);
    m_bounce_source  = std::move(bounce_source);
    m_occupancy      = std::move(occupancy);
    m_obstacle_cells = std::move(obstacle_cells);
    m_brush          = std::move(brush);
    std::copy(dims, dims + 3, m_dims);
    std::copy(half, half + 3, m_half_dims);
    // The new fields hold nothing yet: the smoke starts over.
    m_initialized = false;
    SDL_Log("smoke: grid %ux%ux%u", dims[0], dims[1], dims[2]);
    return true;
}

bool smoke_system::reload_shaders(vulkan_backend& backend, bool force)
{
    static_assert(KERNEL_ID_COUNT == KERNEL_COUNT);
    bool rebuilt = false;
    for (uint32_t i = 0; i < KERNEL_COUNT; ++i) {
        compute_kernel& kernel = m_kernels[i];
        const int64_t   stamp  = get_shader_write_time(KERNEL_FILES[i]);
        if (kernel.pipeline && !force && stamp == kernel.stamp)
            continue;
        kernel.stamp = stamp;

        vk_compute_pipeline* pipeline = backend.compile_compute_pipeline(
            KERNEL_FILES[i], KERNEL_ENTRY_POINT);
        if (!pipeline) {
            SDL_Log("Shader reload failed for %s; keeping the previous kernel",
                    KERNEL_FILES[i]);
            continue;
        }
        kernel.pipeline = gpu_compute_pipeline(backend.device(), pipeline);
        rebuilt         = true;
        // A new noise kernel bakes again.
        if (i == static_cast<uint32_t>(kernel_id::noise))
            m_noise_baked = false;
    }
    return rebuilt;
}

smoke_brush_target smoke_system::place(const smoke_settings& settings,
                                       const float3&         focus)
{
    m_domain = place_smoke_domain(focus, settings.z_centre, settings.cell_size,
                                  m_dims);

    smoke_brush_target target;
    target.brush   = m_brush.get();
    target.flow    = m_velocity[m_field].get();
    target.sampler = m_linear_sampler.get();
    target.enabled = settings.enabled;

    const uint32_t half_cells =
        m_half_dims[0] * m_half_dims[1] * m_half_dims[2];
    target.brush_origin =
        float4::from(m_domain.origin, m_domain.cell_size * SMOKE_HALF);
    target.brush_dims = {m_half_dims[0], m_half_dims[1], m_half_dims[2],
                         m_brush_half * half_cells};

    // The velocity field is last step's, in last step's domain - valid only
    // while the smoke carries on and the grid has not changed shape.
    if (m_initialized &&
        smoke_domains_compatible(m_previous_domain, m_domain)) {
        const float3 extent    = smoke_domain_extent(m_previous_domain);
        target.flow_origin     = float4::from(m_previous_domain.origin, 1.0f);
        target.flow_inv_extent = {1.0f / extent.x, 1.0f / extent.y,
                                  1.0f / extent.z, 0.0f};
    }
    return target;
}

void smoke_system::prepare(vulkan_backend& backend, const render_list& list,
                           const smoke_settings& settings, float seconds_left,
                           const smoke_view& view)
{
    m_stats          = {};
    m_active         = false;
    m_obstacle_count = 0;
    m_impulse_count  = 0;
    m_carve_count    = 0;
    m_field_count    = 0;
    m_settings       = settings;
    m_view           = view;
    m_uploads.begin(backend);

    // No smoke and none coming: nothing runs, and smoke that starts again
    // starts from empty air.
    if (!settings.enabled || seconds_left < 0.0f) {
        m_initialized = false;
        return;
    }
    if (m_initialized && !smoke_domains_compatible(m_previous_domain, m_domain))
        m_initialized = false;

    m_active             = true;
    m_stats.active       = true;
    m_stats.seconds_left = seconds_left;
    m_dt                 = list.particle_seconds;
    m_time               = list.particle_time;
    m_extinction         = std::max(settings.extinction, 0.0f) *
                           std::max(settings.density_scale, 0.0f);

    // Obstacles inside the domain (a cell of margin, since a box just
    // outside still bounds the border cells' neighbours). Movers that carve
    // also become carve boxes, after the shot tunnels.
    m_obstacle_span = m_uploads.alloc<gpu_smoke_obstacle>(SMOKE_MAX_OBSTACLES);
    m_carve_span    = m_uploads.alloc<gpu_smoke_carve>(m_max_carves);
    const float3 margin{m_domain.cell_size, m_domain.cell_size,
                        m_domain.cell_size};
    for (const smoke_carve_draw& carve : list.smoke_carves) {
        if (!m_carve_span.data || m_carve_count >= m_max_carves)
            break;
        m_carve_span.data[m_carve_count++] = {
            float4::from(carve.from, carve.radius),
            float4::from(carve.to, 0.0f),
            {SMOKE_CARVE_CAPSULE, 0u, 0u, 0u}};
    }
    for (const smoke_obstacle_draw& obstacle : list.smoke_obstacles) {
        if (!smoke_domain_overlaps(m_domain, obstacle.min - margin,
                                   obstacle.max + margin))
            continue;
        if (obstacle.blocks && m_obstacle_span.data &&
            m_obstacle_count < SMOKE_MAX_OBSTACLES)
            m_obstacle_span.data[m_obstacle_count++] = {
                float4::from(obstacle.min, 1.0f),
                float4::from(obstacle.max, 0.0f),
                float4::from(obstacle.velocity, 0.0f)};
        if (obstacle.carve_padding > 0.0f && m_carve_span.data &&
            m_carve_count < m_max_carves)
            m_carve_span.data[m_carve_count++] = {
                float4::from(obstacle.min, obstacle.carve_padding),
                float4::from(obstacle.max, 0.0f),
                {SMOKE_CARVE_BOX, obstacle.reveal ? 1u : 0u, 0u, 0u}};
    }

    m_impulse_span = m_uploads.alloc<gpu_smoke_impulse>(m_max_impulses);
    for (const smoke_impulse_draw& impulse : list.smoke_impulses) {
        if (!m_impulse_span.data || m_impulse_count >= m_max_impulses)
            break;
        m_impulse_span.data[m_impulse_count++] = {
            float4::from(impulse.from, std::max(impulse.radius, 1.0f)),
            float4::from(impulse.to, impulse.strength),
            {impulse.clear, 0.0f, 0.0f, 0.0f},
            {static_cast<uint32_t>(impulse.type), 0u, 0u, 0u}};
    }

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
    m_stats.obstacles = m_obstacle_count;
    m_stats.impulses  = m_impulse_count;
    m_stats.carves    = m_carve_count;

    // The march target: half the screen, or one texel per art pixel for the
    // pixel look.
    const uint32_t divisor =
        settings.pixel_look
            ? std::max(static_cast<uint32_t>(std::lround(view.pixel_size)), 1u)
            : std::clamp(settings.march_divisor, 1u, 8u);
    const uint32_t width  = groups(std::max(view.width, 1u), divisor);
    const uint32_t height = groups(std::max(view.height, 1u), divisor);
    if ((width != m_march_width || height != m_march_height) &&
        !resize_march(backend, width, height))
        m_active = false;
}

bool smoke_system::resize_march(vulkan_backend& backend, uint32_t width,
                                uint32_t height)
{
    gpu_texture color =
        make_texture(backend, gpu_texture_type::tex2d,
                     VK_FORMAT_R16G16B16A16_SFLOAT, width, height, 1, "march");
    gpu_texture depth =
        make_texture(backend, gpu_texture_type::tex2d, VK_FORMAT_R32_SFLOAT,
                     width, height, 1, "march depth");
    if (!color || !depth) {
        m_march_width  = 0;
        m_march_height = 0;
        return false;
    }
    m_march        = std::move(color);
    m_march_depth  = std::move(depth);
    m_march_width  = width;
    m_march_height = height;
    return true;
}

void smoke_system::upload(vulkan_backend& backend, vk_copy_pass* pass)
{
    if (m_active) {
        m_uploads.copy(m_obstacle_span, m_obstacle_count, m_obstacles.get());
        m_uploads.copy(m_impulse_span, m_impulse_count, m_impulses.get());
        m_uploads.copy(m_carve_span, m_carve_count, m_carves.get());
        m_uploads.copy(m_field_span, m_field_count, m_fields.get());
    }
    m_uploads.flush(backend, pass);
}

void smoke_system::begin(vulkan_backend& backend, vk_command_buffer* cmd_buf)
{
    if (!m_active)
        return;
    const auto kernel = [&](kernel_id id) {
        return m_kernels[static_cast<uint32_t>(id)].pipeline.get();
    };

    if (!m_noise_baked) {
        vk_compute_pass* pass = begin_pass(backend, cmd_buf, {m_noise.get()});
        backend.bind_compute_pipeline(pass, kernel(kernel_id::noise));
        const uint32_t g = groups(NOISE_SIZE, SMOKE_GROUP);
        backend.dispatch_compute(pass, g, g, g);
        backend.end_compute_pass(pass);
        ++m_stats.compute_passes;
        m_noise_baked = true;
    }

    if (m_initialized)
        return;
    smoke_step_constants step{};
    step.dims      = {m_dims[0], m_dims[1], m_dims[2],
                      m_dims[0] * m_dims[1] * m_dims[2]};
    step.half_dims = {m_half_dims[0], m_half_dims[1], m_half_dims[2],
                      m_half_dims[0] * m_half_dims[1] * m_half_dims[2]};
    backend.push_compute_uniform_data(cmd_buf, 0, &step, sizeof(step));
    vk_compute_pass* pass = begin_pass(
        backend, cmd_buf,
        {m_velocity[0].get(), m_velocity[1].get(), m_medium[0].get(),
         m_medium[1].get(), m_pressure[0].get(), m_pressure[1].get()},
        {m_brush.get()});
    backend.bind_compute_pipeline(pass, kernel(kernel_id::init));
    backend.dispatch_compute(pass, groups(m_dims[0], SMOKE_GROUP),
                             groups(m_dims[1], SMOKE_GROUP),
                             groups(m_dims[2], SMOKE_GROUP));
    backend.end_compute_pass(pass);
    ++m_stats.compute_passes;

    m_initialized     = true;
    m_previous_domain = m_domain;
    m_field           = 0;
    m_pressure_at     = 0;
}

void smoke_system::simulate(vulkan_backend& backend, vk_command_buffer* cmd_buf)
{
    if (!m_active)
        return;

    const auto kernel = [&](kernel_id id) {
        return m_kernels[static_cast<uint32_t>(id)].pipeline.get();
    };
    const uint32_t half_cells =
        m_half_dims[0] * m_half_dims[1] * m_half_dims[2];
    const float cell = m_domain.cell_size;

    smoke_step_constants step{};
    step.origin = float4::from(m_domain.origin, cell);
    step.shift  = float4::from(smoke_domain_shift(m_previous_domain, m_domain),
                               1.0f / cell);
    step.dims   = {m_dims[0], m_dims[1], m_dims[2],
                   m_dims[0] * m_dims[1] * m_dims[2]};
    step.half_dims = {m_half_dims[0], m_half_dims[1], m_half_dims[2],
                      half_cells};
    step.counts    = {m_obstacle_count, m_impulse_count, m_field_count,
                      m_settings.field_mask};
    step.pass   = {m_brush_half * half_cells, (1u - m_brush_half) * half_cells,
                   0u, 1u};
    step.time   = {m_dt, m_time, 0.0f, 0.0f};
    step.forces = {m_settings.lift, m_settings.weight,
                   std::max(m_settings.vorticity, 0.0f),
                   std::max(m_settings.lane_damping, 0.0f)};
    step.decay  = {std::max(m_settings.cooling, 0.0f), 1.0f, 0.0f, 0.0f};
    backend.push_compute_uniform_data(cmd_buf, 0, &step, sizeof(step));

    const uint32_t gx     = groups(m_dims[0], SMOKE_GROUP);
    const uint32_t gy     = groups(m_dims[1], SMOKE_GROUP);
    const uint32_t gz     = groups(m_dims[2], SMOKE_GROUP);
    uint32_t&      passes = m_stats.compute_passes;
    const auto     run    = [&](vk_compute_pass* pass, kernel_id id) {
        backend.bind_compute_pipeline(pass, kernel(id));
        backend.dispatch_compute(pass, gx, gy, gz);
        backend.end_compute_pass(pass);
        ++passes;
    };

    vk_sampler* const point  = m_point_sampler.get();
    vk_sampler* const linear = m_linear_sampler.get();
    const uint32_t    now    = m_field;
    const uint32_t    next   = 1u - m_field;

    // ---- Obstacles. ---------------------------------------------------------
    {
        vk_compute_pass* pass =
            begin_pass(backend, cmd_buf, {}, {m_obstacle_cells.get()});
        bind_read(backend, pass, {m_obstacles.get()});
        run(pass, kernel_id::voxelize);
    }

    // ---- Velocity: curl, forces, advection. ----------------------------------
    {
        vk_compute_pass* pass = begin_pass(backend, cmd_buf, {m_curl.get()});
        bind_samplers(backend, pass, {{m_velocity[now].get(), point}});
        run(pass, kernel_id::curl);
    }
    {
        vk_compute_pass* pass =
            begin_pass(backend, cmd_buf, {m_velocity[next].get()});
        bind_samplers(backend, pass,
                      {{m_velocity[now].get(), point},
                       {m_curl.get(), point},
                       {m_medium[now].get(), point}});
        bind_read(backend, pass,
                  {m_obstacle_cells.get(), m_obstacles.get(), m_fields.get(),
                   m_impulses.get(), m_brush.get()});
        run(pass, kernel_id::forces);
    }
    {
        vk_compute_pass* pass =
            begin_pass(backend, cmd_buf, {m_velocity[now].get()});
        bind_samplers(backend, pass, {{m_velocity[next].get(), linear}});
        bind_read(backend, pass, {m_obstacle_cells.get(), m_obstacles.get()});
        run(pass, kernel_id::advect_velocity);
    }

    // ---- Pressure: divergence, Jacobi, projection. ---------------------------
    {
        vk_compute_pass* pass =
            begin_pass(backend, cmd_buf, {m_divergence.get()});
        bind_samplers(backend, pass, {{m_velocity[now].get(), point}});
        bind_read(backend, pass, {m_obstacle_cells.get(), m_obstacles.get()});
        run(pass, kernel_id::divergence);
    }
    const uint32_t iterations =
        std::clamp(m_settings.pressure_iterations, 1u, 128u);
    for (uint32_t i = 0; i < iterations; ++i) {
        // The first iteration starts from last step's pressure, through the
        // domain shift.
        step.pass.z = i == 0 ? 1u : 0u;
        if (i <= 1)
            backend.push_compute_uniform_data(cmd_buf, 0, &step, sizeof(step));
        const uint32_t   out = 1u - m_pressure_at;
        vk_compute_pass* pass =
            begin_pass(backend, cmd_buf, {m_pressure[out].get()});
        bind_samplers(backend, pass,
                      {{m_pressure[m_pressure_at].get(), point},
                       {m_divergence.get(), point}});
        bind_read(backend, pass, {m_obstacle_cells.get()});
        run(pass, kernel_id::pressure);
        m_pressure_at = out;
    }
    {
        vk_compute_pass* pass =
            begin_pass(backend, cmd_buf, {m_velocity[next].get()});
        bind_samplers(backend, pass,
                      {{m_velocity[now].get(), point},
                       {m_pressure[m_pressure_at].get(), point}});
        bind_read(backend, pass, {m_obstacle_cells.get(), m_obstacles.get()});
        run(pass, kernel_id::project);
    }

    // ---- Medium, then the bricks the march skips. ------------------------------
    {
        vk_compute_pass* pass = begin_pass(
            backend, cmd_buf, {m_medium[next].get()}, {m_brush.get()});
        bind_samplers(
            backend, pass,
            {{m_medium[now].get(), linear}, {m_velocity[next].get(), point}});
        bind_read(backend, pass,
                  {m_obstacle_cells.get(), m_fields.get(), m_impulses.get()});
        run(pass, kernel_id::advect_medium);
    }
    {
        vk_compute_pass* pass =
            begin_pass(backend, cmd_buf, {m_occupancy.get()});
        bind_samplers(backend, pass, {{m_medium[next].get(), point}});
        backend.bind_compute_pipeline(pass, kernel(kernel_id::occupancy));
        backend.dispatch_compute(pass,
                                 groups(m_dims[0] / SMOKE_BRICK, SMOKE_GROUP),
                                 groups(m_dims[1] / SMOKE_BRICK, SMOKE_GROUP),
                                 groups(m_dims[2] / SMOKE_BRICK, SMOKE_GROUP));
        backend.end_compute_pass(pass);
        ++passes;
    }

    m_field           = next;
    m_previous_domain = m_domain;
    m_brush_half ^= 1u;
}

void smoke_system::light(vulkan_backend& backend, vk_command_buffer* cmd_buf,
                         const smoke_light_inputs& inputs)
{
    if (!m_active || !inputs.shadow || !inputs.particle_volume)
        return;
    const auto kernel = [&](kernel_id id) {
        return m_kernels[static_cast<uint32_t>(id)].pipeline.get();
    };
    uint32_t& passes = m_stats.compute_passes;

    const bool sun = m_view.sun_color.x > 0.0f || m_view.sun_color.y > 0.0f ||
                     m_view.sun_color.z > 0.0f;
    smoke_light_constants constants{};
    constants.origin    = float4::from(m_domain.origin, m_domain.cell_size);
    constants.dims      = {m_dims[0], m_dims[1], m_dims[2], 0u};
    constants.half_dims = {m_half_dims[0], m_half_dims[1], m_half_dims[2], 0u};
    constants.sun_to_light =
        float4::from(m_view.sun_to_light, sun ? 1.0f : 0.0f);
    constants.medium = {m_extinction,
                        std::clamp(m_settings.albedo_clean, 0.0f, 1.0f),
                        std::clamp(m_settings.albedo_soot, 0.0f, 1.0f),
                        std::max(m_settings.glow, 0.0f)};
    constants.scatter_color =
        float4::from(srgb_to_linear(m_settings.scatter_color), 0.0f);
    constants.counts = {inputs.light_count,
                        std::clamp(m_settings.light_steps, 1u, 32u),
                        std::clamp(m_settings.sun_steps, 1u, 128u), SKY_STEPS};
    backend.push_compute_uniform_data(cmd_buf, 0, &constants,
                                      sizeof(constants));
    backend.push_compute_uniform_data(cmd_buf, 1, inputs.shadow,
                                      sizeof(shadow_constants));

    vk_sampler* const point  = m_point_sampler.get();
    vk_sampler* const linear = m_linear_sampler.get();
    vk_texture* const medium = m_medium[m_field].get();

    {
        vk_compute_pass* pass =
            begin_pass(backend, cmd_buf, {m_light_env.get()});
        bind_samplers(
            backend, pass,
            {{medium, linear}, {inputs.shadow_atlas, inputs.shadow_sampler}});
        backend.bind_compute_pipeline(pass, kernel(kernel_id::light_env));
        backend.dispatch_compute(pass, groups(m_dims[0], SMOKE_GROUP),
                                 groups(m_dims[1], SMOKE_GROUP),
                                 groups(m_dims[2], SMOKE_GROUP));
        backend.end_compute_pass(pass);
        ++passes;
    }

    const uint32_t hx = groups(m_half_dims[0], SMOKE_GROUP);
    const uint32_t hy = groups(m_half_dims[1], SMOKE_GROUP);
    const uint32_t hz = groups(m_half_dims[2], SMOKE_GROUP);
    backend.push_compute_uniform_data(cmd_buf, 1, inputs.particle_volume,
                                      sizeof(particle_light_constants));
    {
        vk_compute_pass* pass = begin_pass(
            backend, cmd_buf, {m_bounce_source.get(), m_bounce[0].get()});
        bind_samplers(backend, pass,
                      {{medium, linear},
                       {inputs.particle_light[0], inputs.particle_sampler},
                       {inputs.particle_light[1], inputs.particle_sampler},
                       {inputs.particle_light[2], inputs.particle_sampler}});
        bind_read(backend, pass, {inputs.lights});
        backend.bind_compute_pipeline(pass, kernel(kernel_id::light_local));
        backend.dispatch_compute(pass, hx, hy, hz);
        backend.end_compute_pass(pass);
        ++passes;
    }

    m_bounce_at = 0;
    for (uint32_t i = 0; i < std::min(m_settings.bounces, 16u); ++i) {
        const uint32_t   out = 1u - m_bounce_at;
        vk_compute_pass* pass =
            begin_pass(backend, cmd_buf, {m_bounce[out].get()});
        bind_samplers(backend, pass,
                      {{m_bounce[m_bounce_at].get(), point},
                       {m_bounce_source.get(), point},
                       {medium, linear}});
        backend.bind_compute_pipeline(pass, kernel(kernel_id::light_bounce));
        backend.dispatch_compute(pass, hx, hy, hz);
        backend.end_compute_pass(pass);
        ++passes;
        m_bounce_at = out;
    }
}

void smoke_system::march(vulkan_backend& backend, vk_command_buffer* cmd_buf,
                         vk_texture* scene_depth, vk_sampler* point_sampler)
{
    if (!m_active || m_march_width == 0 || m_march_height == 0)
        return;

    const float3          extent = smoke_domain_extent(m_domain);
    const smoke_settings& s      = m_settings;
    smoke_march_constants constants{};
    constants.inverse_view_projection = m_view.inverse_view_projection;
    constants.origin       = float4::from(m_domain.origin, m_domain.cell_size);
    constants.extent       = float4::from(extent, 1.0f / m_domain.cell_size);
    constants.dims         = {m_dims[0], m_dims[1], m_dims[2], m_view.view};
    constants.target       = {m_march_width, m_march_height, m_view.width,
                              m_view.height};
    constants.sun_to_light = float4::from(m_view.sun_to_light, 0.0f);
    constants.sun_color    = float4::from(m_view.sun_color, 0.0f);
    constants.ambient_sky =
        float4::from(m_view.ambient_sky, std::max(s.ambient_strength, 0.0f));
    constants.ambient_ground = float4::from(m_view.ambient_ground, 0.0f);
    constants.medium         = {
        std::max(s.extinction, 0.0f), std::clamp(s.albedo_clean, 0.0f, 1.0f),
        std::clamp(s.albedo_soot, 0.0f, 1.0f), std::max(s.glow, 0.0f)};
    constants.scatter_color = float4::from(
        srgb_to_linear(s.scatter_color), std::clamp(s.step_scale, 0.1f, 4.0f));
    constants.phase   = {std::clamp(s.g_forward, -0.95f, 0.95f),
                         std::clamp(s.g_back, -0.95f, 0.95f),
                         std::clamp(s.back_mix, 0.0f, 1.0f),
                         std::clamp(s.powder, 0.0f, 1.0f)};
    constants.octaves = {static_cast<float>(std::clamp(s.octaves, 1u, 8u)),
                         0.5f, 0.5f, 0.5f};
    constants.detail  = {
        std::clamp(s.erosion, 0.0f, 1.0f), 1.0f / std::max(s.noise_scale, 1.0f),
        std::max(s.flow_period, 0.05f), std::clamp(s.edge, 0.0f, 0.95f)};
    constants.time = {m_time, std::max(s.carve_softness, 0.0f), m_view.focus.z,
                      std::max(s.density_scale, 0.0f)};
    constants.counts = {m_carve_count, s.pixel_look ? 1u : 0u, 0u, 0u};
    backend.push_compute_uniform_data(cmd_buf, 0, &constants,
                                      sizeof(constants));

    vk_sampler* const linear = m_linear_sampler.get();
    vk_compute_pass*  pass =
        begin_pass(backend, cmd_buf, {m_march.get(), m_march_depth.get()});
    bind_samplers(backend, pass,
                  {{scene_depth, point_sampler},
                   {m_medium[m_field].get(), linear},
                   {m_light_env.get(), linear},
                   {m_bounce[m_bounce_at].get(), linear},
                   {m_noise.get(), m_wrap_sampler.get()},
                   {m_occupancy.get(), m_point_sampler.get()},
                   {m_velocity[m_field].get(), linear}});
    bind_read(backend, pass,
              {m_carves.get(), m_obstacle_cells.get(), m_obstacles.get()});
    backend.bind_compute_pipeline(
        pass,
        m_kernels[static_cast<uint32_t>(kernel_id::march)].pipeline.get());
    backend.dispatch_compute(pass, groups(m_march_width, SMOKE_MARCH_GROUP),
                             groups(m_march_height, SMOKE_MARCH_GROUP), 1);
    backend.end_compute_pass(pass);
    ++m_stats.compute_passes;
}

float4 smoke_system::volume_origin() const
{
    return float4::from(m_domain.origin, m_active ? 1.0f : 0.0f);
}

float4 smoke_system::volume_inv_extent() const
{
    const float3 extent = smoke_domain_extent(m_domain);
    return {1.0f / extent.x, 1.0f / extent.y, 1.0f / extent.z, 0.0f};
}

}  // namespace lumi
