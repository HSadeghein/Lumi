#pragma once

#include <cstdint>
#include <string>
#include "Backend.hpp"
#include "SDL3/SDL_render.h"
#include "SDL3/SDL_video.h"

namespace render {
class SDLBackend : Backend {
   public:
    bool Init(BackendContext context) override;
    void Shutdown() override;

    bool CompileHLSL(std::string const& source, std::string const& entryPoint,
                     std::string const& target, void** bytecode,
                     size_t* bytecodeSize);

    SDL_GPUComputePipeline* CreateComputePipeline(
        uint8_t* bytecode, size_t bytecodeSize, std::string const& entryPoint,
        SDL_GPUShaderFormat format, uint32_t samplersCount,
        uint32_t readonlyTexturesCount, uint32_t readOnlyBuffersCount,
        uint32_t rwTexturesCount, uint32_t rwBuffersCount,
        uint32_t uniformBuffersCount, uint32_t threadCountX,
        uint32_t threadCountY, uint32_t threadCountZ);

    void BindComputePass(SDL_GPUComputePass*     pass,
                         SDL_GPUComputePipeline* pipeline, uint32_t groupCountX,
                         uint32_t groupCountY, uint32_t groupCountZ);

   private:
    SDL_Window* m_window = nullptr;
    // SDL_Renderer* m_renderer = nullptr;
    SDL_GPUDevice* m_device = nullptr;
};
};  // namespace render