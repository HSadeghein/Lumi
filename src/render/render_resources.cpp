#include "render/render_resources.hpp"

#include <cstring>

namespace lumi {

render_resources::render_resources(sdl_backend& backend) : backend_(backend) {}

render_resources::~render_resources()
{
    for (auto& [name, tex] : textures_)
        backend_.release_texture(tex);
    textures_.clear();

    for (auto& [name, shader] : shaders_)
        backend_.release_shader(shader);
    shaders_.clear();

    for (auto& [name, mesh] : meshes_) {
        backend_.release_buffer(mesh.vertex_buffer);
        backend_.release_buffer(mesh.index_buffer);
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

    SDL_GPUTextureCreateInfo texture_info{};
    texture_info.type                 = SDL_GPU_TEXTURETYPE_2D;
    texture_info.format               = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
    texture_info.usage                = SDL_GPU_TEXTUREUSAGE_SAMPLER;
    texture_info.width                = td->width();
    texture_info.height               = td->height();
    texture_info.layer_count_or_depth = 1;
    texture_info.num_levels           = 1;

    SDL_GPUTexture* texture = backend_.create_texture(texture_info);
    if (!texture) {
        SDL_LogError(
            SDL_LOG_CATEGORY_APPLICATION,
            "render_resources: create_texture failed for '%s': %s",
            name.c_str(), SDL_GetError());
        return nullptr;
    }

    const Uint32 data_size = td->width() * td->height() * 4;

    SDL_GPUTransferBufferCreateInfo transfer_info{};
    transfer_info.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
    transfer_info.size  = data_size;

    SDL_GPUTransferBuffer* transfer_buffer =
        backend_.create_transfer_buffer(transfer_info);
    if (!transfer_buffer) {
        SDL_LogError(
            SDL_LOG_CATEGORY_APPLICATION,
            "render_resources: create_transfer_buffer failed for '%s': %s",
            name.c_str(), SDL_GetError());
        backend_.release_texture(texture);
        return nullptr;
    }

    void* mapped = backend_.map_transfer_buffer(transfer_buffer, false);
    std::memcpy(mapped, td->pixels().data(), data_size);
    backend_.unmap_transfer_buffer(transfer_buffer);

    SDL_GPUCommandBuffer* cmd_buf   = backend_.acquire_command_buffer();
    SDL_GPUCopyPass*      copy_pass = backend_.begin_copy_pass(cmd_buf);

    SDL_GPUTextureTransferInfo source{};
    source.transfer_buffer = transfer_buffer;
    source.offset          = 0;

    SDL_GPUTextureRegion destination{};
    destination.texture = texture;
    destination.w       = td->width();
    destination.h       = td->height();
    destination.d       = 1;

    backend_.upload_to_texture(copy_pass, source, destination, false);
    backend_.end_copy_pass(copy_pass);
    backend_.submit_command_buffer(cmd_buf);

    backend_.release_transfer_buffer(transfer_buffer);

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
    mesh.vertex_buffer = backend_.create_buffer(vertex_info);
    mesh.index_buffer  = backend_.create_buffer(index_info);

    // Both buffers ride in on one transfer buffer, vertices first.
    SDL_GPUTransferBufferCreateInfo transfer_info{};
    transfer_info.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
    transfer_info.size  = vertex_bytes + index_bytes;

    SDL_GPUTransferBuffer* transfer_buffer =
        backend_.create_transfer_buffer(transfer_info);

    if (!mesh.vertex_buffer || !mesh.index_buffer || !transfer_buffer) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                     "render_resources: buffer creation failed for mesh "
                     "'%s': %s",
                     name.c_str(), SDL_GetError());
        if (mesh.vertex_buffer)
            backend_.release_buffer(mesh.vertex_buffer);
        if (mesh.index_buffer)
            backend_.release_buffer(mesh.index_buffer);
        if (transfer_buffer)
            backend_.release_transfer_buffer(transfer_buffer);
        return nullptr;
    }

    uint8_t* mapped = static_cast<uint8_t*>(
        backend_.map_transfer_buffer(transfer_buffer, false));
    std::memcpy(mapped, md->vertices().data(), vertex_bytes);
    std::memcpy(mapped + vertex_bytes, md->indices().data(), index_bytes);
    backend_.unmap_transfer_buffer(transfer_buffer);

    SDL_GPUCommandBuffer* cmd_buf   = backend_.acquire_command_buffer();
    SDL_GPUCopyPass*      copy_pass = backend_.begin_copy_pass(cmd_buf);

    SDL_GPUTransferBufferLocation vertex_source{};
    vertex_source.transfer_buffer = transfer_buffer;
    vertex_source.offset          = 0;

    SDL_GPUBufferRegion vertex_destination{};
    vertex_destination.buffer = mesh.vertex_buffer;
    vertex_destination.offset = 0;
    vertex_destination.size   = vertex_bytes;

    backend_.upload_to_buffer(copy_pass, vertex_source, vertex_destination,
                              false);

    SDL_GPUTransferBufferLocation index_source{};
    index_source.transfer_buffer = transfer_buffer;
    index_source.offset          = vertex_bytes;

    SDL_GPUBufferRegion index_destination{};
    index_destination.buffer = mesh.index_buffer;
    index_destination.offset = 0;
    index_destination.size   = index_bytes;

    backend_.upload_to_buffer(copy_pass, index_source, index_destination,
                              false);
    backend_.end_copy_pass(copy_pass);
    backend_.submit_command_buffer(cmd_buf);

    backend_.release_transfer_buffer(transfer_buffer);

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

    SDL_GPUShader* shader = backend_.create_shader(info);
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
