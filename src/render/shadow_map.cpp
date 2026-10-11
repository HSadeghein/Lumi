#include "render/shadow_map.hpp"

#include <utility>

namespace lumi {

namespace {

// Cheapest first; see the class comment for why 16 bits is enough.
constexpr VkFormat SHADOW_FORMAT_CANDIDATES[] = {
    VK_FORMAT_D16_UNORM,
    VK_FORMAT_D32_SFLOAT,
    VK_FORMAT_X8_D24_UNORM_PACK32,
};

constexpr gpu_texture_usage SHADOW_USAGE =
    GPU_TEXTUREUSAGE_DEPTH_TARGET | GPU_TEXTUREUSAGE_SAMPLER;

vk_texture* create_atlas(vulkan_backend& backend, VkFormat format,
                         uint32_t size)
{
    gpu_texture_desc info{};
    info.type   = gpu_texture_type::tex2d;
    info.format = format;
    info.usage  = SHADOW_USAGE;
    info.width  = size;
    info.height = size;
    info.name   = "shadow atlas";
    return backend.create_texture(info);
}

}  // namespace

std::optional<shadow_map> shadow_map::create(vulkan_backend& backend,
                                             uint32_t        tile_size)
{
    shadow_map map;
    for (VkFormat format : SHADOW_FORMAT_CANDIDATES) {
        if (backend.texture_supports_format(format, gpu_texture_type::tex2d,
                                            SHADOW_USAGE)) {
            map.m_format = format;
            break;
        }
    }
    if (map.m_format == VK_FORMAT_UNDEFINED) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                     "shadow_map: device has no sampleable depth format");
        return std::nullopt;
    }

    // Bilinear with comparison: each lookup compares the four nearest texels
    // and blends the results, a 2x2 PCF for the price of one read.
    gpu_sampler_desc sampler{};
    sampler.min_filter     = VK_FILTER_LINEAR;
    sampler.mag_filter     = VK_FILTER_LINEAR;
    sampler.mipmap_mode    = VK_SAMPLER_MIPMAP_MODE_NEAREST;
    sampler.address_mode_u = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    sampler.address_mode_v = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    sampler.address_mode_w = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    sampler.enable_compare = true;
    // Lit where the lookup is no deeper than the nearest caster.
    sampler.compare_op = VK_COMPARE_OP_LESS_OR_EQUAL;
    map.m_sampler      = {backend.device(), backend.create_sampler(sampler)};
    if (!map.m_sampler) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                     "shadow_map: failed to create sampler");
        return std::nullopt;
    }

    if (!map.resize(backend, tile_size))
        return std::nullopt;
    return map;
}

bool shadow_map::resize(vulkan_backend& backend, uint32_t tile_size)
{
    if (tile_size == m_tile_size && m_atlas)
        return true;

    gpu_texture atlas(backend.device(),
                      create_atlas(backend, m_format, tile_size * 2));
    if (!atlas) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                     "shadow_map: failed to create %ux%u atlas", tile_size * 2,
                     tile_size * 2);
        return false;
    }
    // Releasing the old atlas is safe mid-flight: the backend defers it until
    // the GPU has finished with it.
    m_atlas     = std::move(atlas);
    m_tile_size = tile_size;
    return true;
}

}  // namespace lumi
