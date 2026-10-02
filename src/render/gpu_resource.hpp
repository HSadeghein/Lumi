#pragma once

#include <utility>

#include <SDL3/SDL.h>

namespace lumi {

// Owns one SDL_GPU object and releases it when destroyed: the RAII building
// block every renderer class is made of. Holding these as members is what
// lets those classes follow the rule of zero (no destructor, no move
// operations of their own; see CLAUDE.md).
//
// Move-only. Keeps the raw SDL_GPUDevice* it was created on, never a pointer
// to the sdl_backend wrapper, so the owning class can be moved freely.
// Releasing is safe with a frame still in flight: SDL defers destruction
// until no command buffer references the object.
template <typename T, void (*RELEASE)(SDL_GPUDevice*, T*)>
class gpu_resource {
   public:
    gpu_resource() = default;
    gpu_resource(SDL_GPUDevice* device, T* resource)
        : m_device(device), m_resource(resource)
    {}

    gpu_resource(const gpu_resource&)            = delete;
    gpu_resource& operator=(const gpu_resource&) = delete;

    gpu_resource(gpu_resource&& other) noexcept
        : m_device(other.m_device),
          m_resource(std::exchange(other.m_resource, nullptr))
    {}
    gpu_resource& operator=(gpu_resource&& other) noexcept
    {
        if (this != &other) {
            reset();
            m_device   = other.m_device;
            m_resource = std::exchange(other.m_resource, nullptr);
        }
        return *this;
    }

    ~gpu_resource() { reset(); }

    // Releases the object now, leaving this empty.
    void reset()
    {
        if (m_resource)
            RELEASE(m_device, m_resource);
        m_resource = nullptr;
    }

    [[nodiscard]] T* get() const { return m_resource; }
    explicit         operator bool() const { return m_resource != nullptr; }

   private:
    SDL_GPUDevice* m_device   = nullptr;
    T*             m_resource = nullptr;
};

using gpu_buffer = gpu_resource<SDL_GPUBuffer, SDL_ReleaseGPUBuffer>;
using gpu_transfer_buffer =
    gpu_resource<SDL_GPUTransferBuffer, SDL_ReleaseGPUTransferBuffer>;
using gpu_texture = gpu_resource<SDL_GPUTexture, SDL_ReleaseGPUTexture>;
using gpu_sampler = gpu_resource<SDL_GPUSampler, SDL_ReleaseGPUSampler>;
using gpu_shader  = gpu_resource<SDL_GPUShader, SDL_ReleaseGPUShader>;
using gpu_graphics_pipeline =
    gpu_resource<SDL_GPUGraphicsPipeline, SDL_ReleaseGPUGraphicsPipeline>;
using gpu_compute_pipeline =
    gpu_resource<SDL_GPUComputePipeline, SDL_ReleaseGPUComputePipeline>;

}  // namespace lumi
