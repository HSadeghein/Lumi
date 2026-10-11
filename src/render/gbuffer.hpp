#pragma once

#include <cstdint>
#include <optional>

#include "render/gpu_resource.hpp"
#include "render/vulkan_backend.hpp"

namespace lumi {

// Colour target slots, in the order every geometry pipeline declares them and
// its fragment stage writes them (SV_Target0..3, see shared/gbuffer_layout.h).
constexpr uint32_t GBUFFER_ALBEDO_TARGET      = 0;
constexpr uint32_t GBUFFER_EMISSIVE_TARGET    = 1;
constexpr uint32_t GBUFFER_MATERIAL_TARGET    = 2;
constexpr uint32_t GBUFFER_NORMAL_TARGET      = 3;
constexpr uint32_t GBUFFER_COLOR_TARGET_COUNT = 4;

// Surface colour, linear. 8 bits is plenty for a colour that is multiplied by
// lighting rather than being light itself - as long as it is stored sRGB
// encoded: the GPU encodes on write and decodes on read, so shaders see linear
// values while the dark tones keep their precision. a: unused.
constexpr VkFormat GBUFFER_ALBEDO_FORMAT = VK_FORMAT_R8G8B8A8_SRGB;
// Emitted radiance. Half floats, since emissive is light and may exceed 1.
constexpr VkFormat GBUFFER_EMISSIVE_FORMAT = VK_FORMAT_R16G16B16A16_SFLOAT;
// One MATERIAL_ID_* per pixel, stored as id / 255. UNORM rather than R8_UINT
// because the shaders sample it with a float sampler, and later passes
// must sample it; the encoding is exact, see shared/gbuffer_layout.h.
constexpr VkFormat GBUFFER_MATERIAL_FORMAT = VK_FORMAT_R8_UNORM;
// World-space normal, each axis mapped from [-1, 1] to [0, 1]. Ten bits per
// axis is plenty for diffuse lighting. a: unused.
constexpr VkFormat GBUFFER_NORMAL_FORMAT = VK_FORMAT_A2B10G10R10_UNORM_PACK32;

// The lit scene the composite pass writes and the post pass tonemaps: linear
// HDR, so light brighter than 1 survives until the tonemapper. a: unused.
// Not a G-buffer target in the strict sense, but it is screen-sized and
// recreated with them, so it lives here.
constexpr VkFormat SCENE_COLOR_FORMAT = VK_FORMAT_R16G16B16A16_SFLOAT;

// The per-pixel surface data the geometry pass writes and later passes read.
// Every target is created with SAMPLER usage as well as target usage, and all
// are the size of the window.
//
// RAII: owns the five target textures. Rule of zero.
class gbuffer {
   public:
    // Picks the depth format and creates every target at width x height.
    // Returns empty if the device has no sampleable depth format or any
    // allocation failed.
    [[nodiscard]] static std::optional<gbuffer> create(vulkan_backend& backend,
                                                       uint32_t        width,
                                                       uint32_t        height);

    // Recreates every target at width x height if that differs from their
    // current size; a no-op otherwise. Returns false if the recreation
    // failed, leaving no targets, so the next call tries again.
    [[nodiscard]] bool resize(vulkan_backend& backend, uint32_t width,
                              uint32_t height);

    vk_texture* albedo() const { return m_albedo.get(); }
    vk_texture* emissive() const { return m_emissive.get(); }
    vk_texture* material() const { return m_material.get(); }
    vk_texture* normal() const { return m_normal.get(); }
    vk_texture* scene() const { return m_scene.get(); }
    vk_texture* depth() const { return m_depth.get(); }
    VkFormat    depth_format() const { return m_depth_format; }

   private:
    gbuffer() = default;
    bool create_targets(vulkan_backend& backend, uint32_t width,
                        uint32_t height);

    gpu_texture m_albedo;
    gpu_texture m_emissive;
    gpu_texture m_material;
    gpu_texture m_normal;
    gpu_texture m_scene;
    gpu_texture m_depth;
    VkFormat    m_depth_format = VK_FORMAT_UNDEFINED;
    uint32_t    m_width        = 0;
    uint32_t    m_height       = 0;
};

}  // namespace lumi
