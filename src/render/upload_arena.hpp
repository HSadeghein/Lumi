#pragma once

#include <cstdint>

#include <SDL3/SDL.h>

#include "render/sdl_backend.hpp"

namespace lumi {

// Most copies one frame may record. Each is one destination buffer region, so
// this only needs to cover the number of distinct per-frame streams.
inline constexpr uint32_t MAX_UPLOAD_COPIES = 16;

// Byte alignment of every allocation, so a slice can hold any struct the
// shared headers declare (they are 16-byte aligned for HLSL's packing).
inline constexpr uint32_t UPLOAD_ALIGNMENT = 16;

// One recorded transfer-buffer -> GPU-buffer copy, replayed by
// upload_arena_flush inside the frame's copy pass.
struct upload_copy {
    SDL_GPUBuffer* destination        = nullptr;
    uint32_t       source_offset      = 0;
    uint32_t       destination_offset = 0;
    uint32_t       size               = 0;
};

// A typed range of the mapped transfer buffer, handed out by
// upload_arena_alloc. Written to directly - there is no CPU-side copy in
// between. `data` is null when the arena had no room left.
template <typename T>
struct upload_span {
    T*       data     = nullptr;
    uint32_t capacity = 0;  // elements
    uint32_t offset   = 0;  // bytes into the transfer buffer
};

// Every per-frame upload goes through this one transfer buffer: mapped once at
// the start of the frame, bump-allocated by whatever needs to stage data, then
// unmapped and copied into the GPU-only buffers in a single flush. Adding a new
// per-frame stream means one more allocation, not another transfer buffer and
// another copy block.
struct upload_arena {
    SDL_GPUTransferBuffer* transfer = nullptr;
    uint8_t*               mapped   = nullptr;  // non-null between begin/flush
    uint32_t               capacity = 0;        // bytes
    uint32_t               offset   = 0;        // bytes handed out this frame

    upload_copy copies[MAX_UPLOAD_COPIES];
    uint32_t    copy_count = 0;
};

[[nodiscard]] bool upload_arena_init(sdl_backend& backend, upload_arena& arena,
                                     uint32_t capacity);
void upload_arena_shutdown(sdl_backend& backend, upload_arena& arena);

// Maps the transfer buffer for this frame and resets the allocator. Cycles the
// buffer, so the GPU may still be reading last frame's contents meanwhile.
void upload_arena_begin(sdl_backend& backend, upload_arena& arena);

// Unmaps the transfer buffer and records every copy into `pass`. Must be
// called once for every upload_arena_begin, even when nothing was copied.
void upload_arena_flush(sdl_backend& backend, upload_arena& arena,
                        SDL_GPUCopyPass* pass);

// Untyped core of the two templates below.
uint8_t* upload_arena_alloc_bytes(upload_arena& arena, uint32_t size,
                                  uint32_t* offset);
void     upload_arena_copy_bytes(upload_arena& arena, uint32_t source_offset,
                                 uint32_t size, SDL_GPUBuffer* destination,
                                 uint32_t destination_offset);

// Reserves room for `count` elements of T in the mapped transfer buffer.
template <typename T>
upload_span<T> upload_arena_alloc(upload_arena& arena, uint32_t count)
{
    upload_span<T> span;
    uint8_t* bytes = upload_arena_alloc_bytes(
        arena, static_cast<uint32_t>(count * sizeof(T)), &span.offset);
    if (bytes) {
        span.data     = reinterpret_cast<T*>(bytes);
        span.capacity = count;
    }
    return span;
}

// Records a copy of the first `count` elements of `span` into `destination`,
// `destination_index` elements in. Only what was actually written needs to
// travel, so a span can be allocated at its capacity and copied at its use.
template <typename T>
void upload_arena_copy(upload_arena& arena, const upload_span<T>& span,
                       uint32_t count, SDL_GPUBuffer* destination,
                       uint32_t destination_index = 0)
{
    if (!span.data || count == 0)
        return;
    upload_arena_copy_bytes(arena, span.offset,
                            static_cast<uint32_t>(count * sizeof(T)),
                            destination,
                            static_cast<uint32_t>(destination_index * sizeof(T)));
}

}  // namespace lumi
