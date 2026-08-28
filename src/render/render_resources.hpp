#pragma once

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

#include "assets/assets.hpp"
#include "render/sdl_backend.hpp"

namespace lumi {

// A mesh_data uploaded to the GPU: one vertex buffer, one 32-bit index buffer,
// and the primitive ranges to issue draws over. The ranges index into the same
// buffers, so drawing a whole model is one binding plus one indexed draw per
// primitive.
struct gpu_mesh {
    SDL_GPUBuffer*              vertex_buffer = nullptr;
    SDL_GPUBuffer*              index_buffer  = nullptr;
    uint32_t                    vertex_count  = 0;
    uint32_t                    index_count   = 0;
    std::vector<mesh_primitive> primitives;
    // Copied alongside the primitives so a draw can look up its base color
    // without holding on to the mesh_data the buffers came from.
    std::vector<mesh_material>  materials;
    // Bounds of the uploaded vertices, in the model's own units. A caller needs
    // them to scale the model into world space, and cannot read them back off
    // the GPU buffers.
    float3                      bounds_min;
    float3                      bounds_max;
};

class render_resources {
   public:
    // All GPU-side binding metadata lives here, not in assets.
    struct shader_upload_desc {
        SDL_GPUShaderStage  stage           = SDL_GPU_SHADERSTAGE_VERTEX;
        SDL_GPUShaderFormat format          = SDL_GPU_SHADERFORMAT_SPIRV;
        const char*         entry_point     = "main";
        uint32_t            sampler_count   = 0;
        uint32_t            uniform_buffers = 0;
    };

    explicit render_resources(sdl_backend& backend);
    ~render_resources();

    render_resources(const render_resources&)            = delete;
    render_resources& operator=(const render_resources&) = delete;

    // Uploads texture from assets on first call; returns cached handle after that.
    SDL_GPUTexture* get_or_upload_texture(assets&            asset_store,
                                          const std::string& name);

    // Uploads mesh from assets on first call; returns cached handles after that.
    const gpu_mesh* get_or_upload_mesh(assets&            asset_store,
                                       const std::string& name);

    // Uploads shader from assets on first call; returns cached handle after that.
    SDL_GPUShader* get_or_upload_shader(assets&                   asset_store,
                                        const std::string&        name,
                                        const shader_upload_desc& desc);

   private:
    sdl_backend& backend_;

    std::unordered_map<std::string, SDL_GPUTexture*> textures_;
    std::unordered_map<std::string, SDL_GPUShader*>  shaders_;
    std::unordered_map<std::string, gpu_mesh>        meshes_;
};

}  // namespace lumi
