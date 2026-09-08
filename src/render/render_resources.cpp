#include "render/render_resources.hpp"

#include "render/gpu_upload.hpp"

namespace lumi {

render_resources::render_resources(sdl_backend& backend,
                                   uint32_t     vertex_capacity,
                                   uint32_t     index_capacity)
    // At least 1 either way: a 0-byte buffer is rejected by some backends, and
    // this only happens when every static mesh failed to load, which already
    // falls back to drawing boxes instead — the arena just goes unused.
    : m_backend(backend),
      m_vertex_capacity(vertex_capacity > 0 ? vertex_capacity : 1),
      m_index_capacity(index_capacity > 0 ? index_capacity : 1)
{
    SDL_GPUDevice* device = m_backend.device();

    SDL_GPUBufferCreateInfo vertex_arena_info{};
    vertex_arena_info.usage = SDL_GPU_BUFFERUSAGE_VERTEX;
    vertex_arena_info.size =
        static_cast<Uint32>(m_vertex_capacity * sizeof(mesh_vertex));
    m_vertex_arena = SDL_CreateGPUBuffer(device, &vertex_arena_info);

    SDL_GPUBufferCreateInfo index_arena_info{};
    index_arena_info.usage = SDL_GPU_BUFFERUSAGE_INDEX;
    index_arena_info.size =
        static_cast<Uint32>(m_index_capacity * sizeof(uint32_t));
    m_index_arena = SDL_CreateGPUBuffer(device, &index_arena_info);

    if (!m_vertex_arena || !m_index_arena)
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                     "render_resources: failed to create mesh arenas: %s",
                     SDL_GetError());
}

render_resources::~render_resources()
{
    SDL_GPUDevice* device = m_backend.device();

    for (SDL_GPUTexture* tex : m_textures)
        if (tex)
            SDL_ReleaseGPUTexture(device, tex);

    for (SDL_GPUShader* shader : m_shaders)
        if (shader)
            SDL_ReleaseGPUShader(device, shader);

    if (m_vertex_arena)
        SDL_ReleaseGPUBuffer(device, m_vertex_arena);
    if (m_index_arena)
        SDL_ReleaseGPUBuffer(device, m_index_arena);
}

SDL_GPUTexture* render_resources::get_or_upload_texture(assets& asset_store,
                                                        texture_handle handle)
{
    if (handle >= m_textures.size())
        return nullptr;
    if (m_textures[handle])
        return m_textures[handle];

    const texture_data* td = asset_store.get_texture(handle);
    if (!td || !td->is_valid()) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                     "render_resources: texture handle %u not found in assets",
                     handle);
        return nullptr;
    }

    SDL_GPUDevice* device = m_backend.device();

    SDL_GPUTextureCreateInfo texture_info{};
    texture_info.type                 = SDL_GPU_TEXTURETYPE_2D;
    texture_info.format               = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
    texture_info.usage                = SDL_GPU_TEXTUREUSAGE_SAMPLER;
    texture_info.width                = td->width();
    texture_info.height               = td->height();
    texture_info.layer_count_or_depth = 1;
    texture_info.num_levels           = 1;

    SDL_GPUTexture* texture = SDL_CreateGPUTexture(device, &texture_info);
    if (!texture) {
        SDL_LogError(
            SDL_LOG_CATEGORY_APPLICATION,
            "render_resources: create_texture failed for handle %u: %s", handle,
            SDL_GetError());
        return nullptr;
    }

    upload_to_gpu_texture_rgba8(device, texture, td->width(), td->height(),
                                td->pixels().data());

    m_textures[handle] = texture;
    return texture;
}

const gpu_mesh* render_resources::get_or_upload_mesh(assets&     asset_store,
                                                     mesh_handle handle)
{
    if (handle >= m_meshes.size())
        return nullptr;
    if (m_meshes[handle].vertex_count > 0)
        return &m_meshes[handle];

    const mesh_data* md = asset_store.get_mesh(handle);
    if (!md || !md->is_valid()) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                     "render_resources: mesh handle %u not found in assets",
                     handle);
        return nullptr;
    }

    SDL_GPUDevice* device = m_backend.device();

    const uint32_t vertex_count = static_cast<uint32_t>(md->vertices().size());
    const uint32_t index_count  = static_cast<uint32_t>(md->indices().size());

    if (m_vertex_cursor + vertex_count > m_vertex_capacity ||
        m_index_cursor + index_count > m_index_capacity) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                     "render_resources: mesh arenas exhausted uploading mesh "
                     "handle %u",
                     handle);
        return nullptr;
    }

    const Uint32 vertex_bytes =
        static_cast<Uint32>(vertex_count * sizeof(mesh_vertex));
    const Uint32 index_bytes =
        static_cast<Uint32>(index_count * sizeof(uint32_t));

    upload_to_gpu_buffer(
        device, m_vertex_arena, md->vertices().data(), vertex_bytes,
        static_cast<Uint32>(m_vertex_cursor * sizeof(mesh_vertex)));
    upload_to_gpu_buffer(
        device, m_index_arena, md->indices().data(), index_bytes,
        static_cast<Uint32>(m_index_cursor * sizeof(uint32_t)));

    gpu_mesh mesh;
    mesh.base_vertex  = m_vertex_cursor;
    mesh.base_index   = m_index_cursor;
    mesh.vertex_count = vertex_count;
    mesh.index_count  = index_count;
    mesh.primitives   = md->primitives();
    mesh.materials    = md->materials();
    mesh.bounds_min   = md->bounds_min();
    mesh.bounds_max   = md->bounds_max();

    m_vertex_cursor += vertex_count;
    m_index_cursor += index_count;

    m_meshes[handle] = std::move(mesh);
    return &m_meshes[handle];
}

SDL_GPUShader* render_resources::get_or_upload_shader(
    assets& asset_store, shader_handle handle, const shader_upload_desc& desc)
{
    if (handle >= m_shaders.size())
        return nullptr;
    if (m_shaders[handle])
        return m_shaders[handle];

    const shader_data* sd = asset_store.get_shader(handle);
    if (!sd || !sd->is_valid()) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                     "render_resources: shader handle %u not found in assets",
                     handle);
        return nullptr;
    }

    SDL_GPUShaderCreateInfo info{};
    info.code                = sd->bytecode().data();
    info.code_size           = sd->bytecode().size();
    info.entrypoint          = desc.entry_point;
    info.format              = desc.format;
    info.stage               = desc.stage;
    info.num_samplers        = desc.sampler_count;
    info.num_uniform_buffers = desc.uniform_buffers;

    SDL_GPUShader* shader = SDL_CreateGPUShader(m_backend.device(), &info);
    if (!shader) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                     "render_resources: create_shader failed for handle %u: %s",
                     handle, SDL_GetError());
        return nullptr;
    }

    m_shaders[handle] = shader;
    return shader;
}

}  // namespace lumi
