#include "render/frame_state.hpp"

namespace lumi {

namespace {

SDL_GPUBuffer* create_gpu_buffer(sdl_backend&            backend,
                                 SDL_GPUBufferUsageFlags usage, Uint32 size)
{
    SDL_GPUBufferCreateInfo info{};
    info.usage = usage;
    info.size  = size;
    return backend.create_buffer(info);
}

}  // namespace

bool frame_state_init(sdl_backend& backend, frame_state& frame,
                      const frame_config& config)
{
    // At least one: a zero-sized buffer is rejected by some backends, and an
    // empty scene is a perfectly valid thing to render.
    frame.max_draws = config.max_draws > 0 ? config.max_draws : 1;

    const Uint32 object_bytes =
        static_cast<Uint32>(frame.max_draws * sizeof(object_constants));
    const Uint32 indirect_bytes = static_cast<Uint32>(
        frame.max_draws * sizeof(SDL_GPUIndexedIndirectDrawCommand));

    frame.object_buffer = create_gpu_buffer(
        backend, SDL_GPU_BUFFERUSAGE_GRAPHICS_STORAGE_READ, object_bytes);
    frame.indirect_buffer = create_gpu_buffer(
        backend, SDL_GPU_BUFFERUSAGE_INDIRECT, indirect_bytes);

    // Room for both streams plus the alignment padding between them.
    const bool arena_ok = upload_arena_init(
        backend, frame.uploads,
        object_bytes + indirect_bytes + 2 * UPLOAD_ALIGNMENT);

    if (!frame.object_buffer || !frame.indirect_buffer || !arena_ok) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                     "frame_state_init: failed to create buffers: %s",
                     SDL_GetError());
        frame_state_shutdown(backend, frame);
        return false;
    }
    return true;
}

void frame_state_shutdown(sdl_backend& backend, frame_state& frame)
{
    upload_arena_shutdown(backend, frame.uploads);
    if (frame.object_buffer)
        backend.release_buffer(frame.object_buffer);
    if (frame.indirect_buffer)
        backend.release_buffer(frame.indirect_buffer);
    frame = {};
}

draw_list frame_state_begin(sdl_backend& backend, frame_state& frame)
{
    upload_arena_begin(backend, frame.uploads);

    draw_list draws;
    draws.commands = upload_arena_alloc<SDL_GPUIndexedIndirectDrawCommand>(
        frame.uploads, frame.max_draws);
    draws.constants =
        upload_arena_alloc<object_constants>(frame.uploads, frame.max_draws);

    // Both or neither, so draw_list_remaining can trust either capacity.
    if (!draws.commands.data || !draws.constants.data)
        draws = {};
    return draws;
}

void frame_state_upload(frame_state& frame, const draw_list& draws)
{
    upload_arena_copy(frame.uploads, draws.constants, draws.count,
                      frame.object_buffer);
    upload_arena_copy(frame.uploads, draws.commands, draws.count,
                      frame.indirect_buffer);
}

bool draw_list_push(draw_list& draws, const gpu_mesh& mesh,
                    const mesh_primitive&   primitive,
                    const object_constants& constants)
{
    if (draw_list_remaining(draws) == 0)
        return false;

    const uint32_t draw_id = draws.count++;

    SDL_GPUIndexedIndirectDrawCommand& command = draws.commands.data[draw_id];
    command.num_indices    = primitive.index_count;
    command.num_instances  = 1;
    command.first_index    = mesh.base_index + primitive.first_index;
    command.vertex_offset  = static_cast<Sint32>(mesh.base_vertex);
    command.first_instance = draw_id;

    draws.constants.data[draw_id] = constants;
    return true;
}

}  // namespace lumi
