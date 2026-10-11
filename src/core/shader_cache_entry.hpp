#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace lumi {

// One file a compiled shader was built from - its own source or a header it
// included - and the hash of that file's bytes at the time.
struct shader_cache_dependency {
    std::string path;
    uint64_t    hash = 0;
};

// What the on-disk SPIR-V cache stores per compiled entry point: the
// compiled words, the hash of the compiler and options that made them, and
// every file that went in. The entry is valid exactly while every
// dependency still hashes the same and the options hash matches, so an edit
// to one shared header recompiles only the shaders that include it.
//
// Load-time data, never touched per frame, so it may own strings and
// vectors.
struct shader_cache_entry {
    uint64_t                             options_hash = 0;
    std::vector<shader_cache_dependency> dependencies;
    std::vector<uint32_t>                spirv;
};

// Serializes `entry` into bytes for a cache file. The layout is versioned:
// a file written by another version fails to decode instead of misreading.
[[nodiscard]] std::vector<uint8_t> encode_shader_cache_entry(
    const shader_cache_entry& entry);

// Reads bytes written by encode_shader_cache_entry. Returns false, leaving
// `out` unspecified, for a truncated, foreign or older file.
[[nodiscard]] bool decode_shader_cache_entry(const uint8_t* data, size_t size,
                                             shader_cache_entry& out);

}  // namespace lumi
