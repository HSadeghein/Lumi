#include "render/shadow_map.hpp"

#include <utility>

namespace lumi {

namespace {

// Cheapest first; see the class comment for why 16 bits is enough.
constexpr SDL_GPUTextureFormat SHADOW_FORMAT_CANDIDATES[] = {
    SDL_GPU_TEXTUREFORMAT_D16_UNORM,
    SDL_GPU_TEXTUREFORMAT_D32_FLOAT,
    SDL_GPU_TEXTUREFORMAT_D24_UNORM,
};

constexpr SDL_GPUTextureUsageFlags SHADOW_USAGE =
    SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER;

SDL_GPUTexture* create_atlas(sdl_backend& backend, SDL_GPUTextureFormat format,
                             uint32_t size)
{
    SDL_GPUTextureCreateInfo info{};
    info.type                 = SDL_GPU_TEXTURETYPE_2D;
    info.format               = format;
    info.usage                = SHADOW_USAGE;
    info.width                = size;
    info.height               = size;
    info.layer_count_or_depth = 1;
    info.num_levels           = 1;
    info.sample_count         = SDL_GPU_SAMPLECOUNT_1;

    // The pass clears to 1 every frame; D3D12 clears fastest to the value a
    // target was created for.
    info.props = SDL_CreateProperties();
    SDL_SetFloatProperty(
        info.props, SDL_PROP_GPU_TEXTURE_CREATE_D3D12_CLEAR_DEPTH_FLOAT, 1.0f);
    SDL_GPUTexture* texture = backend.create_texture(info);
    SDL_DestroyProperties(info.props);
    return texture;
}

}  // namespace

std::optional<shadow_map> shadow_map::create(sdl_backend& backend,
                                             uint32_t     tile_size)
{
    shadow_map map;
    for (SDL_GPUTextureFormat format : SHADOW_FORMAT_CANDIDATES) {
        if (backend.texture_supports_format(format, SDL_GPU_TEXTURETYPE_2D,
                                            SHADOW_USAGE)) {
            map.m_format = format;
            break;
        }
    }
    if (map.m_format == SDL_GPU_TEXTUREFORMAT_INVALID) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                     "shadow_map: device has no sampleable depth format");
        return std::nullopt;
    }

    // Bilinear with comparison: each lookup compares the four nearest texels
    // and blends the results, a 2x2 PCF for the price of one read.
    SDL_GPUSamplerCreateInfo sampler{};
    sampler.min_filter     = SDL_GPU_FILTER_LINEAR;
    sampler.mag_filter     = SDL_GPU_FILTER_LINEAR;
    sampler.mipmap_mode    = SDL_GPU_SAMPLERMIPMAPMODE_NEAREST;
    sampler.address_mode_u = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
    sampler.address_mode_v = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
    sampler.address_mode_w = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
    sampler.enable_compare = true;
    // Lit where the lookup is no deeper than the nearest caster.
    sampler.compare_op = SDL_GPU_COMPAREOP_LESS_OR_EQUAL;
    map.m_sampler      = {backend.device(), backend.create_sampler(sampler)};
    if (!map.m_sampler) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                     "shadow_map: failed to create sampler: %s",
                     SDL_GetError());
        return std::nullopt;
    }

    if (!map.resize(backend, tile_size))
        return std::nullopt;
    return map;
}

bool shadow_map::resize(sdl_backend& backend, uint32_t tile_size)
{
    if (tile_size == m_tile_size && m_atlas)
        return true;

    gpu_texture atlas(backend.device(),
                      create_atlas(backend, m_format, tile_size * 2));
    if (!atlas) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                     "shadow_map: failed to create %ux%u atlas: %s",
                     tile_size * 2, tile_size * 2, SDL_GetError());
        return false;
    }
    // Releasing the old atlas is safe mid-flight: SDL defers it until no
    // command buffer uses it.
    m_atlas     = std::move(atlas);
    m_tile_size = tile_size;
    return true;
}

}  // namespace lumi
