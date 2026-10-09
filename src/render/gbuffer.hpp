#pragma once

#include <optional>

#include <SDL3/SDL.h>

#include "render/gpu_resource.hpp"
#include "render/sdl_backend.hpp"

namespace lumi {

// Colour target slots, in the order every geometry pipeline declares them and
// its fragment stage writes them (SV_Target0..3, see shared/gbuffer_layout.h).
constexpr Uint32 GBUFFER_ALBEDO_TARGET      = 0;
constexpr Uint32 GBUFFER_EMISSIVE_TARGET    = 1;
constexpr Uint32 GBUFFER_MATERIAL_TARGET    = 2;
constexpr Uint32 GBUFFER_NORMAL_TARGET      = 3;
constexpr Uint32 GBUFFER_COLOR_TARGET_COUNT = 4;

// Surface colour, linear. 8 bits is plenty for a colour that is multiplied by
// lighting rather than being light itself - as long as it is stored sRGB
// encoded: the GPU encodes on write and decodes on read, so shaders see linear
// values while the dark tones keep their precision. a: unused.
constexpr SDL_GPUTextureFormat GBUFFER_ALBEDO_FORMAT =
    SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM_SRGB;
// Emitted radiance. Half floats, since emissive is light and may exceed 1.
constexpr SDL_GPUTextureFormat GBUFFER_EMISSIVE_FORMAT =
    SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;
// One MATERIAL_ID_* per pixel, stored as id / 255. UNORM rather than R8_UINT
// because SDL_GPU refuses SAMPLER usage on integer formats, and later passes
// must sample it; the encoding is exact, see shared/gbuffer_layout.h.
constexpr SDL_GPUTextureFormat GBUFFER_MATERIAL_FORMAT =
    SDL_GPU_TEXTUREFORMAT_R8_UNORM;
// World-space normal, each axis mapped from [-1, 1] to [0, 1]. Ten bits per
// axis is plenty for diffuse lighting. a: unused.
constexpr SDL_GPUTextureFormat GBUFFER_NORMAL_FORMAT =
    SDL_GPU_TEXTUREFORMAT_R10G10B10A2_UNORM;

// The lit scene the composite pass writes and the post pass tonemaps: linear
// HDR, so light brighter than 1 survives until the tonemapper. a: unused.
// Not a G-buffer target in the strict sense, but it is screen-sized and
// recreated with them, so it lives here.
constexpr SDL_GPUTextureFormat SCENE_COLOR_FORMAT =
    SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;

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
    [[nodiscard]] static std::optional<gbuffer> create(sdl_backend& backend,
                                                       Uint32       width,
                                                       Uint32       height);

    // Recreates every target at width x height if that differs from their
    // current size; a no-op otherwise. Returns false if the recreation
    // failed, leaving no targets, so the next call tries again.
    [[nodiscard]] bool resize(sdl_backend& backend, Uint32 width,
                              Uint32 height);

    SDL_GPUTexture*      albedo() const { return m_albedo.get(); }
    SDL_GPUTexture*      emissive() const { return m_emissive.get(); }
    SDL_GPUTexture*      material() const { return m_material.get(); }
    SDL_GPUTexture*      normal() const { return m_normal.get(); }
    SDL_GPUTexture*      scene() const { return m_scene.get(); }
    SDL_GPUTexture*      depth() const { return m_depth.get(); }
    SDL_GPUTextureFormat depth_format() const { return m_depth_format; }

   private:
    gbuffer() = default;
    bool create_targets(sdl_backend& backend, Uint32 width, Uint32 height);

    gpu_texture          m_albedo;
    gpu_texture          m_emissive;
    gpu_texture          m_material;
    gpu_texture          m_normal;
    gpu_texture          m_scene;
    gpu_texture          m_depth;
    SDL_GPUTextureFormat m_depth_format = SDL_GPU_TEXTUREFORMAT_INVALID;
    Uint32               m_width        = 0;
    Uint32               m_height       = 0;
};

}  // namespace lumi
