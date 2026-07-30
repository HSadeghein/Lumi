#pragma once

#include <SDL3/SDL.h>
#include <cstdint>
#include <string>
#include <unordered_map>

#include "assets/Assets.hpp"

namespace render {

class RenderResources {
   public:
    // All GPU-side binding metadata lives here, not in Assets.
    struct ShaderUploadDesc {
        SDL_GPUShaderStage  stage          = SDL_GPU_SHADERSTAGE_VERTEX;
        SDL_GPUShaderFormat format         = SDL_GPU_SHADERFORMAT_SPIRV;
        const char*         entryPoint     = "main";
        uint32_t            samplerCount   = 0;
        uint32_t            uniformBuffers = 0;
    };

    explicit RenderResources(SDL_GPUDevice* device);
    ~RenderResources();

    RenderResources(const RenderResources&)            = delete;
    RenderResources& operator=(const RenderResources&) = delete;

    // Uploads texture from assets on first call; returns cached handle after that.
    SDL_GPUTexture* GetOrUploadTexture(assets::Assets&    assets,
                                       const std::string& name);

    // Uploads shader from assets on first call; returns cached handle after that.
    SDL_GPUShader* GetOrUploadShader(assets::Assets&         assets,
                                     const std::string&      name,
                                     const ShaderUploadDesc& desc);

   private:
    SDL_GPUDevice* m_gpuDevice = nullptr;

    std::unordered_map<std::string, SDL_GPUTexture*> m_textures;
    std::unordered_map<std::string, SDL_GPUShader*>  m_shaders;
};

}  // namespace render
