#pragma once

#include <cstddef>
#include <cstdint>

namespace lumi {

// What kind of descriptor a SPIR-V resource variable needs. A texture and a
// sampler declared at the same set and binding (the HLSL convention every
// shader here follows: Texture2D tN + SamplerState sN) merge into one
// combined_image_sampler.
//
// Adding a value touches: reflect_spirv (spirv_reflect.cpp) and the
// descriptor type mapping in render/vk_pipelines.cpp.
enum class spirv_resource_kind : uint32_t {
    uniform_buffer,
    storage_buffer,
    sampled_image,
    storage_image,
    sampler,
    combined_image_sampler,
};
inline constexpr uint32_t SPIRV_RESOURCE_KIND_COUNT = 6;

// The pipeline stage a SPIR-V entry point runs in.
enum class spirv_stage : uint32_t { unknown, vertex, fragment, compute };

// One descriptor binding a shader declares.
struct spirv_binding {
    uint32_t            set     = 0;
    uint32_t            binding = 0;
    spirv_resource_kind kind    = spirv_resource_kind::uniform_buffer;
    // Images only: 2 or 3 for a 2D or 3D texture (SPIR-V Dim 2D / 3D).
    uint32_t dimensions = 2;
};

// The most bindings one shader may declare; the composite pass, the largest,
// has about twenty.
inline constexpr uint32_t SPIRV_MAX_BINDINGS = 64;

// Everything the Vulkan backend needs to know about a shader to build its
// pipeline layout: its stage, its bindings sorted by (set, binding), and a
// compute shader's thread group size.
struct spirv_reflection {
    spirv_stage   stage = spirv_stage::unknown;
    spirv_binding bindings[SPIRV_MAX_BINDINGS]{};
    uint32_t      binding_count = 0;
    uint32_t      local_size[3]{1, 1, 1};
};

// Reads the bindings and stage out of a SPIR-V module of `word_count` 32-bit
// words. Returns false for a module that is not SPIR-V, is truncated, or
// declares more than SPIRV_MAX_BINDINGS bindings. Load time only (it
// allocates a table per result id); a pure function, so it is unit-tested on
// hand-written modules.
[[nodiscard]] bool reflect_spirv(const uint32_t* words, size_t word_count,
                                 spirv_reflection& out);

}  // namespace lumi
