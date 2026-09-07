#include "render/render_resources.hpp"

#include "render/gpu_upload.hpp"

namespace lumi {

render_resources::render_resources(sdl_backend& backend) : backend_(backend) {}

render_resources::~render_resources()
{
    SDL_GPUDevice* device = backend_.device();

    for (auto& [name, tex] : textures_)
        SDL_ReleaseGPUTexture(device, tex);
    textures_.clear();

    for (auto& [name, shader] : shaders_)
        SDL_ReleaseGPUShader(device, shader);
    shaders_.clear();

    for (auto& [name, mesh] : meshes_) {
        SDL_ReleaseGPUBuffer(device, mesh.vertex_buffer);
        SDL_ReleaseGPUBuffer(device, mesh.index_buffer);
    }
    meshes_.clear();
}

SDL_GPUTexture* render_resources::get_or_upload_texture(
    assets& asset_store, const std::string& name)
{
    auto it = textures_.find(name);
    if (it != textures_.end())
        return it->second;

    const texture_data* td = asset_store.get_texture(name);
    if (!td || !td->is_valid()) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                     "render_resources: texture '%s' not found in assets",
                     name.c_str());
        return nullptr;
    }

    SDL_GPUDevice* device = backend_.device();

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
            "render_resources: create_texture failed for '%s': %s",
            name.c_str(), SDL_GetError());
        return nullptr;
    }

    upload_to_gpu_texture_rgba8(device, texture, td->width(), td->height(),
                                td->pixels().data());

    textures_[name] = texture;
    return texture;
}

const gpu_mesh* render_resources::get_or_upload_mesh(assets& asset_store,
                                                     const std::string& name)
{
    auto it = meshes_.find(name);
    if (it != meshes_.end())
        return &it->second;

    const mesh_data* md = asset_store.get_mesh(name);
    if (!md || !md->is_valid()) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                     "render_resources: mesh '%s' not found in assets",
                     name.c_str());
        return nullptr;
    }

    SDL_GPUDevice* device = backend_.device();

    const Uint32 vertex_bytes =
        static_cast<Uint32>(md->vertices().size() * sizeof(mesh_vertex));
    const Uint32 index_bytes =
        static_cast<Uint32>(md->indices().size() * sizeof(uint32_t));

    SDL_GPUBufferCreateInfo vertex_info{};
    vertex_info.usage = SDL_GPU_BUFFERUSAGE_VERTEX;
    vertex_info.size  = vertex_bytes;

    SDL_GPUBufferCreateInfo index_info{};
    index_info.usage = SDL_GPU_BUFFERUSAGE_INDEX;
    index_info.size  = index_bytes;

    gpu_mesh mesh;
    mesh.vertex_buffer = SDL_CreateGPUBuffer(device, &vertex_info);
    mesh.index_buffer  = SDL_CreateGPUBuffer(device, &index_info);

    if (!mesh.vertex_buffer || !mesh.index_buffer) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                     "render_resources: buffer creation failed for mesh "
                     "'%s': %s",
                     name.c_str(), SDL_GetError());
        if (mesh.vertex_buffer)
            SDL_ReleaseGPUBuffer(device, mesh.vertex_buffer);
        if (mesh.index_buffer)
            SDL_ReleaseGPUBuffer(device, mesh.index_buffer);
        return nullptr;
    }

    upload_to_gpu_buffer(device, mesh.vertex_buffer, md->vertices().data(),
                        vertex_bytes);
    upload_to_gpu_buffer(device, mesh.index_buffer, md->indices().data(),
                        index_bytes);

    mesh.vertex_count = static_cast<uint32_t>(md->vertices().size());
    mesh.index_count  = static_cast<uint32_t>(md->indices().size());
    mesh.primitives   = md->primitives();
    mesh.materials    = md->materials();
    mesh.bounds_min   = md->bounds_min();
    mesh.bounds_max   = md->bounds_max();

    return &meshes_.insert_or_assign(name, std::move(mesh)).first->second;
}

SDL_GPUShader* render_resources::get_or_upload_shader(
    assets& asset_store, const std::string& name,
    const shader_upload_desc& desc)
{
    auto it = shaders_.find(name);
    if (it != shaders_.end())
        return it->second;

    const shader_data* sd = asset_store.get_shader(name);
    if (!sd || !sd->is_valid()) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                     "render_resources: shader '%s' not found in assets",
                     name.c_str());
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

    SDL_GPUShader* shader = SDL_CreateGPUShader(backend_.device(), &info);
    if (!shader) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                     "render_resources: create_shader failed for '%s': %s",
                     name.c_str(), SDL_GetError());
        return nullptr;
    }

    shaders_[name] = shader;
    return shader;
}

}  // namespace lumi
