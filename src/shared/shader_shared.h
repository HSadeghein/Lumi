#ifndef LUMI_SHADER_SHARED_H
#define LUMI_SHADER_SHARED_H

// Prelude for headers that are compiled by BOTH the C++ build and the HLSL
// shader compiler, so a constant buffer is declared exactly once and can never
// drift between the two sides.
//
//   C++  : #include "shared/camera_constants.h"   (src/ is on the include path)
//   HLSL : #include "camera_constants.h"          (the shared/ tree is staged
//                                                  next to the executable and
//                                                  passed to Slang as -I)
//
// Rules for anything declared in a shared header:
//   * only float2/float3/float4/float4x4/uint/uint4/int members - no methods, no
//     constructors, no namespaces, no C++ keywords;
//   * keep every member 16-byte aligned (pad float3s out to float4) so HLSL's
//     buffer packing lands on the same offsets the C++ struct does.

#ifdef __cplusplus

#include <cstdint>

#include "core/math.hpp"

// The math types already match HLSL's layout: float4x4 stores m[col * 4 + row],
// which is the column-major packing HLSL uses for matrices in a buffer.
using float2   = lumi::float2;
using float3   = lumi::float3;
using float4   = lumi::float4;
using float4x4 = lumi::float4x4;
using uint4    = lumi::uint4;
using uint     = std::uint32_t;

// C++ has no resource declarations; the shader side turns these into named
// views of the bindless heap (see the HLSL half below).
#define LUMI_CONSTANT_BUFFER(type, name, slot)                    /* nothing */
#define LUMI_FRAGMENT_CONSTANT_BUFFER(type, name, slot)           /* nothing */
#define LUMI_COMPUTE_CONSTANT_BUFFER(type, name, slot)            /* nothing */
#define LUMI_STRUCTURED_BUFFER(type, name, slot)                  /* nothing */
#define LUMI_FRAGMENT_STRUCTURED_BUFFER(type, name, slot)         /* nothing */
#define LUMI_COMPUTE_BUFFER(type, name, slot)                     /* nothing */
#define LUMI_COMPUTE_RW_BUFFER(type, name, slot)                  /* nothing */
#define LUMI_TEXTURE2D(type, name, sampler, slot)                 /* nothing */
#define LUMI_TEXTURE3D(type, name, sampler, slot)                 /* nothing */
#define LUMI_FRAGMENT_TEXTURE2D(type, name, sampler, slot)        /* nothing */
#define LUMI_FRAGMENT_TEXTURE3D(type, name, sampler, slot)        /* nothing */
#define LUMI_FRAGMENT_SHADOW_TEXTURE2D(type, name, sampler, slot) /* nothing */
#define LUMI_COMPUTE_TEXTURE2D(type, name, sampler, slot)         /* nothing */
#define LUMI_COMPUTE_TEXTURE3D(type, name, sampler, slot)         /* nothing */
#define LUMI_COMPUTE_SHADOW_TEXTURE2D(type, name, sampler, slot)  /* nothing */
#define LUMI_COMPUTE_RW_TEXTURE2D(type, format, name, slot)       /* nothing */
#define LUMI_COMPUTE_RW_TEXTURE3D(type, format, name, slot)       /* nothing */

#endif  // __cplusplus

// The bindless binding model, as both sides see it.
//
// Every texture, sampler and storage buffer the backend creates is written
// once, at creation, into one global descriptor set (set 0, bound once per
// command buffer) and gets a fixed index in its array there. Shaders reach
// resources by index, never through a per-draw descriptor set:
//
//   * The arrays ("the heap") are the BINDLESS_* bindings below. Several
//     HLSL declarations may alias one binding (a Texture2D<float> and a
//     Texture2D<float4> both read binding BINDLESS_TEXTURES_2D), which is how
//     one heap serves every element type.
//   * Each draw or dispatch reads a gpu_stage_bindings per stage: what the
//     bind_* calls bound at each slot, as heap indices. The backend writes it
//     into the frame's uniform ring when something changed, and passes where
//     it is in gpu_bindless_push.
//   * Uniform blocks live in that ring too, read as a StructuredBuffer of
//     their own type: a uniform slot holds the block's element index there
//     (byte offset / sizeof block). See vk_commands.cpp.
//
// The LUMI_* declaration macros in shader_shared.h turn a slot into a named
// resource, so shader bodies read `AlbedoTexture.Sample(...)` as before.

