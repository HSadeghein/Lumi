#include "render/upload_arena.hpp"

namespace lumi {

std::optional<upload_arena> upload_arena::create(sdl_backend& backend,
                                                 uint32_t     capacity)
{
    upload_arena arena;
    arena.m_capacity = capacity > 0 ? capacity : 1;

    SDL_GPUTransferBufferCreateInfo info{};
    info.usage       = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
    info.size        = arena.m_capacity;
    arena.m_transfer = gpu_transfer_buffer(
        backend.device(), backend.create_transfer_buffer(info));
    if (!arena.m_transfer) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                     "upload_arena: failed to create transfer buffer: %s",
                     SDL_GetError());
        return std::nullopt;
    }
    return arena;
}

void upload_arena::begin(sdl_backend& backend)
{
    m_offset     = 0;
    m_copy_count = 0;
    m_mapped     = static_cast<uint8_t*>(
        backend.map_transfer_buffer(m_transfer.get(), /*cycle=*/true));
}

void upload_arena::flush(sdl_backend& backend, SDL_GPUCopyPass* pass)
{
    if (!m_mapped)
        return;
    backend.unmap_transfer_buffer(m_transfer.get());
    m_mapped = nullptr;

    for (uint32_t i = 0; i < m_copy_count; ++i) {
        const upload_copy& copy = m_copies[i];

        // Cycle a destination only on its first copy this frame: cycling
        // swaps in a fresh backing buffer so last frame's draws keep reading
        // the old one, but doing it again would throw away the copy just made.
        bool first_copy = true;
        for (uint32_t j = 0; j < i; ++j)
            if (m_copies[j].destination == copy.destination)
                first_copy = false;

        SDL_GPUTransferBufferLocation source{};
        source.transfer_buffer = m_transfer.get();
        source.offset          = copy.source_offset;

        SDL_GPUBufferRegion destination{};
        destination.buffer = copy.destination;
        destination.offset = copy.destination_offset;
        destination.size   = copy.size;

        backend.upload_to_buffer(pass, source, destination, first_copy);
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
                              SDL_GPUBuffer* destination,
                              uint32_t       destination_offset)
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
