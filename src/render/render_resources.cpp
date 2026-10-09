#include "render/render_resources.hpp"

#include <utility>
#include <vector>

#include "render/gpu_upload.hpp"

namespace lumi {

namespace {

// One face of the unit cube: four corners wound counter-clockwise when viewed
// from outside, and the outward normal. The faces are told apart by lighting,
// which reads the normals, so every vertex is plain white.
struct unit_box_face {
    float3 corners[4];
    float3 normal;
};

constexpr uint32_t UNIT_BOX_FACE_COUNT = 6;

constexpr unit_box_face UNIT_BOX_FACES[UNIT_BOX_FACE_COUNT] = {
    // Top (+Y).
    {{{0, 1, 0}, {1, 1, 0}, {1, 1, 1}, {0, 1, 1}}, {0, 1, 0}},
    // -Z: faces away from the fixed camera, which sits on the +Z side.
    {{{0, 0, 0}, {1, 0, 0}, {1, 1, 0}, {0, 1, 0}}, {0, 0, -1}},
    // +Z: the face the fixed camera looks at.
    {{{1, 0, 1}, {0, 0, 1}, {0, 1, 1}, {1, 1, 1}}, {0, 0, 1}},
    // Left (-X).
    {{{0, 0, 1}, {0, 0, 0}, {0, 1, 0}, {0, 1, 1}}, {-1, 0, 0}},
    // Right (+X).
    {{{1, 0, 0}, {1, 0, 1}, {1, 1, 1}, {1, 1, 0}}, {1, 0, 0}},
    // Bottom (-Y).
    {{{0, 0, 1}, {1, 0, 1}, {1, 0, 0}, {0, 0, 0}}, {0, -1, 0}},
};

constexpr uint32_t UNIT_BOX_VERTEX_COUNT = UNIT_BOX_FACE_COUNT * 4;
constexpr uint32_t UNIT_BOX_INDEX_COUNT  = UNIT_BOX_FACE_COUNT * 6;

mesh_data make_unit_box_mesh()
{
    std::vector<mesh_vertex> vertices;
    std::vector<uint32_t>    indices;
    vertices.reserve(UNIT_BOX_VERTEX_COUNT);
    indices.reserve(UNIT_BOX_INDEX_COUNT);

    for (const unit_box_face& face : UNIT_BOX_FACES) {
        const uint32_t first = static_cast<uint32_t>(vertices.size());
        for (const float3& corner : face.corners) {
            mesh_vertex vertex{};
            vertex.position = corner;
            vertex.normal   = face.normal;
            vertices.push_back(vertex);
        }
        for (uint32_t corner : {0u, 1u, 2u, 0u, 2u, 3u})
            indices.push_back(first + corner);
    }

    std::vector<mesh_primitive> primitives{
        mesh_primitive{0, UNIT_BOX_INDEX_COUNT, -1}};
    return mesh_data(std::move(vertices), std::move(indices),
                     std::move(primitives), {}, float3{0.0f, 0.0f, 0.0f},
                     float3{1.0f, 1.0f, 1.0f});
}

}  // namespace

std::optional<render_resources> render_resources::create(
    sdl_backend& backend, uint32_t vertex_capacity, uint32_t index_capacity)
{
    render_resources resources;
    resources.m_device = backend.device();
    // The unit box always lives in the arena, which also keeps both buffers
    // non-empty: a 0-byte buffer is rejected by some backends.
    resources.m_vertex_capacity = vertex_capacity + UNIT_BOX_VERTEX_COUNT;
    resources.m_index_capacity  = index_capacity + UNIT_BOX_INDEX_COUNT;

    SDL_GPUBufferCreateInfo vertex_arena_info{};
    vertex_arena_info.usage = SDL_GPU_BUFFERUSAGE_VERTEX;
    vertex_arena_info.size =
        static_cast<Uint32>(resources.m_vertex_capacity * sizeof(mesh_vertex));
    resources.m_vertex_arena = {
        resources.m_device,
        SDL_CreateGPUBuffer(resources.m_device, &vertex_arena_info)};

    SDL_GPUBufferCreateInfo index_arena_info{};
    index_arena_info.usage = SDL_GPU_BUFFERUSAGE_INDEX;
    index_arena_info.size =
        static_cast<Uint32>(resources.m_index_capacity * sizeof(uint32_t));
    resources.m_index_arena = {
        resources.m_device,
        SDL_CreateGPUBuffer(resources.m_device, &index_arena_info)};

    if (!resources.m_vertex_arena || !resources.m_index_arena) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                     "render_resources: failed to create mesh arenas: %s",
                     SDL_GetError());
        return std::nullopt;
    }

    resources.upload_mesh(make_unit_box_mesh(), resources.m_unit_box);
    return resources;
}

