#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>

namespace lumi {

// 64-bit FNV-1a: tiny, no table, good enough to tell whether a file changed.
// Not for security or for hash maps with hostile keys.
inline constexpr uint64_t FNV_OFFSET_BASIS = 0xcbf29ce484222325ull;
inline constexpr uint64_t FNV_PRIME        = 0x100000001b3ull;

// Folds `size` bytes into `hash`; start from FNV_OFFSET_BASIS. Chained calls
// hash the concatenation, so several pieces can be folded into one key.
[[nodiscard]] constexpr uint64_t hash_bytes(const void* data, size_t size,
                                            uint64_t hash = FNV_OFFSET_BASIS)
{
    const auto* bytes = static_cast<const unsigned char*>(data);
    for (size_t i = 0; i < size; ++i) {
        hash ^= bytes[i];
        hash *= FNV_PRIME;
    }
    return hash;
}

[[nodiscard]] constexpr uint64_t hash_string(std::string_view text,
                                             uint64_t hash = FNV_OFFSET_BASIS)
{
    for (const char c : text) {
        hash ^= static_cast<unsigned char>(c);
        hash *= FNV_PRIME;
    }
    return hash;
}

}  // namespace lumi
