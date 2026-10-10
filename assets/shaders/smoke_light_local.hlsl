// Smoke kernel: local light. One thread per half-grid cell. The light that
// reaches each cell from nearby sources, stored without a phase (local
// lights sit around and inside the smoke, so isotropic is close enough):
//   * every light in the frame's light buffer within range, with the same
//     falloff surfaces get (lighting.h), dimmed by the smoke between - a
//     short march towards the light;
//   * the particle light volume: sparks, flames and muzzle flashes;
//   * glow from hot smoke itself.
// Written twice: as the bounce's fixed source, and as its first iterate.
//
// Sampled: the medium (linear), the particle light volume (linear). Read:
// the lights. Read-write: the bounce source and the first bounce texture.
#include "lighting.h"
#include "particle_light.h"
#include "smoke_constants.h"

LUMI_COMPUTE_CONSTANT_BUFFER(smoke_light_constants, Light, 0);
LUMI_COMPUTE_CONSTANT_BUFFER(particle_light_constants, ParticleLight, 1);
Texture3D<float4> Medium : register(t0, space0);
SamplerState MediumSampler : register(s0, space0);
Texture2D<float4> ParticleLightR : register(t1, space0);
SamplerState ParticleLightSamplerR : register(s1, space0);
Texture2D<float4> ParticleLightG : register(t2, space0);
SamplerState ParticleLightSamplerG : register(s2, space0);
Texture2D<float4> ParticleLightB : register(t3, space0);
SamplerState ParticleLightSamplerB : register(s3, space0);
LUMI_COMPUTE_BUFFER(gpu_light, Lights, 4);
[[vk::image_format("rgba16f")]] RWTexture3D<float4> BounceSource : register(u0, space1);
[[vk::image_format("rgba16f")]] RWTexture3D<float4> Bounce : register(u1, space1);

float4 medium_at(float3 p)
{
    float3 uvw = (p - Light.origin.xyz) / (float3(Light.dims.xyz) * Light.origin.w);
    return Medium.SampleLevel(MediumSampler, saturate(uvw), 0.0f);
}

[numthreads(4, 4, 4)]
void main(uint3 id : SV_DispatchThreadID)
{
    if (any(id >= Light.half_dims.xyz))
        return;

    float  cell = Light.origin.w * float(SMOKE_HALF);
    float3 p    = Light.origin.xyz + (float3(id) + 0.5f) * cell;

    float3 radiance = float3(0.0f, 0.0f, 0.0f);
    uint   steps    = max(Light.counts.y, 1u);
    for (uint i = 0u; i < Light.counts.x; ++i) {
        gpu_light light    = Lights[i];
        float3    to_light = light.position_range.xyz - p;
        float     distance = length(to_light);
        float     range    = light.position_range.w;
        if (distance >= range)
            continue;
        float step_length = distance / float(steps);
        float depth       = 0.0f;
        for (uint k = 0u; k < steps; ++k)
            depth += medium_at(p + to_light * ((float(k) + 0.5f) / float(steps))).x;
        radiance += light.color_intensity.rgb * light.color_intensity.w *
                    range_falloff(distance, range) *
                    exp(-depth * Light.medium.x * step_length);
    }

    float4 r, g, b;
    particle_volume_sample(ParticleLight, ParticleLightR, ParticleLightSamplerR,
                           ParticleLightG, ParticleLightSamplerG, ParticleLightB,
                           ParticleLightSamplerB, p, r, g, b);
    radiance += particle_volume_light(r, g, b, float3(0.0f, 1.0f, 0.0f), true);

    // Hot smoke glows from orange towards yellow-white as it heats up.
    float  heat = medium_at(p).y;
    float3 glow = lerp(float3(1.0f, 0.28f, 0.05f), float3(1.0f, 0.75f, 0.4f), saturate(heat * 0.25f));
    radiance += glow * heat * Light.medium.w;

    BounceSource[id] = float4(radiance, 0.0f);
    Bounce[id]       = float4(radiance, 0.0f);
}
