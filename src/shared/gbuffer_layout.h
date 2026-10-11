#ifndef LUMI_GBUFFER_LAYOUT_H
#define LUMI_GBUFFER_LAYOUT_H

// HLSL only: how the G-buffer is laid out, for the shaders that write it and
// the ones that read it back. The target indices match gbuffer.hpp's
// GBUFFER_*_TARGET, and each format's comment is what the C++ side creates it
// as. Lives with the shared headers so every shader includes the same layout
// instead of repeating it.
#ifndef __cplusplus

// What every geometry pipeline's fragment stage writes.
struct GBufferOutput {
    // RGBA8_UNORM. rgb = surface colour, a: unused.
    float4 Albedo : SV_Target0;
    // RGBA16_FLOAT. rgb = emitted radiance, a: unused.
    float4 Emissive : SV_Target1;
    // R8_UNORM. A MATERIAL_ID_* value, stored with encode_material_id.
    float MaterialID : SV_Target2;
    // RGB10A2_UNORM. World-space normal, stored with encode_normal. a: unused.
    float4 Normal : SV_Target3;
};

// The material target is UNORM rather than an integer format so it can be
// read through the same float samplers as every other target. id / 255 lands exactly on one of the 256
// UNORM steps, so the round trip through the target is lossless.
float encode_material_id(uint id)
{
    return float(id) / 255.0f;
}

uint decode_material_id(float stored)
{
    return uint(stored * 255.0f + 0.5f);
}

// Maps each component from [-1, 1] into the target's [0, 1]. Ten bits per
// axis is plenty for diffuse lighting.
float4 encode_normal(float3 normal)
{
    return float4(normalize(normal) * 0.5f + 0.5f, 0.0f);
}

float3 decode_normal(float4 stored)
{
    return normalize(stored.xyz * 2.0f - 1.0f);
}

#endif

#endif  // LUMI_GBUFFER_LAYOUT_H
