#include "render/RenderResources.hpp"

#include <SDL3/SDL_log.h>

#include <cstring>

namespace render {

RenderResources::RenderResources(SDL_GPUDevice* device) : m_gpuDevice(device) {}

RenderResources::~RenderResources()
{
    for (auto& [name, tex] : m_textures)
        SDL_ReleaseGPUTexture(m_gpuDevice, tex);
    m_textures.clear();

    for (auto& [name, shader] : m_shaders)
        SDL_ReleaseGPUShader(m_gpuDevice, shader);
    m_shaders.clear();
}

SDL_GPUTexture* RenderResources::GetOrUploadTexture(assets::Assets&    assets,
                                                    const std::string& name)
{
    auto it = m_textures.find(name);
    if (it != m_textures.end())
        return it->second;

    const assets::TextureData* td = assets.GetTexture(name);
    if (!td || !td->IsValid()) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                     "RenderResources: texture '%s' not found in assets",
                     name.c_str());
        return nullptr;
    }

    SDL_GPUTextureCreateInfo textureInfo{};
    textureInfo.type                 = SDL_GPU_TEXTURETYPE_2D;
    textureInfo.format               = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
    textureInfo.usage                = SDL_GPU_TEXTUREUSAGE_SAMPLER;
    textureInfo.width                = td->Width();
    textureInfo.height               = td->Height();
    textureInfo.layer_count_or_depth = 1;
    textureInfo.num_levels           = 1;

    SDL_GPUTexture* texture = SDL_CreateGPUTexture(m_gpuDevice, &textureInfo);
    if (!texture) {
        SDL_LogError(
            SDL_LOG_CATEGORY_APPLICATION,
            "RenderResources: SDL_CreateGPUTexture failed for '%s': %s",
            name.c_str(), SDL_GetError());
        return nullptr;
    }

    const Uint32 dataSize = td->Width() * td->Height() * 4;

    SDL_GPUTransferBufferCreateInfo transferInfo{};
    transferInfo.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
    transferInfo.size  = dataSize;

    SDL_GPUTransferBuffer* transferBuffer =
        SDL_CreateGPUTransferBuffer(m_gpuDevice, &transferInfo);
    if (!transferBuffer) {
        SDL_LogError(
            SDL_LOG_CATEGORY_APPLICATION,
            "RenderResources: SDL_CreateGPUTransferBuffer failed for '%s': %s",
            name.c_str(), SDL_GetError());
        SDL_ReleaseGPUTexture(m_gpuDevice, texture);
        return nullptr;
    }

    void* mapped = SDL_MapGPUTransferBuffer(m_gpuDevice, transferBuffer, false);
    std::memcpy(mapped, td->Pixels().data(), dataSize);
    SDL_UnmapGPUTransferBuffer(m_gpuDevice, transferBuffer);

    SDL_GPUCommandBuffer* cmdBuf   = SDL_AcquireGPUCommandBuffer(m_gpuDevice);
    SDL_GPUCopyPass*      copyPass = SDL_BeginGPUCopyPass(cmdBuf);

    SDL_GPUTextureTransferInfo source{};
    source.transfer_buffer = transferBuffer;
    source.offset          = 0;

    SDL_GPUTextureRegion destination{};
    destination.texture = texture;
    destination.w       = td->Width();
    destination.h       = td->Height();
    destination.d       = 1;

    SDL_UploadToGPUTexture(copyPass, &source, &destination, false);
    SDL_EndGPUCopyPass(copyPass);
    SDL_SubmitGPUCommandBuffer(cmdBuf);

    SDL_ReleaseGPUTransferBuffer(m_gpuDevice, transferBuffer);

    m_textures[name] = texture;
    return texture;
}

SDL_GPUShader* RenderResources::GetOrUploadShader(assets::Assets&    assets,
                                                  const std::string& name,
                                                  const ShaderUploadDesc& desc)
{
    auto it = m_shaders.find(name);
    if (it != m_shaders.end())
        return it->second;

    if (!m_gpuDevice) {
        SDL_LogError(
            SDL_LOG_CATEGORY_APPLICATION,
            "RenderResources: gpuDevice not set, cannot upload shader '%s'",
            name.c_str());
        return nullptr;
    }

    const assets::ShaderData* sd = assets.GetShader(name);
    if (!sd || !sd->IsValid()) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                     "RenderResources: shader '%s' not found in assets",
                     name.c_str());
        return nullptr;
    }

    SDL_GPUShaderCreateInfo info{};
    info.code                = sd->Bytecode().data();
    info.code_size           = sd->Bytecode().size();
    info.entrypoint          = desc.entryPoint;
    info.format              = desc.format;
    info.stage               = desc.stage;
    info.num_samplers        = desc.samplerCount;
    info.num_uniform_buffers = desc.uniformBuffers;

    SDL_GPUShader* shader = SDL_CreateGPUShader(m_gpuDevice, &info);
    if (!shader) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                     "RenderResources: SDL_CreateGPUShader failed for '%s': %s",
                     name.c_str(), SDL_GetError());
        return nullptr;
    }

    m_shaders[name] = shader;
    return shader;
}

}  // namespace render
