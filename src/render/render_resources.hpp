#pragma once

#include <cstdint>
#include <string>
#include <unordered_map>

#include "assets/assets.hpp"
#include "render/sdl_backend.hpp"

namespace lumi {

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

    // Uploads shader from assets on first call; returns cached handle after that.
    SDL_GPUShader* get_or_upload_shader(assets&                   asset_store,
                                        const std::string&        name,
                                        const shader_upload_desc& desc);

   private:
    sdl_backend& backend_;

    std::unordered_map<std::string, SDL_GPUTexture*> textures_;
    std::unordered_map<std::string, SDL_GPUShader*>  shaders_;
};

}  // namespace lumi
