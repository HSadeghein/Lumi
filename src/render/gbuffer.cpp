#include "render/gbuffer.hpp"

namespace lumi {

namespace {

// Best first. D32_FLOAT keeps precision for reconstructing position from
// depth, but SDL only guarantees one of D32_FLOAT/D24_UNORM, and neither is
// guaranteed to be sampleable, so D16_UNORM backs them both up.
constexpr SDL_GPUTextureFormat DEPTH_FORMAT_CANDIDATES[] = {
    SDL_GPU_TEXTUREFORMAT_D32_FLOAT,
    SDL_GPU_TEXTUREFORMAT_D24_UNORM,
    SDL_GPU_TEXTUREFORMAT_D16_UNORM,
};

constexpr SDL_GPUTextureUsageFlags COLOR_TARGET_USAGE =
    SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER;
constexpr SDL_GPUTextureUsageFlags DEPTH_TARGET_USAGE =
    SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER;

SDL_GPUTexture* create_target(sdl_backend& backend, SDL_GPUTextureFormat format,
                              SDL_GPUTextureUsageFlags usage, Uint32 width,
                              Uint32 height)
{
    SDL_GPUTextureCreateInfo info{};
    info.type                 = SDL_GPU_TEXTURETYPE_2D;
    info.format               = format;
    info.usage                = usage;
    info.width                = width;
    info.height               = height;
    info.layer_count_or_depth = 1;
    info.num_levels           = 1;
    info.sample_count         = SDL_GPU_SAMPLECOUNT_1;

    // D3D12 clears fastest to the value a target was created for. Colour
    // targets clear to zero, which is already the default; depth clears to 1.
    if (usage & SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET) {
        info.props = SDL_CreateProperties();
        SDL_SetFloatProperty(
            info.props, SDL_PROP_GPU_TEXTURE_CREATE_D3D12_CLEAR_DEPTH_FLOAT,
            1.0f);
    }

    SDL_GPUTexture* texture = backend.create_texture(info);
    if (info.props)
        SDL_DestroyProperties(info.props);
    return texture;
}

}  // namespace

std::optional<gbuffer> gbuffer::create(sdl_backend& backend, Uint32 width,
                                       Uint32 height)
{
    gbuffer targets;
    for (SDL_GPUTextureFormat format : DEPTH_FORMAT_CANDIDATES) {
        if (backend.texture_supports_format(format, SDL_GPU_TEXTURETYPE_2D,
                                            DEPTH_TARGET_USAGE)) {
            targets.m_depth_format = format;
            break;
        }
    }
    if (targets.m_depth_format == SDL_GPU_TEXTUREFORMAT_INVALID) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                     "gbuffer: device has no sampleable depth format");
        return std::nullopt;
    }

    if (!targets.create_targets(backend, width, height))
        return std::nullopt;
    return targets;
}

bool gbuffer::resize(sdl_backend& backend, Uint32 width, Uint32 height)
{
    if (m_width == width && m_height == height && m_albedo)
        return true;
    return create_targets(backend, width, height);
}

bool gbuffer::create_targets(sdl_backend& backend, Uint32 width, Uint32 height)
{
    SDL_GPUDevice* device = backend.device();
    // Assigning releases the previous targets. Safe with a frame still in
    // flight: SDL defers the destruction until no command buffer uses them.
    m_albedo   = {device, create_target(backend, GBUFFER_ALBEDO_FORMAT,
                                        COLOR_TARGET_USAGE, width, height)};
    m_emissive = {device, create_target(backend, GBUFFER_EMISSIVE_FORMAT,
                                        COLOR_TARGET_USAGE, width, height)};
    m_material = {device, create_target(backend, GBUFFER_MATERIAL_FORMAT,
                                        COLOR_TARGET_USAGE, width, height)};
    m_scene    = {device, create_target(backend, SCENE_COLOR_FORMAT,
                                        COLOR_TARGET_USAGE, width, height)};
    m_normal   = {device, create_target(backend, GBUFFER_NORMAL_FORMAT,
                                        COLOR_TARGET_USAGE, width, height)};
    m_depth    = {device, create_target(backend, m_depth_format,
                                        DEPTH_TARGET_USAGE, width, height)};

    if (!m_albedo || !m_emissive || !m_material || !m_normal || !m_depth ||
        !m_scene) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                     "gbuffer: failed to create %ux%u targets: %s", width,
                     height, SDL_GetError());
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
