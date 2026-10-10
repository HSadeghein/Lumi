// Smoke kernel: light environment. One thread per cell, after the shadow
// pass. What light can reach each cell from the sky (docs/volumetric_smoke.md,
// section 7):
//   x = transmittance of the smoke towards the sun, marched one cell a step;
//   y = sky visibility, a short march straight up: tops bright, cores dark;
//   z = ground visibility, the same straight down;
//   w = the scene's sun shadow at the cell, from the cascade atlas, so sun
//       shafts fall through gaps in the level into the smoke.
// The march applies the phase per pixel; composite reads x to cast the
// smoke's shadow onto surfaces.
//
// Sampled: the medium (linear), the shadow atlas (comparison). Read-write:
// the light environment.
#include "shadow_constants.h"
#include "smoke_constants.h"

LUMI_COMPUTE_CONSTANT_BUFFER(smoke_light_constants, Light, 0);
LUMI_COMPUTE_CONSTANT_BUFFER(shadow_constants, Shadow, 1);
Texture3D<float4> Medium : register(t0, space0);
SamplerState LinearSampler : register(s0, space0);
Texture2D<float> ShadowTexture : register(t1, space0);
SamplerComparisonState ShadowSampler : register(s1, space0);
[[vk::image_format("rgba16f")]] RWTexture3D<float4> LightEnv : register(u0, space1);

// Density at world point p; nothing outside the domain.
float density_at(float3 p)
{
    float3 uvw = (p - Light.origin.xyz) / (float3(Light.dims.xyz) * Light.origin.w);
    if (any(uvw < 0.0f) || any(uvw > 1.0f))
        return -1.0f;
    return Medium.SampleLevel(LinearSampler, uvw, 0.0f).x;
}

// Transmittance from p along `direction` over `steps` steps of
// `step_length`.
float transmittance(float3 p, float3 direction, uint steps, float step_length)
{
    float depth = 0.0f;
    for (uint k = 0u; k < steps; ++k) {
        float d = density_at(p + direction * ((float(k) + 0.5f) * step_length));
        if (d < 0.0f)
            break;
        depth += d;
    }
    return exp(-depth * Light.medium.x * step_length);
}

[numthreads(4, 4, 4)]
void main(uint3 id : SV_DispatchThreadID)
{
    uint3 dims = Light.dims.xyz;
    if (any(id >= dims))
        return;

    float  cell = Light.origin.w;
    float3 p    = Light.origin.xyz + (float3(id) + 0.5f) * cell;

    float sun    = 1.0f;
    float shadow = 1.0f;
    if (Light.sun_to_light.w > 0.0f) {
        float3 to_sun = Light.sun_to_light.xyz;
        sun           = transmittance(p, to_sun, Light.counts.z, cell);
        uint cascade;
        shadow = sun_shadow(Shadow, ShadowTexture, ShadowSampler, p, to_sun, 0.0f, cascade);
    }
    float sky    = transmittance(p, float3(0.0f, 1.0f, 0.0f), Light.counts.w, cell * 2.0f);
    float ground = transmittance(p, float3(0.0f, -1.0f, 0.0f), Light.counts.w, cell * 2.0f);
    LightEnv[id] = float4(sun, sky, ground, shadow);
}
