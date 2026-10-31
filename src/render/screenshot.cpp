#include "render/screenshot.hpp"

#include <cstring>
#include <utility>
#include <vector>

#include <SDL3/SDL.h>

#define STB_IMAGE_WRITE_IMPLEMENTATION
#include <stb_image_write.h>

#include "core/log.hpp"
#include "render/gpu_resource.hpp"

namespace lumi {

namespace {

// Whether `format` stores blue first, and whether this file can read it at all.
bool rgba8_layout(VkFormat format, bool& bgra)
{
    switch (format) {
        case VK_FORMAT_R8G8B8A8_UNORM:
        case VK_FORMAT_R8G8B8A8_SRGB:
            bgra = false;
            return true;
        case VK_FORMAT_B8G8R8A8_UNORM:
        case VK_FORMAT_B8G8R8A8_SRGB:
            bgra = true;
            return true;
        default:
            return false;
    }
}

}  // namespace

bool submit_and_save_png(vulkan_backend& backend, vk_command_buffer* cmd,
                         vk_texture* texture, VkFormat format, uint32_t width,
                         uint32_t height, const std::string& path)
{
    bool bgra = false;
    if (!rgba8_layout(format, bgra)) {
        log_warn("screenshot: unsupported texture format {}",
                 static_cast<int>(format));
        backend.cancel_command_buffer(cmd);
        return false;
    }

    const uint32_t            row_bytes = width * 4;
    const uint32_t            size      = row_bytes * height;
    const gpu_transfer_buffer download(
        backend.device(),
        backend.create_transfer_buffer(gpu_transfer_usage::download, size));
    if (!download) {
        log_error("screenshot: create readback buffer failed");
        backend.cancel_command_buffer(cmd);
        return false;
    }

    vk_copy_pass* copy_pass = backend.begin_copy_pass(cmd);
    backend.download_from_texture(copy_pass, texture, download.get());
    backend.end_copy_pass(copy_pass);
    if (!backend.submit_command_buffer_and_wait(cmd)) {
        log_error("screenshot: submit failed");
        return false;
    }

    const auto* mapped = static_cast<const uint8_t*>(
        backend.map_transfer_buffer(download.get(), false));
    if (!mapped) {
        log_error("screenshot: readback buffer is not mapped");
        return false;
    }
    std::vector<uint8_t> pixels(mapped, mapped + size);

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
        log_error("screenshot: could not write '{}'", path.c_str());
        return false;
    }
    log_info("screenshot: wrote {}x{} to '{}'", width, height, path.c_str());
    return true;
}

}  // namespace lumi
