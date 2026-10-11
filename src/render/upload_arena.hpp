#pragma once

#include <cstdint>
#include <optional>

#include "render/gpu_resource.hpp"
#include "render/vulkan_backend.hpp"

namespace lumi {

// Most copies one frame may record. Each is one destination buffer region, so
// this only needs to cover the number of distinct per-frame streams.
inline constexpr uint32_t MAX_UPLOAD_COPIES = 16;

// Byte alignment of every allocation, so a slice can hold any struct the
// shared headers declare (they are 16-byte aligned for HLSL's packing).
inline constexpr uint32_t UPLOAD_ALIGNMENT = 16;

// One recorded upload-buffer -> GPU-buffer copy, replayed by
// upload_arena::flush inside the frame's copy pass.
struct upload_copy {
    vk_buffer* destination        = nullptr;
    uint32_t   source_offset      = 0;
    uint32_t   destination_offset = 0;
    uint32_t   size               = 0;
};

// A typed range of the mapped upload buffer, handed out by
// upload_arena::alloc. Written to directly - there is no CPU-side copy in
// between. `data` is null when the arena had no room left.
template <typename T>
struct upload_span {
    T*       data     = nullptr;
    uint32_t capacity = 0;  // elements
    uint32_t offset   = 0;  // bytes into this frame's copy of the buffer
};

// Every per-frame upload goes through this one upload buffer: bump-allocated
// by whatever needs to stage data, then copied into the GPU-only buffers in a
// single flush. Adding a new per-frame stream means one more allocation, not
// another buffer and another copy block.
//
// The buffer holds one copy per frame in flight (gpu_transfer_usage::upload),
// so this frame's writes never touch what the GPU may still be reading of the
// last one.
//
// RAII: owns the upload buffer. Rule of zero - the gpu_transfer_buffer
// member releases it.
class upload_arena {
   public:
    // At least one byte is always reserved, so an arena nobody allocates
    // from is still valid.
    [[nodiscard]] static std::optional<upload_arena> create(
        vulkan_backend& backend, uint32_t capacity);

    // Points the allocator at this frame's copy of the buffer and resets it.
    void begin(vulkan_backend& backend);

    // Records every copy into `pass`. Must be called once for every begin(),
    // even when nothing was copied.
    void flush(vulkan_backend& backend, vk_copy_pass* pass);

    // Reserves room for `count` elements of T in the mapped buffer.
    template <typename T>
    upload_span<T> alloc(uint32_t count)
    {
        upload_span<T> span;
        uint8_t*       bytes =
            alloc_bytes(static_cast<uint32_t>(count * sizeof(T)), &span.offset);
        if (bytes) {
            span.data     = reinterpret_cast<T*>(bytes);
            span.capacity = count;
        }
        return span;
    }

    // Records a copy of the first `count` elements of `span` into
    // `destination`, `destination_index` elements in. Only what was actually
    // written needs to travel, so a span can be allocated at its capacity and
    // copied at its use.
    template <typename T>
    void copy(const upload_span<T>& span, uint32_t count,
              vk_buffer* destination, uint32_t destination_index = 0)
    {
        if (!span.data || count == 0)
            return;
        copy_bytes(span.offset, static_cast<uint32_t>(count * sizeof(T)),
                   destination,
                   static_cast<uint32_t>(destination_index * sizeof(T)));
    }

    // Untyped core of the two templates above.
    uint8_t* alloc_bytes(uint32_t size, uint32_t* offset);
    void     copy_bytes(uint32_t source_offset, uint32_t size,
                        vk_buffer* destination, uint32_t destination_offset);

   private:
    upload_arena() = default;

    gpu_transfer_buffer m_transfer;
    uint8_t*            m_mapped   = nullptr;  // non-null between begin/flush
    uint32_t            m_capacity = 0;        // bytes
    uint32_t            m_offset   = 0;        // bytes handed out this frame
    upload_copy         m_copies[MAX_UPLOAD_COPIES]{};
    uint32_t            m_copy_count = 0;
};

}  // namespace lumi
