// Particle kernel: light resolve. One thread per light-volume cell.
//
// Each cell's accumulated particle light becomes one virtual point light at
// the light's radiance-weighted centre, with its weighted radius. The thread
// gathers the virtual lights of its neighbourhood, evaluates them at its own
// cell centre with the same falloff as point lights (lighting.h), and stores
// the result as an L1 spherical harmonic per colour channel:
//   L0  = sum of 0.25 * c        L1 = sum of 0.5 * c * l
// so a surface with normal n receives max(0, L0 + dot(L1, n)) - the clamped
// cosine's projection - and one that ignores its normal receives 4 * L0.
//
// The accumulator has two halves. This frame's particles were added to one;
// this pass reads it and clears the other, which next frame's particles add
// to, so no pass is spent clearing.
//
// Read-write: the three SH atlases, the accumulator.
#include "particle_constants.h"
#include "particle_math.h"

LUMI_COMPUTE_CONSTANT_BUFFER(particle_resolve_constants, Resolve, 0);
[[vk::image_format("rgba16f")]] RWTexture2D<float4> LightR : register(u0, space1);
[[vk::image_format("rgba16f")]] RWTexture2D<float4> LightG : register(u1, space1);
[[vk::image_format("rgba16f")]] RWTexture2D<float4> LightB : register(u2, space1);
LUMI_COMPUTE_RW_BUFFER(uint, LightAccum, 3);

// Matches range_falloff in lighting.h.
float falloff(float distance, float range)
{
    float fade = saturate(1.0f - (distance * distance) / max(range * range, 1e-4f));
    return fade * fade;
}

[numthreads(64, 1, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    uint3 dims  = Resolve.dims.xyz;
    uint  cells = dims.x * dims.y * dims.z;
    if (id.x >= cells)
        return;

    int3 cell = int3(id.x % dims.x, (id.x / dims.x) % dims.y, id.x / (dims.x * dims.y));
    float3 cell_size = Resolve.cell.xyz;
    float3 centre    = Resolve.origin.xyz + (float3(cell) + 0.5f) * cell_size;

    float3 l0 = float3(0.0f, 0.0f, 0.0f);
    float3 l1r = float3(0.0f, 0.0f, 0.0f);
    float3 l1g = float3(0.0f, 0.0f, 0.0f);
    float3 l1b = float3(0.0f, 0.0f, 0.0f);

    int3 reach = int3(Resolve.gather.x, Resolve.gather.x, Resolve.gather.y);
    int3 lo    = max(cell - reach, int3(0, 0, 0));
    int3 hi    = min(cell + reach, int3(dims) - 1);
    for (int z = lo.z; z <= hi.z; ++z) {
        for (int y = lo.y; y <= hi.y; ++y) {
            for (int x = lo.x; x <= hi.x; ++x) {
                uint n    = (uint(z) * dims.y + uint(y)) * dims.x + uint(x);
                uint base = (Resolve.dims.w + n) * PARTICLE_LIGHT_CELL_UINTS;
                uint3 radiance = uint3(LightAccum[base + 0u], LightAccum[base + 1u],
                                       LightAccum[base + 2u]);
                if (all(radiance == 0u))
                    continue;

                uint   weight = LightAccum[base + 3u];
                float3 inside = float3(0.5f, 0.5f, 0.5f);
                float  radius = cell_size.x * (float(Resolve.gather.x) + 0.5f);
                if (weight > 0u) {
                    float w = float(weight);
                    inside  = float3(LightAccum[base + 4u], LightAccum[base + 5u],
                                     LightAccum[base + 6u]) /
                              (w * PARTICLE_LIGHT_POSITION_STEPS);
                    radius  = float(LightAccum[base + 7u]) / w;
                }

                float3 light = Resolve.origin.xyz + (float3(x, y, z) + inside) * cell_size;
                float3 d     = light - centre;
                float  dist  = length(d);
                float  fade  = falloff(dist, radius);
                if (fade <= 0.0f)
                    continue;

                float3 c = float3(radiance) * (fade / PARTICLE_LIGHT_RADIANCE_SCALE);
                float3 l = dist > 1e-3f ? d / dist : float3(0.0f, 0.0f, 0.0f);
                l0 += c * 0.25f;
                l1r += c.r * 0.5f * l;
                l1g += c.g * 0.5f * l;
                l1b += c.b * 0.5f * l;
            }
        }
    }

    // The z slices sit side by side in each 2D atlas.
    uint2 texel = uint2(uint(cell.x) + uint(cell.z) * dims.x, uint(cell.y));
    LightR[texel] = float4(l0.r, l1r);
    LightG[texel] = float4(l0.g, l1g);
    LightB[texel] = float4(l0.b, l1b);

    uint clear = (Resolve.gather.z + id.x) * PARTICLE_LIGHT_CELL_UINTS;
    for (uint k = 0u; k < PARTICLE_LIGHT_CELL_UINTS; ++k)
        LightAccum[clear + k] = 0u;
}
