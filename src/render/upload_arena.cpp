#include "render/upload_arena.hpp"

namespace lumi {

bool upload_arena_init(sdl_backend& backend, upload_arena& arena,
                       uint32_t capacity)
{
    // At least one byte: a zero-sized transfer buffer is rejected by some
    // backends, and an arena nobody allocates from is still valid.
    arena.capacity = capacity > 0 ? capacity : 1;

    SDL_GPUTransferBufferCreateInfo info{};
    info.usage     = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
    info.size      = arena.capacity;
    arena.transfer = backend.create_transfer_buffer(info);
    if (!arena.transfer) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                     "upload_arena_init: failed to create transfer buffer: %s",
                     SDL_GetError());
        arena.capacity = 0;
        return false;
    }
    return true;
}

void upload_arena_shutdown(sdl_backend& backend, upload_arena& arena)
{
    if (arena.mapped)
        backend.unmap_transfer_buffer(arena.transfer);
    if (arena.transfer)
        backend.release_transfer_buffer(arena.transfer);
    arena = {};
}

void upload_arena_begin(sdl_backend& backend, upload_arena& arena)
{
    arena.offset     = 0;
    arena.copy_count = 0;
    arena.mapped     = arena.transfer ? static_cast<uint8_t*>(
                                        backend.map_transfer_buffer(
                                            arena.transfer, /*cycle=*/true))
                                      : nullptr;
}

void upload_arena_flush(sdl_backend& backend, upload_arena& arena,
                        SDL_GPUCopyPass* pass)
{
    if (!arena.mapped)
        return;
    backend.unmap_transfer_buffer(arena.transfer);
    arena.mapped = nullptr;

    for (uint32_t i = 0; i < arena.copy_count; ++i) {
        const upload_copy& copy = arena.copies[i];

        // Cycle a destination only on its first copy this frame: cycling
        // swaps in a fresh backing buffer so last frame's draws keep reading
        // the old one, but doing it again would throw away the copy just made.
        bool first_copy = true;
        for (uint32_t j = 0; j < i; ++j)
            if (arena.copies[j].destination == copy.destination)
                first_copy = false;

        SDL_GPUTransferBufferLocation source{};
        source.transfer_buffer = arena.transfer;
        source.offset          = copy.source_offset;

        SDL_GPUBufferRegion destination{};
        destination.buffer = copy.destination;
        destination.offset = copy.destination_offset;
        destination.size   = copy.size;

        backend.upload_to_buffer(pass, source, destination, first_copy);
    }
    arena.copy_count = 0;
}

uint8_t* upload_arena_alloc_bytes(upload_arena& arena, uint32_t size,
                                  uint32_t* offset)
{
    const uint32_t start = (arena.offset + UPLOAD_ALIGNMENT - 1) &
                           ~(UPLOAD_ALIGNMENT - 1);
    if (!arena.mapped || size == 0 || start + size > arena.capacity)
        return nullptr;

    arena.offset = start + size;
    *offset      = start;
    return arena.mapped + start;
}

void upload_arena_copy_bytes(upload_arena& arena, uint32_t source_offset,
                             uint32_t size, SDL_GPUBuffer* destination,
                             uint32_t destination_offset)
{
    if (arena.copy_count >= MAX_UPLOAD_COPIES) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                     "upload_arena_copy: more than %u copies in one frame; "
                     "dropped one",
                     MAX_UPLOAD_COPIES);
        return;
    }
    arena.copies[arena.copy_count++] = {destination, source_offset,
                                        destination_offset, size};
}

}  // namespace lumi
