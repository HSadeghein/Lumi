#pragma once

#include <utility>

#include "render/gpu.hpp"

namespace lumi {

// Owns one GPU object and releases it when destroyed: the RAII building
// block every renderer class is made of. Holding these as members is what
// lets those classes follow the rule of zero (no destructor, no move
// operations of their own; see CLAUDE.md).
//
// Move-only. Keeps the gpu_device it was created on - the backend's
// heap-allocated device state, which never moves - never a pointer to the
// vulkan_backend wrapper, so the owning class can be moved freely.
// Releasing is safe with a frame still in flight: the device keeps the
// object alive until the GPU has finished every frame that may use it.
template <typename T, void (*RELEASE)(gpu_device*, T*)>
class gpu_resource {
   public:
    gpu_resource() = default;
    gpu_resource(gpu_device* device, T* resource)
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
    gpu_device* m_device   = nullptr;
    T*          m_resource = nullptr;
};

using gpu_buffer  = gpu_resource<vk_buffer, gpu_release_buffer>;
using gpu_texture = gpu_resource<vk_texture, gpu_release_texture>;
using gpu_sampler = gpu_resource<vk_sampler, gpu_release_sampler>;
using gpu_shader  = gpu_resource<vk_shader, gpu_release_shader>;
using gpu_graphics_pipeline =
    gpu_resource<vk_graphics_pipeline, gpu_release_graphics_pipeline>;
using gpu_compute_pipeline =
    gpu_resource<vk_compute_pipeline, gpu_release_compute_pipeline>;
// Transfer buffers are vk_buffers too; the alias says what they are for.
using gpu_transfer_buffer = gpu_buffer;

}  // namespace lumi
