#ifndef LUMI_PARTICLE_LIGHT_H
#define LUMI_PARTICLE_LIGHT_H

// HLSL only: reading the particle light volume (see particles/simulate/light_resolve.hlsl
// for how it is built). Used by lighting/composite.hlsl for every lit pixel and by
// particles/draw.hlsl for lit particles.
#ifndef __cplusplus

#include "particle_constants.h"

// The volume's three L1 spherical harmonics at world point p, one per colour
// channel, trilinearly filtered: bilinear inside a z slice by the sampler,
// linear between the two nearest slices here. Fades to nothing over the
// half cell past the volume's edge, so its border never shows as a seam.
// Each texture is read through its own sampler (the same linear clamp
// sampler bound three times): texture N and sampler N share a binding.
void particle_volume_sample(particle_light_constants volume,
                            Texture2D<float4> red, SamplerState red_sampler,
                            Texture2D<float4> green, SamplerState green_sampler,
                            Texture2D<float4> blue, SamplerState blue_sampler,
                            float3 p, out float4 r, out float4 g, out float4 b)
{
    r = float4(0.0f, 0.0f, 0.0f, 0.0f);
    g = r;
    b = r;
    if (volume.origin.w <= 0.0f)
        return;

    float3 dims    = volume.dims.xyz;
    float3 c       = (p - volume.origin.xyz) / volume.cell.xyz - 0.5f;
    float3 outside = max(max(-0.5f - c, c - (dims - 0.5f)), 0.0f);
    float  fade =
        saturate(1.0f - max(outside.x, max(outside.y, outside.z)) * 2.0f);
    if (fade <= 0.0f)
        return;

    // Clamped to slice centres, so the bilinear filter never reaches into
    // the neighbouring slice of the atlas.
    c               = clamp(c, 0.0f, dims - 1.0f);
    float  z0       = floor(c.z);
    float  z1       = min(z0 + 1.0f, dims.z - 1.0f);
    float  fz       = c.z - z0;
    float2 inv_size = 1.0f / float2(dims.x * dims.z, dims.y);
    float2 uv0      = (float2(c.x + z0 * dims.x, c.y) + 0.5f) * inv_size;
    float2 uv1      = (float2(c.x + z1 * dims.x, c.y) + 0.5f) * inv_size;

    r = lerp(red.SampleLevel(red_sampler, uv0, 0.0f),
             red.SampleLevel(red_sampler, uv1, 0.0f), fz) *
        fade;
    g = lerp(green.SampleLevel(green_sampler, uv0, 0.0f),
             green.SampleLevel(green_sampler, uv1, 0.0f), fz) *
        fade;
    b = lerp(blue.SampleLevel(blue_sampler, uv0, 0.0f),
             blue.SampleLevel(blue_sampler, uv1, 0.0f), fz) *
        fade;
}

// The light the samples carry onto a surface facing `normal`; a surface that
// ignores its normal (a sprite, a particle) takes it from every direction.
float3 particle_volume_light(float4 r, float4 g, float4 b, float3 normal,
                             bool ignore_normal)
{
    if (ignore_normal)
        return 4.0f * float3(r.x, g.x, b.x);
    return max(float3(r.x + dot(r.yzw, normal), g.x + dot(g.yzw, normal),
                      b.x + dot(b.yzw, normal)),
               0.0f);
}

#endif

#endif  // LUMI_PARTICLE_LIGHT_H