SDL_GPUTexture* render_resources::get_or_upload_texture(assets& asset_store,
                                                        texture_handle handle)
{
    if (handle.index >= m_textures.size())
        return nullptr;
    if (m_textures[handle.index])
        return m_textures[handle.index].get();

    const texture_data* td = asset_store.get_texture(handle);
    if (!td || !td->is_valid()) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                     "render_resources: texture handle %u not found in assets",
                     handle.index);
        return nullptr;
    }

    SDL_GPUDevice* device = m_device;

    SDL_GPUTextureCreateInfo texture_info{};
    texture_info.type = SDL_GPU_TEXTURETYPE_2D;
    // Every texture so far is colour art, authored in sRGB: the _SRGB format
    // makes sampling return linear values (see shared/color_space.h). A data
    // texture (normals, masks) would need plain UNORM instead.
    texture_info.format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM_SRGB;
    texture_info.usage  = SDL_GPU_TEXTUREUSAGE_SAMPLER;
    texture_info.width  = td->width();
    texture_info.height = td->height();
    texture_info.layer_count_or_depth = 1;
    texture_info.num_levels           = 1;

    SDL_GPUTexture* texture = SDL_CreateGPUTexture(device, &texture_info);
    if (!texture) {
        SDL_LogError(
            SDL_LOG_CATEGORY_APPLICATION,
            "render_resources: create_texture failed for handle %u: %s",
            handle.index, SDL_GetError());
        return nullptr;
    }

    upload_to_gpu_texture_rgba8(device, texture, td->width(), td->height(),
                                td->pixels().data());

    m_textures[handle.index] = {device, texture};
    return texture;
}

const gpu_mesh* render_resources::get_or_upload_mesh(assets&     asset_store,
                                                     mesh_handle handle)
{
    if (handle.index >= m_meshes.size())
        return nullptr;
    if (m_meshes[handle.index].vertex_count > 0)
        return &m_meshes[handle.index];

    const mesh_data* md = asset_store.get_mesh(handle);
    if (!md || !md->is_valid()) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                     "render_resources: mesh handle %u not found in assets",
                     handle.index);
        return nullptr;
    }

    if (!upload_mesh(*md, m_meshes[handle.index])) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                     "render_resources: mesh arenas exhausted uploading mesh "
                     "handle %u",
                     handle.index);
        return nullptr;
    }
    return &m_meshes[handle.index];
}

bool render_resources::upload_mesh(const mesh_data& data, gpu_mesh& out)
{
    const uint32_t vertex_count = static_cast<uint32_t>(data.vertices().size());
    const uint32_t index_count  = static_cast<uint32_t>(data.indices().size());

    if (m_vertex_cursor + vertex_count > m_vertex_capacity ||
        m_index_cursor + index_count > m_index_capacity)
        return false;

    SDL_GPUDevice* device = m_device;

    const Uint32 vertex_bytes =
        static_cast<Uint32>(vertex_count * sizeof(mesh_vertex));
    const Uint32 index_bytes =
        static_cast<Uint32>(index_count * sizeof(uint32_t));

    upload_to_gpu_buffer(
        device, m_vertex_arena.get(), data.vertices().data(), vertex_bytes,
        static_cast<Uint32>(m_vertex_cursor * sizeof(mesh_vertex)));
    upload_to_gpu_buffer(
        device, m_index_arena.get(), data.indices().data(), index_bytes,
        static_cast<Uint32>(m_index_cursor * sizeof(uint32_t)));

    gpu_mesh mesh;
    mesh.base_vertex  = m_vertex_cursor;
    mesh.base_index   = m_index_cursor;
    mesh.vertex_count = vertex_count;
    mesh.index_count  = index_count;
    mesh.primitives   = data.primitives();
    mesh.materials    = data.materials();
    mesh.bounds_min   = data.bounds_min();
    mesh.bounds_max   = data.bounds_max();

    m_vertex_cursor += vertex_count;
    m_index_cursor += index_count;

    out = std::move(mesh);
    return true;
}

SDL_GPUShader* render_resources::get_or_upload_shader(
    assets& asset_store, shader_handle handle, const shader_upload_desc& desc)
{
    if (handle.index >= m_shaders.size())
        return nullptr;
    if (m_shaders[handle.index])
        return m_shaders[handle.index].get();

    const shader_data* sd = asset_store.get_shader(handle);
    if (!sd || !sd->is_valid()) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                     "render_resources: shader handle %u not found in assets",
                     handle.index);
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

    SDL_GPUShader* shader = SDL_CreateGPUShader(m_device, &info);
    if (!shader) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                     "render_resources: create_shader failed for handle %u: %s",
                     handle.index, SDL_GetError());
        return nullptr;
    }

    m_shaders[handle.index] = {m_device, shader};
    return shader;
}

}  // namespace lumi
