#pragma once

#include <SDL3/SDL.h>

namespace lumi {

// Load-time helpers for the "copy CPU memory into a GPU-only buffer/texture"
// pattern: stage into a transfer buffer, then copy through a one-shot command
// buffer. Not for per-frame uploads - each call creates and submits its own
// command buffer, which is too slow to do every frame. The per-frame draw path
// (renderer_draw_game) stages through a persistent upload_arena instead.
//
// Free functions, not methods on a device wrapper: nothing here owns state
// beyond the `device` passed in, so there is nothing for an object to add.

// Uploads `size` bytes from `data` into `buffer`, starting at `dst_offset`.
void upload_to_gpu_buffer(SDL_GPUDevice* device, SDL_GPUBuffer* buffer,
                          const void* data, Uint32 size, Uint32 dst_offset = 0);

// Uploads `width` * `height` RGBA8 pixels from `pixels` into `texture`
// (mip level 0, layer 0).
void upload_to_gpu_texture_rgba8(SDL_GPUDevice* device, SDL_GPUTexture* texture,
                                 Uint32 width, Uint32 height,
                                 const void* pixels);

}  // namespace lumi
