#include "render/frame_state.hpp"

namespace lumi {

namespace {

gpu_buffer create_gpu_buffer(vulkan_backend& backend, gpu_buffer_usage usage,
                             uint32_t size, const char* name)
{
    gpu_buffer_desc info{};
    info.usage = usage;
    info.size  = size;
    info.name  = name;
    return {backend.device(), backend.create_buffer(info)};
}

}  // namespace

std::optional<frame_state> frame_state::create(vulkan_backend&     backend,
                                               const frame_config& config)
{
    const uint32_t max_draws = config.max_draws > 0 ? config.max_draws : 1;
    const uint32_t max_sprites =
        config.max_sprites > 0 ? config.max_sprites : 1;
    const uint32_t max_lights = config.max_lights > 0 ? config.max_lights : 1;

    const uint32_t object_bytes =
        static_cast<uint32_t>(max_draws * sizeof(object_constants));
    const uint32_t indirect_bytes =
        static_cast<uint32_t>(max_draws * sizeof(gpu_indexed_indirect_command));
    const uint32_t sprite_bytes =
        static_cast<uint32_t>(max_sprites * sizeof(sprite_instance));
    const uint32_t light_bytes =
        static_cast<uint32_t>(max_lights * sizeof(gpu_light));
    const uint32_t shadow_indirect_bytes = indirect_bytes * MAX_SHADOW_CASCADES;

    // Room for all five streams plus the alignment padding between them.
    std::optional<upload_arena> uploads = upload_arena::create(
        backend, object_bytes + indirect_bytes + sprite_bytes + light_bytes +
                     shadow_indirect_bytes + 5 * UPLOAD_ALIGNMENT);
    if (!uploads)
        return std::nullopt;

    frame_state frame(std::move(*uploads));
    frame.m_max_draws     = max_draws;
    frame.m_max_sprites   = max_sprites;
    frame.m_max_lights    = max_lights;
    frame.m_object_buffer = create_gpu_buffer(backend, GPU_BUFFERUSAGE_STORAGE,
                                              object_bytes, "object constants");
    frame.m_indirect_buffer = create_gpu_buffer(
        backend, GPU_BUFFERUSAGE_INDIRECT, indirect_bytes, "draw commands");
    frame.m_sprite_buffer = create_gpu_buffer(backend, GPU_BUFFERUSAGE_STORAGE,
                                              sprite_bytes, "sprites");
    frame.m_light_buffer  = create_gpu_buffer(backend, GPU_BUFFERUSAGE_STORAGE,
                                              light_bytes, "lights");
    frame.m_shadow_indirect_buffer =
        create_gpu_buffer(backend, GPU_BUFFERUSAGE_INDIRECT,
                          shadow_indirect_bytes, "shadow draw commands");

    if (!frame.m_object_buffer || !frame.m_indirect_buffer ||
        !frame.m_sprite_buffer || !frame.m_light_buffer ||
        !frame.m_shadow_indirect_buffer) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                     "frame_state: failed to create buffers");
        return std::nullopt;
    }
    return frame;
}

draw_list frame_state::begin(vulkan_backend& backend, sprite_list& sprites,
                             light_list& lights, shadow_draw_list& shadow_draws)
{
    m_uploads.begin(backend);

    draw_list draws;
    draws.commands = m_uploads.alloc<gpu_indexed_indirect_command>(m_max_draws);
    draws.constants = m_uploads.alloc<object_constants>(m_max_draws);

    // Both or neither, so draw_list_remaining can trust either capacity.
    if (!draws.commands.data || !draws.constants.data)
        draws = {};

    sprites           = {};
    sprites.instances = m_uploads.alloc<sprite_instance>(m_max_sprites);

    lights        = {};
    lights.lights = m_uploads.alloc<gpu_light>(m_max_lights);

    shadow_draws          = {};
    shadow_draws.commands = m_uploads.alloc<gpu_indexed_indirect_command>(
        m_max_draws * MAX_SHADOW_CASCADES);
    return draws;
}

void frame_state::upload(const draw_list& draws, const sprite_list& sprites,
                         const light_list&       lights,
                         const shadow_draw_list& shadow_draws)
{
    m_uploads.copy(shadow_draws.commands, shadow_draws.count,
                   m_shadow_indirect_buffer.get());
    m_uploads.copy(draws.constants, draws.count, m_object_buffer.get());
    m_uploads.copy(draws.commands, draws.count, m_indirect_buffer.get());
    m_uploads.copy(sprites.instances, sprites.count, m_sprite_buffer.get());
    m_uploads.copy(lights.lights, lights.count, m_light_buffer.get());
}

gpu_indexed_indirect_command make_draw_command(const gpu_mesh&       mesh,
                                               const mesh_primitive& primitive,
                                               uint32_t              draw_id)
{
    gpu_indexed_indirect_command command{};
    command.indexCount    = primitive.index_count;
    command.instanceCount = 1;
    command.firstIndex    = mesh.base_index + primitive.first_index;
    command.vertexOffset  = static_cast<int32_t>(mesh.base_vertex);
    command.firstInstance = draw_id;
    return command;
}

bool draw_list_push(draw_list& draws, const gpu_mesh& mesh,
                    const mesh_primitive&   primitive,
                    const object_constants& constants)
{
    if (draw_list_remaining(draws) == 0)
        return false;

    const uint32_t draw_id        = draws.count++;
    draws.commands.data[draw_id]  = make_draw_command(mesh, primitive, draw_id);
    draws.constants.data[draw_id] = constants;
    return true;
}

bool sprite_list_push(sprite_list& sprites, const sprite_instance& instance)
{
    if (sprites.count >= sprites.instances.capacity)
        return false;
    sprites.instances.data[sprites.count++] = instance;
    return true;
}

bool shadow_draw_list_push(shadow_draw_list&                   draws,
                           const gpu_indexed_indirect_command& command)
{
    if (draws.count >= draws.commands.capacity)
        return false;
    draws.commands.data[draws.count++] = command;
    return true;
}

bool light_list_push(light_list& lights, const gpu_light& light)
{
    if (lights.count >= lights.lights.capacity)
        return false;
    lights.lights.data[lights.count++] = light;
    return true;
}

}  // namespace lumi
