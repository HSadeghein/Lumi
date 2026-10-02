#pragma once

#include <cstdint>
#include <string>

#include <SDL3/SDL.h>

namespace lumi {

// Appends a copy of `texture` to `cmd_buf`, submits it, waits for the GPU and
// writes the pixels to `path` as a PNG. Consumes `cmd_buf` either way: the
// caller must not submit or cancel it afterwards.
//
// Stalls the CPU until the frame finishes, so it is for the automated run
// mode (--screenshot), never for a frame that has to be fast. Handles the
// 8-bit RGBA/BGRA formats a swapchain uses; anything else is refused.
bool submit_and_save_png(SDL_GPUDevice* device, SDL_GPUCommandBuffer* cmd_buf,
                         SDL_GPUTexture* texture, SDL_GPUTextureFormat format,
                         uint32_t width, uint32_t height,
                         const std::string& path);

}  // namespace lumi
