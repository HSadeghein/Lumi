#ifndef LUMI_SHADER_SHARED_H
#define LUMI_SHADER_SHARED_H

// Prelude for headers that are compiled by BOTH the C++ build and the HLSL
// shader compiler, so a constant buffer is declared exactly once and can never
// drift between the two sides.
//
//   C++  : #include "shared/camera_constants.h"   (src/ is on the include path)
//   HLSL : #include "camera_constants.h"          (the shared/ tree is staged
//                                                  next to the executable and
//                                                  passed to DXC as -I)
//
// Rules for anything declared in a shared header:
//   * only float2/float3/float4/float4x4/uint/uint4/int members - no methods, no
//     constructors, no namespaces, no C++ keywords;
//   * keep every member 16-byte aligned (pad float3s out to float4) so HLSL's
//     constant-buffer packing lands on the same offsets the C++ struct does.

#ifdef __cplusplus

#include <cstdint>

#include "core/math.hpp"

// The math types already match HLSL's layout: float4x4 stores m[col * 4 + row],
// which is the column-major packing HLSL uses for matrices in a cbuffer.
using float2   = lumi::float2;
using float3   = lumi::float3;
using float4   = lumi::float4;
using float4x4 = lumi::float4x4;
using uint4    = lumi::uint4;
using uint     = std::uint32_t;

// C++ has no register bindings; the shader side turns these into real ones.
#define LUMI_CONSTANT_BUFFER(type, name, slot)            /* nothing */
#define LUMI_FRAGMENT_CONSTANT_BUFFER(type, name, slot)   /* nothing */
#define LUMI_STRUCTURED_BUFFER(type, name, slot)          /* nothing */
#define LUMI_FRAGMENT_STRUCTURED_BUFFER(type, name, slot) /* nothing */
#define LUMI_COMPUTE_CONSTANT_BUFFER(type, name, slot)    /* nothing */
#define LUMI_COMPUTE_BUFFER(type, name, slot)             /* nothing */
#define LUMI_COMPUTE_RW_BUFFER(type, name, slot)          /* nothing */

#else  // HLSL

// SDL_GPU binds vertex/fragment uniform buffers in space1/space3 respectively;
// `slot` is the same index passed to push_vertex_uniform_data.
#define LUMI_CONSTANT_BUFFER(type, name, slot) \
    ConstantBuffer<type> name : register(b##slot, space1)

// `slot` is the same index passed to push_fragment_uniform_data.
#define LUMI_FRAGMENT_CONSTANT_BUFFER(type, name, slot) \
    ConstantBuffer<type> name : register(b##slot, space3)

// Read-only storage buffers bound from the fragment stage live in space2
// after the stage's samplers (and storage textures), so `slot` is the sampler
// count plus the index passed to bind_fragment_storage_buffers.
#define LUMI_FRAGMENT_STRUCTURED_BUFFER(type, name, slot) \
    StructuredBuffer<type> name : register(t##slot, space2)

// Read-only storage buffers bound from the vertex stage share space0 with
// samplers/storage textures (the same index passed to
// bind_vertex_storage_buffers), unlike vertex uniform buffers which use
// space1 above.
#define LUMI_STRUCTURED_BUFFER(type, name, slot) \
    StructuredBuffer<type> name : register(t##slot, space0)

// Compute shaders number their resources per class, each from 0, and SDL_GPU
// binds them by that number, so a kernel's registers must have no gaps (and
// DXC drops unused declarations, so every declared resource must be used):
//   space0 t: sampled textures, then read-only storage buffers - `slot` of a
//             buffer is the kernel's texture count plus its buffer index;
//   space1 u: read-write storage textures, then read-write storage buffers -
//             likewise after the kernel's read-write textures;
//   space2 b: uniform buffers, the index passed to push_compute_uniform_data.
#define LUMI_COMPUTE_CONSTANT_BUFFER(type, name, slot) \
    ConstantBuffer<type> name : register(b##slot, space2)
#define LUMI_COMPUTE_BUFFER(type, name, slot) \
    StructuredBuffer<type> name : register(t##slot, space0)
#define LUMI_COMPUTE_RW_BUFFER(type, name, slot) \
    RWStructuredBuffer<type> name : register(u##slot, space1)

#endif

#endif  // LUMI_SHADER_SHARED_H
