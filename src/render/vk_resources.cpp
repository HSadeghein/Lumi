// Buffers, textures, samplers - each written into the bindless heap when it
// is made - and the load-time upload helpers (gpu_upload.hpp), on VMA.

#include <algorithm>
#include <cstring>

#include <SDL3/SDL.h>

#include "render/gpu_upload.hpp"
#include "render/vk_internal.hpp"

namespace lumi {

namespace {

bool is_depth_format(VkFormat format)
{
    switch (format) {
        case VK_FORMAT_D16_UNORM:
        case VK_FORMAT_D32_SFLOAT:
        case VK_FORMAT_X8_D24_UNORM_PACK32:
        case VK_FORMAT_D24_UNORM_S8_UINT:
        case VK_FORMAT_D32_SFLOAT_S8_UINT:
        case VK_FORMAT_D16_UNORM_S8_UINT:
            return true;
        default:
            return false;
    }
}

VkImageUsageFlags image_usage(gpu_texture_usage usage)
{
    // Every texture can be copied into and out of: uploads, the particle
    // atlas, screenshots.
    VkImageUsageFlags flags =
        VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    if (usage & GPU_TEXTUREUSAGE_SAMPLER)
        flags |= VK_IMAGE_USAGE_SAMPLED_BIT;
    if (usage & GPU_TEXTUREUSAGE_COLOR_TARGET)
        flags |= VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    if (usage & GPU_TEXTUREUSAGE_DEPTH_TARGET)
        flags |= VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
    if (usage & GPU_TEXTUREUSAGE_STORAGE)
        flags |= VK_IMAGE_USAGE_STORAGE_BIT;
    return flags;
}

// The layout a texture waits in between passes: read-only wherever it can
// be sampled, so any pass may bind it without a transition of its own.
VkImageLayout rest_layout(gpu_texture_usage usage)
{
    if (usage & GPU_TEXTUREUSAGE_SAMPLER)
        return VK_IMAGE_LAYOUT_READ_ONLY_OPTIMAL;
    if (usage & GPU_TEXTUREUSAGE_STORAGE)
        return VK_IMAGE_LAYOUT_GENERAL;
    return VK_IMAGE_LAYOUT_ATTACHMENT_OPTIMAL;
}

// A host-visible staging buffer of `size` bytes holding `data`, for one
// immediate upload.
std::unique_ptr<vk_buffer> make_staging(gpu_device& d, const void* data,
                                        VkDeviceSize size)
{
    std::unique_ptr<vk_buffer> staging = make_vk_buffer(
        d, size, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, VMA_MEMORY_USAGE_AUTO,
        VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT |
            VMA_ALLOCATION_CREATE_MAPPED_BIT,
        "staging");
    if (staging)
        std::memcpy(staging->mapped, data, size);
    return staging;
}

}  // namespace

std::unique_ptr<vk_buffer> make_vk_buffer(gpu_device& d, VkDeviceSize size,
                                          VkBufferUsageFlags       usage,
                                          VmaMemoryUsage           memory,
                                          VmaAllocationCreateFlags flags,
                                          const char*              name)
{
    const VkBufferCreateInfo info{
        .sType       = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
        .size        = std::max<VkDeviceSize>(size, 16),
        .usage       = usage,
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
    };
    VmaAllocationCreateInfo allocation_info{};
    allocation_info.usage = memory;
    allocation_info.flags = flags;

    auto              buffer = std::make_unique<vk_buffer>();
    VmaAllocationInfo result_info{};
    const VkResult    result =
        vmaCreateBuffer(d.allocator.get(), &info, &allocation_info,
                        &buffer->buffer, &buffer->allocation, &result_info);
    if (result != VK_SUCCESS) {
        SDL_LogError(
            SDL_LOG_CATEGORY_GPU, "vmaCreateBuffer (%s, %llu bytes): %s",
            name ? name : "buffer", static_cast<unsigned long long>(size),
            vk::to_string(vk::Result(result)).c_str());
        return nullptr;
    }
    buffer->allocator = d.allocator.get();
    buffer->mapped    = static_cast<uint8_t*>(result_info.pMappedData);
    buffer->size      = size;
    set_debug_name(d, VK_OBJECT_TYPE_BUFFER,
                   reinterpret_cast<uint64_t>(buffer->buffer), name);
    return buffer;
}

void transition_now(gpu_device& d, VkCommandBuffer cmd, vk_texture& texture,
                    VkImageLayout layout)
{
    if (texture.layout == layout)
        return;
    const VkImageMemoryBarrier2 barrier{
        .sType         = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2,
        .srcStageMask  = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
        .srcAccessMask = VK_ACCESS_2_MEMORY_WRITE_BIT,
        .dstStageMask  = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
        .dstAccessMask =
            VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT,
        .oldLayout           = texture.layout,
        .newLayout           = layout,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .image               = texture.image,
        .subresourceRange    = {texture.aspect, 0, 1, 0, 1},
    };
    const VkDependencyInfo dependency{
        .sType                   = VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
        .imageMemoryBarrierCount = 1,
        .pImageMemoryBarriers    = &barrier,
    };
    d.vk().vkCmdPipelineBarrier2(cmd, &dependency);
    texture.layout = layout;
    texture.stages = VK_PIPELINE_STAGE_2_NONE;
    texture.access = VK_ACCESS_2_NONE;
}

std::unique_ptr<vk_texture> make_vk_texture(gpu_device&             d,
                                            const gpu_texture_desc& desc)
{
    const bool              volume = desc.type == gpu_texture_type::tex3d;
    const VkImageCreateInfo info{
        .sType         = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
        .imageType     = volume ? VK_IMAGE_TYPE_3D : VK_IMAGE_TYPE_2D,
        .format        = desc.format,
        .extent        = {std::max(desc.width, 1u), std::max(desc.height, 1u),
                          volume ? std::max(desc.depth, 1u) : 1u},
        .mipLevels     = 1,
        .arrayLayers   = 1,
        .samples       = VK_SAMPLE_COUNT_1_BIT,
        .tiling        = VK_IMAGE_TILING_OPTIMAL,
        .usage         = image_usage(desc.usage),
        .sharingMode   = VK_SHARING_MODE_EXCLUSIVE,
        .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
    };
    VmaAllocationCreateInfo allocation_info{};
    allocation_info.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
    // Screen-sized targets get memory of their own; drivers like that for
    // render targets, and it keeps resizes from fragmenting shared blocks.
    if (desc.usage &
        (GPU_TEXTUREUSAGE_COLOR_TARGET | GPU_TEXTUREUSAGE_DEPTH_TARGET))
        allocation_info.flags |= VMA_ALLOCATION_CREATE_DEDICATED_MEMORY_BIT;

    auto           texture = std::make_unique<vk_texture>();
    const VkResult result =
        vmaCreateImage(d.allocator.get(), &info, &allocation_info,
                       &texture->image, &texture->allocation, nullptr);
    if (result != VK_SUCCESS) {
        SDL_LogError(SDL_LOG_CATEGORY_GPU, "vmaCreateImage (%s %ux%ux%u): %s",
                     desc.name ? desc.name : "texture", desc.width, desc.height,
                     desc.depth, vk::to_string(vk::Result(result)).c_str());
        return nullptr;
    }
    texture->allocator = d.allocator.get();
    texture->format    = desc.format;
    texture->aspect = is_depth_format(desc.format) ? VK_IMAGE_ASPECT_DEPTH_BIT
                                                   : VK_IMAGE_ASPECT_COLOR_BIT;
    texture->type   = desc.type;
    texture->usage  = desc.usage;
    texture->width  = info.extent.width;
    texture->height = info.extent.height;
    texture->depth  = info.extent.depth;
    texture->rest_layout = rest_layout(desc.usage);
    set_debug_name(d, VK_OBJECT_TYPE_IMAGE,
                   reinterpret_cast<uint64_t>(texture->image), desc.name);

    if (!vk_take(d.device.createImageView({
                     .image            = texture->image,
                     .viewType         = volume ? vk::ImageViewType::e3D
                                                : vk::ImageViewType::e2D,
                     .format           = vk::Format(desc.format),
                     .subresourceRange = {vk::ImageAspectFlags(texture->aspect),
                                          0, 1, 0, 1},
                 }),
                 texture->view, "vkCreateImageView"))
        return nullptr;

    // Straight into its rest layout, so it can be sampled (and reads as
    // undefined-but-valid data) before anything has written it.
    immediate_submit(d, [&](VkCommandBuffer cmd) {
        transition_now(d, cmd, *texture, texture->rest_layout);
    });
    return texture;
}

// ---- Bindless heap -------------------------------------------------------------

namespace {

// One descriptor write into slot `index` of `array`.
void write_slot(bindless_heap& heap, bindless_array array, uint32_t index,
                const VkDescriptorImageInfo*  image,
                const VkDescriptorBufferInfo* buffer)
{
    const auto           binding = static_cast<uint32_t>(array);
    VkWriteDescriptorSet write{
        .sType           = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
        .dstSet          = heap.set,
        .dstBinding      = binding,
        .dstArrayElement = index,
        .descriptorCount = 1,
        .descriptorType  = BINDLESS_TYPES[binding],
        .pImageInfo      = image,
        .pBufferInfo     = buffer,
    };
    heap.update_descriptor_sets(heap.device, 1, &write, 0, nullptr);
}

}  // namespace

uint32_t bindless_add(bindless_heap& heap, bindless_array array,
                      const VkDescriptorImageInfo*  image,
                      const VkDescriptorBufferInfo* buffer)
{
    const auto      binding = static_cast<uint32_t>(array);
    bindless_slots& slots   = heap.slots[binding];
    uint32_t        index   = 0;
    if (slots.free_count > 0) {
        index = slots.free[--slots.free_count];
    } else if (slots.next < BINDLESS_CAPACITY[binding]) {
        index = slots.next++;
    } else {
        SDL_LogError(SDL_LOG_CATEGORY_GPU,
                     "vulkan: bindless heap array %u is full (%u); the "
                     "resource reads as the dummy. Raise BINDLESS_CAPACITY.",
                     binding, BINDLESS_CAPACITY[binding]);
        return 0;
    }
    write_slot(heap, array, index, image, buffer);
    ++slots.used;
    return index;
}

void bindless_remove(bindless_heap& heap, bindless_array array,
                     uint32_t index) noexcept
{
    if (index == 0)
        return;  // the dummy, or a resource that never got a slot
    const auto binding = static_cast<uint32_t>(array);
    // Back to the dummy, so a stale index reads zeros, not a freed object.
    write_slot(heap, array, index, &heap.dummy_images[binding],
               &heap.dummy_buffer);
    bindless_slots& slots          = heap.slots[binding];
    slots.free[slots.free_count++] = index;
    --slots.used;
}

void add_to_heap(gpu_device& d, vk_texture& texture)
{
    const bool volume = texture.type == gpu_texture_type::tex3d;
    texture.heap      = &d.heap;
    if (texture.usage & GPU_TEXTUREUSAGE_SAMPLER) {
        // Sampled in its rest layout: every pass that writes it puts it
        // back there before anything can sample it (vk_commands.cpp).
        const VkDescriptorImageInfo info{VK_NULL_HANDLE, *texture.view,
                                         texture.rest_layout};
        texture.sampled_index = bindless_add(
            d.heap,
            volume ? bindless_array::textures_3d : bindless_array::textures_2d,
            &info, nullptr);
    }
    if (texture.usage & GPU_TEXTUREUSAGE_STORAGE) {
        const VkDescriptorImageInfo info{VK_NULL_HANDLE, *texture.view,
                                         VK_IMAGE_LAYOUT_GENERAL};
        texture.storage_index =
            bindless_add(d.heap,
                         volume ? bindless_array::storage_textures_3d
                                : bindless_array::storage_textures_2d,
                         &info, nullptr);
    }
}

void add_to_heap(gpu_device& d, vk_buffer& buffer)
{
    const VkDescriptorBufferInfo info{buffer.buffer, 0, VK_WHOLE_SIZE};
    buffer.heap = &d.heap;
    buffer.index =
        bindless_add(d.heap, bindless_array::buffers, nullptr, &info);
}

uint32_t vulkan_backend::texture_index(const vk_texture* texture)
{
    return texture ? texture->sampled_index : 0;
}

uint32_t vulkan_backend::sampler_index(const vk_sampler* sampler)
{
    return sampler ? sampler->index : 0;
}

uint32_t vulkan_backend::buffer_index(const vk_buffer* buffer)
{
    return buffer ? buffer->index : 0;
}

// ---- vulkan_backend ------------------------------------------------------------

vk_buffer* vulkan_backend::create_buffer(const gpu_buffer_desc& desc)
{
    return create_gpu_buffer(m_device.get(), desc);
}

vk_buffer* create_gpu_buffer(gpu_device* device, const gpu_buffer_desc& desc)
{
    VkBufferUsageFlags usage =
        VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
    if (desc.usage & GPU_BUFFERUSAGE_VERTEX)
        usage |= VK_BUFFER_USAGE_VERTEX_BUFFER_BIT;
    if (desc.usage & GPU_BUFFERUSAGE_INDEX)
        usage |= VK_BUFFER_USAGE_INDEX_BUFFER_BIT;
    if (desc.usage & GPU_BUFFERUSAGE_INDIRECT)
        usage |= VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT;
    if (desc.usage & GPU_BUFFERUSAGE_STORAGE)
        usage |= VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
    std::unique_ptr<vk_buffer> buffer =
        make_vk_buffer(*device, desc.size, usage,
                       VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE, 0, desc.name);
    if (!buffer)
        return nullptr;
    buffer->usage = desc.usage;
    if (desc.usage & GPU_BUFFERUSAGE_STORAGE)
        add_to_heap(*device, *buffer);
    return buffer.release();
}

vk_texture* create_gpu_texture(gpu_device* device, const gpu_texture_desc& desc)
{
    std::unique_ptr<vk_texture> texture = make_vk_texture(*device, desc);
    if (texture)
        add_to_heap(*device, *texture);
    return texture.release();
}

vk_buffer* vulkan_backend::create_transfer_buffer(gpu_transfer_usage usage,
                                                  uint32_t           size)
{
    const bool                 upload   = usage == gpu_transfer_usage::upload;
    const uint32_t             copies   = upload ? GPU_FRAMES_IN_FLIGHT : 1;
    const VkDeviceSize         per_copy = std::max<VkDeviceSize>(size, 16);
    std::unique_ptr<vk_buffer> buffer   = make_vk_buffer(
        *m_device, per_copy * copies,
        upload ? VK_BUFFER_USAGE_TRANSFER_SRC_BIT
               : VK_BUFFER_USAGE_TRANSFER_DST_BIT,
        VMA_MEMORY_USAGE_AUTO,
        (upload ? VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT
                : VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT) |
            VMA_ALLOCATION_CREATE_MAPPED_BIT,
        upload ? "upload" : "download");
    if (buffer) {
        buffer->size   = per_copy;
        buffer->copies = copies;
    }
    return buffer.release();
}

void* vulkan_backend::map_transfer_buffer(vk_buffer* buffer, bool cycle)
{
    if (!buffer || !buffer->mapped)
        return nullptr;
    // An upload buffer's copy for the frame slot about to be recorded; the
    // GPU finished the frame that last used that copy before the slot came
    // round again.
    const uint32_t copy =
        cycle && buffer->copies > 1 ? m_device->frame_slot_index : 0;
    return buffer->mapped + static_cast<size_t>(copy) * buffer->size;
}

vk_texture* vulkan_backend::create_texture(const gpu_texture_desc& desc)
{
    return create_gpu_texture(m_device.get(), desc);
}

bool vulkan_backend::texture_supports_format(VkFormat          format,
                                             gpu_texture_type  type,
                                             gpu_texture_usage usage) const
{
    VkImageFormatProperties props{};
    const VkResult          result =
        m_device->physical.getDispatcher()
            ->vkGetPhysicalDeviceImageFormatProperties(
                *m_device->physical, format,
                type == gpu_texture_type::tex3d ? VK_IMAGE_TYPE_3D
                                                : VK_IMAGE_TYPE_2D,
                VK_IMAGE_TILING_OPTIMAL, image_usage(usage), 0, &props);
    return result == VK_SUCCESS;
}

vk_sampler* vulkan_backend::create_sampler(const gpu_sampler_desc& desc)
{
    auto sampler = std::make_unique<vk_sampler>();
    if (!vk_take(
            m_device->device.createSampler({
                .magFilter     = vk::Filter(desc.mag_filter),
                .minFilter     = vk::Filter(desc.min_filter),
                .mipmapMode    = vk::SamplerMipmapMode(desc.mipmap_mode),
                .addressModeU  = vk::SamplerAddressMode(desc.address_mode_u),
                .addressModeV  = vk::SamplerAddressMode(desc.address_mode_v),
                .addressModeW  = vk::SamplerAddressMode(desc.address_mode_w),
                .compareEnable = desc.enable_compare ? VK_TRUE : VK_FALSE,
                .compareOp     = vk::CompareOp(desc.compare_op),
                .maxLod        = VK_LOD_CLAMP_NONE,
            }),
            sampler->sampler, "vkCreateSampler"))
        return nullptr;
    const VkDescriptorImageInfo info{*sampler->sampler, VK_NULL_HANDLE,
                                     VK_IMAGE_LAYOUT_UNDEFINED};
    sampler->heap = &m_device->heap;
    sampler->index =
        bindless_add(m_device->heap, bindless_array::samplers, &info, nullptr);
    return sampler.release();
}

// ---- gpu_upload.hpp ------------------------------------------------------------

void upload_to_gpu_buffer(gpu_device* device, vk_buffer* buffer,
                          const void* data, uint32_t size, uint32_t dst_offset)
{
    if (!device || !buffer || size == 0)
        return;
    gpu_device&                d       = *device;
    std::unique_ptr<vk_buffer> staging = make_staging(d, data, size);
    if (!staging)
        return;
    immediate_submit(d, [&](VkCommandBuffer cmd) {
        const VkBufferCopy region{0, dst_offset, size};
        d.vk().vkCmdCopyBuffer(cmd, staging->buffer, buffer->buffer, 1,
                               &region);
    });
}

void upload_to_gpu_texture_rgba8(gpu_device* device, vk_texture* texture,
                                 uint32_t width, uint32_t height,
                                 const void* pixels)
{
    upload_to_gpu_texture_region_rgba8(device, texture, 0, 0, width, height,
                                       pixels);
}

void upload_to_gpu_texture_region_rgba8(gpu_device* device, vk_texture* texture,
                                        uint32_t x, uint32_t y, uint32_t width,
                                        uint32_t height, const void* pixels)
{
    if (!device || !texture || width == 0 || height == 0)
        return;
    gpu_device&                d = *device;
    std::unique_ptr<vk_buffer> staging =
        make_staging(d, pixels, static_cast<VkDeviceSize>(width) * height * 4);
    if (!staging)
        return;
    immediate_submit(d, [&](VkCommandBuffer cmd) {
        transition_now(d, cmd, *texture, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
        const VkBufferImageCopy region{
            .imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
            .imageOffset = {static_cast<int32_t>(x), static_cast<int32_t>(y),
                            0},
            .imageExtent = {width, height, 1},
        };
        d.vk().vkCmdCopyBufferToImage(cmd, staging->buffer, texture->image,
                                      VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1,
                                      &region);
        transition_now(d, cmd, *texture, texture->rest_layout);
    });
}

}  // namespace lumi