// Binding numbers of the heap arrays in set 0. Macros, not constants: HLSL
// attributes ([[vk::binding]]) take only literals.
#define BINDLESS_TEXTURES_2D 0
#define BINDLESS_TEXTURES_3D 1
#define BINDLESS_SAMPLERS 2
#define BINDLESS_STORAGE_TEXTURES_2D 3
#define BINDLESS_STORAGE_TEXTURES_3D 4
#define BINDLESS_BUFFERS 5
#define BINDLESS_BINDING_COUNT 6

// Slots per stage, per kind; the bind_* calls number from 0 in each.
static const uint BINDLESS_UNIFORM_SLOTS         = 16;
static const uint BINDLESS_TEXTURE_SLOTS         = 16;
static const uint BINDLESS_BUFFER_SLOTS          = 16;
static const uint BINDLESS_STORAGE_TEXTURE_SLOTS = 8;

// One stage's bound resources for a draw or dispatch, 4 slots per row: slot
// n is component n % 4 of row n / 4. An unbound slot is 0, which is a
// harmless stand-in in every heap array (a 1x1 texture, a default sampler,
// a zeroed buffer, the ring's zeroed first block).
struct gpu_stage_bindings {
    // Element index of each uniform block in the frame's uniform ring.
    uint4 uniforms[BINDLESS_UNIFORM_SLOTS / 4];
    // Texture/sampler pairs: the texture's index in the 2D or 3D array (the
    // shader's declaration decides which), the sampler's in BINDLESS_SAMPLERS.
    uint4 textures[BINDLESS_TEXTURE_SLOTS / 4];
    uint4 samplers[BINDLESS_TEXTURE_SLOTS / 4];
    // Read-only storage buffers (StructuredBuffer), in BINDLESS_BUFFERS.
    uint4 buffers[BINDLESS_BUFFER_SLOTS / 4];
    // Compute only: what the pass writes, in the storage texture arrays and
    // BINDLESS_BUFFERS.
    uint4 storage_textures[BINDLESS_STORAGE_TEXTURE_SLOTS / 4];
    uint4 rw_buffers[BINDLESS_BUFFER_SLOTS / 4];
};

// The push constants every pipeline shares (one pipeline layout for all).
struct gpu_bindless_push {
    // x = the frame's uniform ring, as an index in BINDLESS_BUFFERS.
    // y = the vertex (or compute) stage's gpu_stage_bindings, z = the
    // fragment stage's: element indices in the ring. w: unused.
    uint4 sections;
};

#ifndef __cplusplus

// The binding model is bindless (above): every resource lives in
// one global descriptor set, and what a draw or dispatch bound at each slot
// reaches the shader as heap indices in a gpu_stage_bindings. Each macro
// below declares a resource *by slot* - the number the matching bind_* or
// push_*_uniform_data call takes, counted from 0 per kind and per stage -
// and names it, so shader bodies use it like any other HLSL resource:
//
//   LUMI_FRAGMENT_CONSTANT_BUFFER(composite_constants, Composite, 0);
//   LUMI_FRAGMENT_TEXTURE2D(float4, AlbedoTexture, AlbedoSampler, 0);
//   ...  AlbedoTexture.Sample(AlbedoSampler, uv) * Composite.exposure ...
//
// Each one aliases its heap array with a declaration of its own type, and
// the name is a global property whose getter picks the element. Slang
// rejects a static global of resource type, or one whose initializer is not
// a compile-time constant, so a property is what stands in for an alias.
// The getters are [ForceInline]: inlined, a uniform block read folds into
// direct loads, while a getter left as a call returns the whole block by
// value and copies its arrays (palette, cascades) into function memory at
// every use. The indices are the same across a draw, so no
// NonUniformResourceIndex is needed. A slot nothing bound reads index 0: a
// harmless zero stand-in.
//
// Kinds, and the call whose slot numbers they use (per stage):
//   *_CONSTANT_BUFFER          uniform block: push_*_uniform_data
//   *_TEXTURE2D / _TEXTURE3D   texture and its sampler: bind_*_samplers; the
//                              SHADOW_ variant's sampler is a
//                              SamplerComparisonState
//   *_STRUCTURED_BUFFER, LUMI_COMPUTE_BUFFER
//                              read-only buffer: bind_*_storage_buffers
//   LUMI_COMPUTE_RW_TEXTURE2D/3D, LUMI_COMPUTE_RW_BUFFER
//                              what a compute pass writes: begin_compute_pass's
//                              textures and its buffers, each from 0
// Unprefixed macros are the vertex stage's.

