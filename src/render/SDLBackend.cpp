#include "SDLBackend.hpp"

#include <SDL3/SDL.h>
#include "SDL3_shadercross/SDL_shadercross.h"

namespace render {

bool SDLBackend::Init(render::Backend::BackendContext context)
{
    // Nothing to do for now, but this is where we'd initialize SDL_GPU if we were using it.
    SDL_SetHint(SDL_HINT_RENDER_DRIVER, "direct3d11,opengl,software");

    if (!SDL_Init(SDL_INIT_VIDEO)) {
        SDL_Log("SDL_Init failed: %s", SDL_GetError());
        return false;
    }

    m_window = SDL_CreateWindow("SDL3 Platformer Skeleton", context.windowWidth,
                                context.windowHeight, 0);
    if (m_window) {
        SDL_Log("SDL_CreateWindow failed: %s", SDL_GetError());
        return false;
    }

#if 0
    m_renderer = SDL_CreateRenderer(m_window, nullptr);
    if (!m_renderer) {
        SDL_Log("SDL_CreateRenderer failed: %s", SDL_GetError());
        return false;
    }
#endif

    constexpr bool useDebugMode = false;
    m_device = SDL_CreateGPUDevice(SDL_GPU_SHADERFORMAT_SPIRV, useDebugMode,
                                   "TestSDL");
    if (!m_device) {
        SDL_Log("SDL_CreateGPUDevice failed: %s", SDL_GetError());
        return false;
    }
    return true;
}

void SDLBackend::Shutdown()
{
    SDL_DestroyGPUDevice(m_device);
    SDL_DestroyWindow(m_window);
}

bool SDLBackend::CompileHLSL(std::string const& source,
                             std::string const& entryPoint,
                             std::string const& target, void** bytecode,
                             size_t* bytecodeSize)
{

    SDL_ShaderCross_HLSL_Info hlslInfo = {
        .source       = source.c_str(),
        .entrypoint   = entryPoint.c_str(),
        .include_dir  = "",
        .defines      = nullptr,
        .shader_stage = SDL_SHADERCROSS_SHADERSTAGE_COMPUTE,
        .props        = 0};
    SDL_ShaderCross_CompileSPIRVFromHLSL(&hlslInfo, bytecodeSize);
    return true;
}

SDL_GPUComputePipeline* SDLBackend::CreateComputePipeline(
    uint8_t* bytecode, size_t bytecodeSize, std::string const& entryPoint,
    SDL_GPUShaderFormat format, uint32_t samplersCount,
    uint32_t readonlyTexturesCount, uint32_t readOnlyBuffersCount,
    uint32_t rwTexturesCount, uint32_t rwBuffersCount,
    uint32_t uniformBuffersCount, uint32_t threadCountX, uint32_t threadCountY,
    uint32_t threadCountZ)
{
    SDL_GPUComputePipelineCreateInfo createInfo = {
        .code_size                      = bytecodeSize,
        .code                           = bytecode,
        .entrypoint                     = entryPoint.c_str(),
        .format                         = format,
        .num_samplers                   = samplersCount,
        .num_readonly_storage_textures  = readonlyTexturesCount,
        .num_readonly_storage_buffers   = readOnlyBuffersCount,
        .num_readwrite_storage_textures = rwTexturesCount,
        .num_readwrite_storage_buffers  = rwBuffersCount,
        .num_uniform_buffers            = uniformBuffersCount,
        .threadcount_x                  = threadCountX,
        .threadcount_y                  = threadCountY,
        .threadcount_z                  = threadCountZ,
        .props                          = 0};

    return SDL_CreateGPUComputePipeline(m_device, &createInfo);
}

void SDLBackend::BindComputePass(SDL_GPUComputePass*     pass,
                                 SDL_GPUComputePipeline* pipeline,
                                 uint32_t groupCountX, uint32_t groupCountY,
                                 uint32_t groupCountZ)
{
    SDL_BindGPUComputePipeline(pass, pipeline);
    SDL_DispatchGPUCompute(pass, groupCountX, groupCountY, groupCountZ);
    SDL_EndGPUComputePass(pass);
}

};  // namespace render