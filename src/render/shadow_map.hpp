#pragma once

#include <cstdint>
#include <optional>

#include <SDL3/SDL.h>

#include "render/gpu_resource.hpp"
#include "render/sdl_backend.hpp"

namespace lumi {

// The sun's shadow atlas: one depth texture holding a 2x2 grid of square
// tiles, one cascade per tile, plus the comparison sampler that reads it.
//
// One texture rather than an array: every cascade renders in a single render
// pass (one clear, one bind, a viewport per cascade) and the composite pass
// binds one texture. Depth is 16-bit where the device can sample it: an
// orthographic light spreads depth linearly over a range fitted to the scene,
// so 16 bits resolve a few hundredths of a world unit at half the bandwidth.
//
// RAII: owns the texture and the sampler. Rule of zero.
class shadow_map {
   public:
    // Picks the depth format and creates the atlas at 2 x tile_size square.
    // Returns empty if no depth format is sampleable or allocation failed.
    [[nodiscard]] static std::optional<shadow_map> create(sdl_backend& backend,
                                                          uint32_t tile_size);

    // Recreates the atlas if `tile_size` differs from the current one; a no-op
    // otherwise. Returns false, keeping the old atlas, if creation failed.
    [[nodiscard]] bool resize(sdl_backend& backend, uint32_t tile_size);

    SDL_GPUTexture*      atlas() const { return m_atlas.get(); }
    SDL_GPUSampler*      sampler() const { return m_sampler.get(); }
    SDL_GPUTextureFormat format() const { return m_format; }
    uint32_t             tile_size() const { return m_tile_size; }
    uint32_t             atlas_size() const { return m_tile_size * 2; }

    // Pixel origin of cascade `index`'s tile: tiles fill the grid row by row.
    uint32_t tile_x(uint32_t index) const { return (index % 2) * m_tile_size; }
    uint32_t tile_y(uint32_t index) const { return (index / 2) * m_tile_size; }

   private:
    shadow_map() = default;

    gpu_texture          m_atlas;
    gpu_sampler          m_sampler;
    SDL_GPUTextureFormat m_format    = SDL_GPU_TEXTUREFORMAT_INVALID;
    uint32_t             m_tile_size = 0;
};

}  // namespace lumi