[[vk::push_constant]] gpu_bindless_push g_lumi_push;

[[vk::binding(BINDLESS_BUFFERS, 0)]]
StructuredBuffer<gpu_stage_bindings> g_lumi_sections[];
property                             gpu_stage_bindings g_lumi_vertex
{
    [ForceInline] get {
        return g_lumi_sections[g_lumi_push.sections.x][g_lumi_push.sections.y];
    }
}
property gpu_stage_bindings g_lumi_fragment
{
    [ForceInline] get {
        return g_lumi_sections[g_lumi_push.sections.x][g_lumi_push.sections.z];
    }
}
// A dispatch has one stage; its bindings are the first section.
#define g_lumi_compute g_lumi_vertex

// Slot `slot` of a uint4[] row set of gpu_stage_bindings.
#define LUMI_SLOT(rows, slot) rows[(slot) / 4][(slot) % 4]
// A global name for `value`, which is evaluated where the name is used.
#define LUMI_ALIAS(type, name, value) \
    property type name                \
    {                                 \
        [ForceInline] get {           \
            return value;             \
        }                             \
    }

// The building blocks; the macros after them pick the stage.
#define LUMI_UNIFORM_IN(stage, type, name, slot)        \
    [[vk::binding(BINDLESS_BUFFERS, 0)]]                \
    StructuredBuffer<type> lumi_heap_##name[];          \
    LUMI_ALIAS(type, name,                              \
               lumi_heap_##name[g_lumi_push.sections.x] \
                               [LUMI_SLOT(stage.uniforms, slot)])
