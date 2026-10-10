// Smoke kernel: noise. Run once, at startup. Bakes the tiling detail noise
// the march erodes the smoke's edges with, 64^3, every octave periodic in
// the texture so it wraps without a seam:
//   r = Perlin-Worley: value-noise fbm remapped by inverted Worley fbm,
//       round billows with soft cores;
//   g = inverted Worley fbm at twice the frequency: fine wisps;
//   b = value-noise fbm; a = 1.
//
// Read-write: the noise texture.
#include "particle_math.h"

static const uint NOISE_SIZE = 64u;

[[vk::image_format("rgba8")]] RWTexture3D<unorm float4> Noise : register(u0, space1);

// Integer lattice point `cell` wrapped to `period` cells.
uint3 wrap(int3 cell, uint period)
{
    int p = int(period);
    return uint3(((cell % p) + p) % p);
}

uint lattice_hash(uint3 cell, uint seed)
{
    return particle_hash(cell.x + particle_hash(cell.y + particle_hash(cell.z + seed)));
}

float hash_unit(uint h)
{
    return float(h >> 8u) * (1.0f / 16777216.0f);
}

// Value noise at p (in cells), periodic over `period` cells, in [0, 1].
float value_noise(float3 p, uint period, uint seed)
{
    int3   i = int3(floor(p));
    float3 f = frac(p);
    float3 u = f * f * f * (f * (f * 6.0f - 15.0f) + 10.0f);
    float  c[8];
    for (uint k = 0u; k < 8u; ++k) {
        int3 o = int3(k & 1u, (k >> 1u) & 1u, (k >> 2u) & 1u);
        c[k]   = hash_unit(lattice_hash(wrap(i + o, period), seed));
    }
    float x00 = lerp(c[0], c[1], u.x);
    float x10 = lerp(c[2], c[3], u.x);
    float x01 = lerp(c[4], c[5], u.x);
    float x11 = lerp(c[6], c[7], u.x);
    return lerp(lerp(x00, x10, u.y), lerp(x01, x11, u.y), u.z);
}

// Distance from p (in cells) to the nearest feature point, one random point
// per cell, periodic over `period` cells. About 0 at a point, 1 between.
float worley(float3 p, uint period, uint seed)
{
    int3  base    = int3(floor(p));
    float nearest = 1e9f;
    for (int z = -1; z <= 1; ++z)
        for (int y = -1; y <= 1; ++y)
            for (int x = -1; x <= 1; ++x) {
                int3   cell  = base + int3(x, y, z);
                uint   h     = lattice_hash(wrap(cell, period), seed);
                float3 feature = float3(cell) + float3(hash_unit(particle_hash(h)),
                                                     hash_unit(particle_hash(h + 1u)),
                                                     hash_unit(particle_hash(h + 2u)));
                nearest = min(nearest, length(p - feature));
            }
    return saturate(nearest);
}

// Inverted Worley fbm over three octaves starting at `period` cells across
// the texture: 1 at the billows' centres.
float worley_fbm(float3 uvw, uint period, uint seed)
{
    return 1.0f - (worley(uvw * float(period), period, seed) * 0.625f +
                   worley(uvw * float(period * 2u), period * 2u, seed + 1u) * 0.25f +
                   worley(uvw * float(period * 4u), period * 4u, seed + 2u) * 0.125f);
}

float value_fbm(float3 uvw, uint period, uint seed)
{
    return value_noise(uvw * float(period), period, seed) * 0.5f +
           value_noise(uvw * float(period * 2u), period * 2u, seed + 1u) * 0.3f +
           value_noise(uvw * float(period * 4u), period * 4u, seed + 2u) * 0.2f;
}

[numthreads(4, 4, 4)]
void main(uint3 id : SV_DispatchThreadID)
{
    if (any(id >= NOISE_SIZE))
        return;

    float3 uvw     = (float3(id) + 0.5f) / float(NOISE_SIZE);
    float  billows = worley_fbm(uvw, 4u, 11u);
    float  value   = value_fbm(uvw, 4u, 23u);
    // Perlin-Worley: the value noise, remapped so the Worley billows carve
    // round shapes into it.
    float perlin_worley = saturate((value - (billows - 1.0f)) / (1.0f - (billows - 1.0f)) - 0.35f) / 0.65f;
    Noise[id] = float4(saturate(perlin_worley), worley_fbm(uvw, 8u, 37u), value, 1.0f);
}
