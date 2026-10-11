#include "render/upload_arena.hpp"

#include <SDL3/SDL.h>

namespace lumi {

std::optional<upload_arena> upload_arena::create(vulkan_backend& backend,
                                                 uint32_t        capacity)
{
    upload_arena arena;
    arena.m_capacity = capacity > 0 ? capacity : 1;
    arena.m_transfer = gpu_transfer_buffer(
        backend.device(), backend.create_transfer_buffer(
                              gpu_transfer_usage::upload, arena.m_capacity));
    if (!arena.m_transfer) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                     "upload_arena: failed to create the upload buffer");
        return std::nullopt;
    }
    return arena;
}

void upload_arena::begin(vulkan_backend& backend)
{
    m_offset     = 0;
    m_copy_count = 0;
    m_mapped     = static_cast<uint8_t*>(
        backend.map_transfer_buffer(m_transfer.get(), /*cycle=*/true));
}

void upload_arena::flush(vulkan_backend& backend, vk_copy_pass* pass)
{
    if (!m_mapped)
        return;
    m_mapped = nullptr;
    for (uint32_t i = 0; i < m_copy_count; ++i) {
        const upload_copy& copy = m_copies[i];
        backend.upload_to_buffer(pass, m_transfer.get(), copy.source_offset,
                                 copy.destination, copy.destination_offset,
                                 copy.size);
    }
    m_copy_count = 0;
}

uint8_t* upload_arena::alloc_bytes(uint32_t size, uint32_t* offset)
{
    const uint32_t start =
        (m_offset + UPLOAD_ALIGNMENT - 1) & ~(UPLOAD_ALIGNMENT - 1);
    if (!m_mapped || size == 0 || start + size > m_capacity)
        return nullptr;

    m_offset = start + size;
    *offset  = start;
    return m_mapped + start;
}

void upload_arena::copy_bytes(uint32_t source_offset, uint32_t size,
                              vk_buffer* destination,
                              uint32_t   destination_offset)
{
    if (m_copy_count >= MAX_UPLOAD_COPIES) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                     "upload_arena: more than %u copies in one frame; "
                     "dropped one",
                     MAX_UPLOAD_COPIES);
        return;
    }
    m_copies[m_copy_count++] = {destination, source_offset, destination_offset,
                                size};
}

}  // namespace lumi