#define LUMI_TEXTURE_IN(stage, heap, texture_type, name, sampler_type, \
                        sampler, slot)                                 \
    [[vk::binding(heap, 0)]] texture_type lumi_heap_##name[];          \
    [[vk::binding(BINDLESS_SAMPLERS, 0)]]                              \
    sampler_type lumi_heap_##sampler[];                                \
    LUMI_ALIAS(texture_type, name,                                     \
               lumi_heap_##name[LUMI_SLOT(stage.textures, slot)])      \
    LUMI_ALIAS(sampler_type, sampler,                                  \
               lumi_heap_##sampler[LUMI_SLOT(stage.samplers, slot)])
#define LUMI_BUFFER_IN(stage, rows, buffer_type, name, slot) \
    [[vk::binding(BINDLESS_BUFFERS, 0)]]                     \
    buffer_type lumi_heap_##name[];                          \
    LUMI_ALIAS(buffer_type, name, lumi_heap_##name[LUMI_SLOT(stage.rows, slot)])
#define LUMI_RW_TEXTURE_IN(heap, texture_type, format, name, slot) \
    [[vk::binding(heap, 0)]] [[vk::image_format(format)]]          \
    texture_type lumi_heap_##name[];                               \
    LUMI_ALIAS(                                                    \
        texture_type, name,                                        \
        lumi_heap_##name[LUMI_SLOT(g_lumi_compute.storage_textures, slot)])

// ---- Vertex stage -------------------------------------------------------------
#define LUMI_CONSTANT_BUFFER(type, name, slot) \
    LUMI_UNIFORM_IN(g_lumi_vertex, type, name, slot)
#define LUMI_STRUCTURED_BUFFER(type, name, slot) \
    LUMI_BUFFER_IN(g_lumi_vertex, buffers, StructuredBuffer<type>, name, slot)
#define LUMI_TEXTURE2D(type, name, sampler, slot)                         \
    LUMI_TEXTURE_IN(g_lumi_vertex, BINDLESS_TEXTURES_2D, Texture2D<type>, \
                    name, SamplerState, sampler, slot)
#define LUMI_TEXTURE3D(type, name, sampler, slot)                         \
    LUMI_TEXTURE_IN(g_lumi_vertex, BINDLESS_TEXTURES_3D, Texture3D<type>, \
                    name, SamplerState, sampler, slot)

// ---- Fragment stage -----------------------------------------------------------
#define LUMI_FRAGMENT_CONSTANT_BUFFER(type, name, slot) \
    LUMI_UNIFORM_IN(g_lumi_fragment, type, name, slot)
#define LUMI_FRAGMENT_STRUCTURED_BUFFER(type, name, slot) \
    LUMI_BUFFER_IN(g_lumi_fragment, buffers, StructuredBuffer<type>, name, slot)
#define LUMI_FRAGMENT_TEXTURE2D(type, name, sampler, slot)                  \
    LUMI_TEXTURE_IN(g_lumi_fragment, BINDLESS_TEXTURES_2D, Texture2D<type>, \
                    name, SamplerState, sampler, slot)
#define LUMI_FRAGMENT_TEXTURE3D(type, name, sampler, slot)                  \
    LUMI_TEXTURE_IN(g_lumi_fragment, BINDLESS_TEXTURES_3D, Texture3D<type>, \
                    name, SamplerState, sampler, slot)
#define LUMI_FRAGMENT_SHADOW_TEXTURE2D(type, name, sampler, slot)           \
    LUMI_TEXTURE_IN(g_lumi_fragment, BINDLESS_TEXTURES_2D, Texture2D<type>, \
                    name, SamplerComparisonState, sampler, slot)

// ---- Compute ------------------------------------------------------------------
#define LUMI_COMPUTE_CONSTANT_BUFFER(type, name, slot) \
    LUMI_UNIFORM_IN(g_lumi_compute, type, name, slot)
#define LUMI_COMPUTE_BUFFER(type, name, slot) \
    LUMI_BUFFER_IN(g_lumi_compute, buffers, StructuredBuffer<type>, name, slot)
#define LUMI_COMPUTE_RW_BUFFER(type, name, slot)                               \
    LUMI_BUFFER_IN(g_lumi_compute, rw_buffers, RWStructuredBuffer<type>, name, \
                   slot)
#define LUMI_COMPUTE_TEXTURE2D(type, name, sampler, slot)                  \
    LUMI_TEXTURE_IN(g_lumi_compute, BINDLESS_TEXTURES_2D, Texture2D<type>, \
                    name, SamplerState, sampler, slot)
#define LUMI_COMPUTE_TEXTURE3D(type, name, sampler, slot)                  \
    LUMI_TEXTURE_IN(g_lumi_compute, BINDLESS_TEXTURES_3D, Texture3D<type>, \
                    name, SamplerState, sampler, slot)
#define LUMI_COMPUTE_SHADOW_TEXTURE2D(type, name, sampler, slot)           \
    LUMI_TEXTURE_IN(g_lumi_compute, BINDLESS_TEXTURES_2D, Texture2D<type>, \
                    name, SamplerComparisonState, sampler, slot)
// `format` is the storage format as SPIR-V spells it ("rgba16f", "r32f",
// ...) and must be the texture's own.
#define LUMI_COMPUTE_RW_TEXTURE2D(type, format, name, slot)             \
    LUMI_RW_TEXTURE_IN(BINDLESS_STORAGE_TEXTURES_2D, RWTexture2D<type>, \
                       format, name, slot)
#define LUMI_COMPUTE_RW_TEXTURE3D(type, format, name, slot)             \
    LUMI_RW_TEXTURE_IN(BINDLESS_STORAGE_TEXTURES_3D, RWTexture3D<type>, \
                       format, name, slot)

// ---- Raw heap access ----------------------------------------------------------
// For data that carries its own heap indices (vulkan_backend::texture_index
// and friends) rather than binding by slot. Index with
// NonUniformResourceIndex(i) when i varies within a draw.
#define LUMI_TEXTURE2D_HEAP(type, name) \
    [[vk::binding(BINDLESS_TEXTURES_2D, 0)]] Texture2D<type> name[]
#define LUMI_TEXTURE3D_HEAP(type, name) \
    [[vk::binding(BINDLESS_TEXTURES_3D, 0)]] Texture3D<type> name[]
#define LUMI_SAMPLER_HEAP(name) \
    [[vk::binding(BINDLESS_SAMPLERS, 0)]] SamplerState name[]
#define LUMI_BUFFER_HEAP(type, name) \
    [[vk::binding(BINDLESS_BUFFERS, 0)]] StructuredBuffer<type> name[]

#endif  // !__cplusplus

#endif  // LUMI_SHADER_SHARED_H
