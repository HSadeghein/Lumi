#include "render/gpu_upload.hpp"

#include <cstring>

namespace lumi {

void upload_to_gpu_buffer(SDL_GPUDevice* device, SDL_GPUBuffer* buffer,
                          const void* data, Uint32 size, Uint32 dst_offset)
{
    SDL_GPUTransferBufferCreateInfo transfer_info{};
    transfer_info.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
    transfer_info.size  = size;

    SDL_GPUTransferBuffer* transfer_buffer =
        SDL_CreateGPUTransferBuffer(device, &transfer_info);
    if (!transfer_buffer) {
        SDL_Log("upload_to_gpu_buffer: create_transfer_buffer failed: %s",
                SDL_GetError());
        return;
    }

    void* mapped = SDL_MapGPUTransferBuffer(device, transfer_buffer, false);
    std::memcpy(mapped, data, size);
    SDL_UnmapGPUTransferBuffer(device, transfer_buffer);

    SDL_GPUCommandBuffer* cmd_buf   = SDL_AcquireGPUCommandBuffer(device);
    SDL_GPUCopyPass*      copy_pass = SDL_BeginGPUCopyPass(cmd_buf);

    SDL_GPUTransferBufferLocation source{};
    source.transfer_buffer = transfer_buffer;
    source.offset          = 0;

    SDL_GPUBufferRegion destination{};
    destination.buffer = buffer;
    destination.offset = dst_offset;
    destination.size   = size;

    SDL_UploadToGPUBuffer(copy_pass, &source, &destination, false);
    SDL_EndGPUCopyPass(copy_pass);
    SDL_SubmitGPUCommandBuffer(cmd_buf);

    SDL_ReleaseGPUTransferBuffer(device, transfer_buffer);
}

void upload_to_gpu_texture_rgba8(SDL_GPUDevice* device, SDL_GPUTexture* texture,
                                 Uint32 width, Uint32 height,
                                 const void* pixels)
{
    upload_to_gpu_texture_region_rgba8(device, texture, 0, 0, width, height,
                                       pixels);
}

void upload_to_gpu_texture_region_rgba8(SDL_GPUDevice*  device,
                                        SDL_GPUTexture* texture, Uint32 x,
                                        Uint32 y, Uint32 width, Uint32 height,
                                        const void* pixels)
{
    const Uint32 size = width * height * 4;

    SDL_GPUTransferBufferCreateInfo transfer_info{};
    transfer_info.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
    transfer_info.size  = size;

    SDL_GPUTransferBuffer* transfer_buffer =
        SDL_CreateGPUTransferBuffer(device, &transfer_info);
    if (!transfer_buffer) {
        SDL_Log(
            "upload_to_gpu_texture_region_rgba8: create_transfer_buffer "
            "failed: %s",
            SDL_GetError());
        return;
    }

    void* mapped = SDL_MapGPUTransferBuffer(device, transfer_buffer, false);
    std::memcpy(mapped, pixels, size);
    SDL_UnmapGPUTransferBuffer(device, transfer_buffer);

    SDL_GPUCommandBuffer* cmd_buf   = SDL_AcquireGPUCommandBuffer(device);
    SDL_GPUCopyPass*      copy_pass = SDL_BeginGPUCopyPass(cmd_buf);

    SDL_GPUTextureTransferInfo source{};
    source.transfer_buffer = transfer_buffer;
    source.offset          = 0;

    SDL_GPUTextureRegion destination{};
    destination.texture = texture;
    destination.x       = x;
    destination.y       = y;
    destination.w       = width;
    destination.h       = height;
    destination.d       = 1;

    SDL_UploadToGPUTexture(copy_pass, &source, &destination, false);
    SDL_EndGPUCopyPass(copy_pass);
    SDL_SubmitGPUCommandBuffer(cmd_buf);

    SDL_ReleaseGPUTransferBuffer(device, transfer_buffer);
}

}  // namespace lumi
