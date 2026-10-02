#include "render/screenshot.hpp"

#include <cstring>
#include <utility>
#include <vector>

#define STB_IMAGE_WRITE_IMPLEMENTATION
#include <stb_image_write.h>

namespace lumi {

namespace {

// Whether `format` stores blue first, and whether this file can read it at all.
bool rgba8_layout(SDL_GPUTextureFormat format, bool& bgra)
{
    switch (format) {
        case SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM:
        case SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM_SRGB:
            bgra = false;
            return true;
        case SDL_GPU_TEXTUREFORMAT_B8G8R8A8_UNORM:
        case SDL_GPU_TEXTUREFORMAT_B8G8R8A8_UNORM_SRGB:
            bgra = true;
            return true;
        default:
            return false;
    }
}

}  // namespace

bool submit_and_save_png(SDL_GPUDevice* device, SDL_GPUCommandBuffer* cmd_buf,
                         SDL_GPUTexture* texture, SDL_GPUTextureFormat format,
                         uint32_t width, uint32_t height,
                         const std::string& path)
{
    bool bgra = false;
    if (!rgba8_layout(format, bgra)) {
        SDL_Log("screenshot: unsupported texture format %d",
                static_cast<int>(format));
        SDL_CancelGPUCommandBuffer(cmd_buf);
        return false;
    }

    const uint32_t row_bytes = width * 4;
    const uint32_t size      = row_bytes * height;

    SDL_GPUTransferBufferCreateInfo transfer_info{};
    transfer_info.usage = SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD;
    transfer_info.size  = size;
    SDL_GPUTransferBuffer* transfer =
        SDL_CreateGPUTransferBuffer(device, &transfer_info);
    if (!transfer) {
        SDL_Log("screenshot: create transfer buffer failed: %s",
                SDL_GetError());
        SDL_CancelGPUCommandBuffer(cmd_buf);
        return false;
    }

    SDL_GPUCopyPass*     copy_pass = SDL_BeginGPUCopyPass(cmd_buf);
    SDL_GPUTextureRegion source{};
    source.texture = texture;
    source.w       = width;
    source.h       = height;
    source.d       = 1;
    SDL_GPUTextureTransferInfo destination{};
    destination.transfer_buffer = transfer;
    SDL_DownloadFromGPUTexture(copy_pass, &source, &destination);
    SDL_EndGPUCopyPass(copy_pass);

    SDL_GPUFence* fence = SDL_SubmitGPUCommandBufferAndAcquireFence(cmd_buf);
    if (!fence) {
        SDL_Log("screenshot: submit failed: %s", SDL_GetError());
        SDL_ReleaseGPUTransferBuffer(device, transfer);
        return false;
    }
    SDL_WaitForGPUFences(device, true, &fence, 1);
    SDL_ReleaseGPUFence(device, fence);

    std::vector<uint8_t> pixels(size);
    const auto*          mapped = static_cast<const uint8_t*>(
        SDL_MapGPUTransferBuffer(device, transfer, false));
    if (mapped)
        std::memcpy(pixels.data(), mapped, size);
    SDL_UnmapGPUTransferBuffer(device, transfer);
    SDL_ReleaseGPUTransferBuffer(device, transfer);
    if (!mapped) {
        SDL_Log("screenshot: map failed: %s", SDL_GetError());
        return false;
    }

    // PNG wants RGBA; the swapchain is often BGRA. Alpha is forced opaque: the
    // composite pass writes no meaningful alpha, and a viewer would show a
    // half-transparent image otherwise.
    for (uint32_t i = 0; i < size; i += 4) {
        if (bgra)
            std::swap(pixels[i], pixels[i + 2]);
        pixels[i + 3] = 255;
    }

    if (!stbi_write_png(path.c_str(), static_cast<int>(width),
                        static_cast<int>(height), 4, pixels.data(),
                        static_cast<int>(row_bytes))) {
        SDL_Log("screenshot: could not write '%s'", path.c_str());
        return false;
    }
    SDL_Log("screenshot: wrote %ux%u to '%s'", width, height, path.c_str());
    return true;
}

}  // namespace lumi
