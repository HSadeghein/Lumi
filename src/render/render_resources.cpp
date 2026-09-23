#include "render/render_resources.hpp"

#include <utility>
#include <vector>

#include "render/gpu_upload.hpp"

namespace lumi {

namespace {

// One face of the unit cube: four corners wound counter-clockwise when viewed
// from outside, the outward normal, and the brightness that stands in for
// lighting when the cube is drawn unlit, so the top/front/side faces stay
// visually distinct even under a flat camera angle.
struct unit_box_face {
    float3 corners[4];
    float3 normal;
    float  brightness;
};

constexpr uint32_t UNIT_BOX_FACE_COUNT = 6;

constexpr unit_box_face UNIT_BOX_FACES[UNIT_BOX_FACE_COUNT] = {
    // Top (+Y): brightest, this is what a near-overhead-tilted camera sees most of.
    {{{0, 1, 0}, {1, 1, 0}, {1, 1, 1}, {0, 1, 1}}, {0, 1, 0}, 1.0f},
    // Front (-Z, faces the camera): nearly full brightness, the "2D sprite" face.
    {{{0, 0, 0}, {1, 0, 0}, {1, 1, 0}, {0, 1, 0}}, {0, 0, -1}, 0.9f},
    // Back (+Z): darkest of the visible faces.
    {{{1, 0, 1}, {0, 0, 1}, {0, 1, 1}, {1, 1, 1}}, {0, 0, 1}, 0.55f},
    // Left (-X).
    {{{0, 0, 1}, {0, 0, 0}, {0, 1, 0}, {0, 1, 1}}, {-1, 0, 0}, 0.7f},
    // Right (+X).
    {{{1, 0, 0}, {1, 0, 1}, {1, 1, 1}, {1, 1, 0}}, {1, 0, 0}, 0.7f},
    // Bottom (-Y): never visible from above, kept dark.
    {{{0, 0, 1}, {1, 0, 1}, {1, 0, 0}, {0, 0, 0}}, {0, -1, 0}, 0.4f},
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
            vertex.color[0] = face.brightness;
            vertex.color[1] = face.brightness;
            vertex.color[2] = face.brightness;
            vertex.color[3] = 1.0f;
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

render_resources::render_resources(sdl_backend& backend,
                                   uint32_t     vertex_capacity,
                                   uint32_t     index_capacity)
    // The unit box always lives in the arena, which also keeps both buffers
    // non-empty: a 0-byte buffer is rejected by some backends.
    : m_backend(backend),
      m_vertex_capacity(vertex_capacity + UNIT_BOX_VERTEX_COUNT),
      m_index_capacity(index_capacity + UNIT_BOX_INDEX_COUNT)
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

    if (!m_vertex_arena || !m_index_arena) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                     "render_resources: failed to create mesh arenas: %s",
                     SDL_GetError());
        return;
    }

    upload_mesh(make_unit_box_mesh(), m_unit_box);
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

    if (!upload_mesh(*md, m_meshes[handle])) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                     "render_resources: mesh arenas exhausted uploading mesh "
                     "handle %u",
                     handle);
        return nullptr;
    }
    return &m_meshes[handle];
}

bool render_resources::upload_mesh(const mesh_data& data, gpu_mesh& out)
{
    const uint32_t vertex_count = static_cast<uint32_t>(data.vertices().size());
    const uint32_t index_count  = static_cast<uint32_t>(data.indices().size());

    if (m_vertex_cursor + vertex_count > m_vertex_capacity ||
        m_index_cursor + index_count > m_index_capacity)
        return false;

    SDL_GPUDevice* device = m_backend.device();

    const Uint32 vertex_bytes =
        static_cast<Uint32>(vertex_count * sizeof(mesh_vertex));
    const Uint32 index_bytes =
        static_cast<Uint32>(index_count * sizeof(uint32_t));

    upload_to_gpu_buffer(
        device, m_vertex_arena, data.vertices().data(), vertex_bytes,
        static_cast<Uint32>(m_vertex_cursor * sizeof(mesh_vertex)));
    upload_to_gpu_buffer(
        device, m_index_arena, data.indices().data(), index_bytes,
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
