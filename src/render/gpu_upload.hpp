#pragma once

#include <cstdint>

#include "render/gpu.hpp"

namespace lumi {

// Load-time helpers for the "copy CPU memory into a GPU-only buffer/texture"
// pattern: stage into a host-visible buffer, then copy through a one-off
// command buffer and wait for it. Not for per-frame uploads - each call
// submits and waits, which is too slow to do every frame. The per-frame draw
// path (renderer::draw) stages through a persistent upload_arena instead.
//
// Free functions, not methods on a device wrapper: nothing here owns state
// beyond the `device` passed in, so there is nothing for an object to add.
// Implemented in vk_resources.cpp.

// vulkan_backend::create_buffer / create_texture for code that keeps only
// the device (render_resources): the same objects, released the same way.
vk_buffer*  create_gpu_buffer(gpu_device* device, const gpu_buffer_desc& desc);
vk_texture* create_gpu_texture(gpu_device*             device,
                               const gpu_texture_desc& desc);

// Uploads `size` bytes from `data` into `buffer`, starting at `dst_offset`.
void upload_to_gpu_buffer(gpu_device* device, vk_buffer* buffer,
                          const void* data, uint32_t size,
                          uint32_t dst_offset = 0);

// Uploads `width` * `height` RGBA8 pixels from `pixels` into `texture`.
void upload_to_gpu_texture_rgba8(gpu_device* device, vk_texture* texture,
                                 uint32_t width, uint32_t height,
                                 const void* pixels);

// Same, into the width x height rectangle at (x, y) of a larger texture: one
// image of an atlas.
void upload_to_gpu_texture_region_rgba8(gpu_device* device, vk_texture* texture,
                                        uint32_t x, uint32_t y, uint32_t width,
                                        uint32_t height, const void* pixels);

}  // namespace lumi
