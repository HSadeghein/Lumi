#include "render/gbuffer.hpp"

namespace lumi {

namespace {

// Best first. D32_FLOAT keeps precision for reconstructing position from
// depth, but Vulkan only guarantees one of D32_FLOAT/X8_D24 as a depth
// target, and neither is guaranteed to be sampleable, so D16_UNORM backs
// them both up.
constexpr VkFormat DEPTH_FORMAT_CANDIDATES[] = {
    VK_FORMAT_D32_SFLOAT,
    VK_FORMAT_X8_D24_UNORM_PACK32,
    VK_FORMAT_D16_UNORM,
};

constexpr gpu_texture_usage COLOR_TARGET_USAGE =
    GPU_TEXTUREUSAGE_COLOR_TARGET | GPU_TEXTUREUSAGE_SAMPLER;
constexpr gpu_texture_usage DEPTH_TARGET_USAGE =
    GPU_TEXTUREUSAGE_DEPTH_TARGET | GPU_TEXTUREUSAGE_SAMPLER;

vk_texture* create_target(vulkan_backend& backend, VkFormat format,
                          gpu_texture_usage usage, uint32_t width,
                          uint32_t height, const char* name)
{
    gpu_texture_desc info{};
    info.type   = gpu_texture_type::tex2d;
    info.format = format;
    info.usage  = usage;
    info.width  = width;
    info.height = height;
    info.name   = name;
    return backend.create_texture(info);
}

}  // namespace

std::optional<gbuffer> gbuffer::create(vulkan_backend& backend, uint32_t width,
                                       uint32_t height)
{
    gbuffer targets;
    for (VkFormat format : DEPTH_FORMAT_CANDIDATES) {
        if (backend.texture_supports_format(format, gpu_texture_type::tex2d,
                                            DEPTH_TARGET_USAGE)) {
            targets.m_depth_format = format;
            break;
        }
    }
    if (targets.m_depth_format == VK_FORMAT_UNDEFINED) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                     "gbuffer: device has no sampleable depth format");
        return std::nullopt;
    }

    if (!targets.create_targets(backend, width, height))
        return std::nullopt;
    return targets;
}

bool gbuffer::resize(vulkan_backend& backend, uint32_t width, uint32_t height)
{
    if (m_width == width && m_height == height && m_albedo)
        return true;
    return create_targets(backend, width, height);
}

bool gbuffer::create_targets(vulkan_backend& backend, uint32_t width,
                             uint32_t height)
{
    gpu_device* device = backend.device();
    // Assigning releases the previous targets. Safe with a frame still in
    // flight: the backend defers the destruction until the GPU is done.
    m_albedo   = {device, create_target(backend, GBUFFER_ALBEDO_FORMAT,
                                        COLOR_TARGET_USAGE, width, height,
                                        "gbuffer albedo")};
    m_emissive = {device, create_target(backend, GBUFFER_EMISSIVE_FORMAT,
                                        COLOR_TARGET_USAGE, width, height,
                                        "gbuffer emissive")};
    m_material = {device, create_target(backend, GBUFFER_MATERIAL_FORMAT,
                                        COLOR_TARGET_USAGE, width, height,
                                        "gbuffer material")};
    m_scene    = {device,
                  create_target(backend, SCENE_COLOR_FORMAT, COLOR_TARGET_USAGE,
                                width, height, "scene HDR")};
    m_normal   = {device, create_target(backend, GBUFFER_NORMAL_FORMAT,
                                        COLOR_TARGET_USAGE, width, height,
                                        "gbuffer normal")};
    m_depth = {device,
               create_target(backend, m_depth_format, DEPTH_TARGET_USAGE, width,
                             height, "gbuffer depth")};

    if (!m_albedo || !m_emissive || !m_material || !m_normal || !m_depth ||
        !m_scene) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                     "gbuffer: failed to create %ux%u targets", width, height);
        m_albedo.reset();
        m_emissive.reset();
        m_material.reset();
        m_normal.reset();
        m_scene.reset();
        m_depth.reset();
        m_width  = 0;
        m_height = 0;
        return false;
    }
    m_width  = width;
    m_height = height;
    return true;
}

}  // namespace lumi
