// Smoke kernel: light bounce. One thread per half-grid cell, run M times.
// One more bounce of multiple scattering, as diffusion
// (docs/volumetric_smoke.md, section 7):
//   E'(x) = S(x) + sum over the six neighbours n of share(n) E(n)
// where S is the local light (smoke_light_local) and share(n) is what n
// catches of the light passing through it, 1 - exp(-sigma_t h), times the
// part it scatters on rather than absorbs (its albedo), split six ways
// (smoke_bounce_share). Every bounce is weaker than the last: light spreads
// a few cells into the cloud and dies, faster in soot.
//
// Sampled: the previous iterate and the source (point), the medium (linear).
// Read-write: the next iterate.
#include "smoke_constants.h"
#include "smoke_math.h"

LUMI_COMPUTE_CONSTANT_BUFFER(smoke_light_constants, Light, 0);
Texture3D<float4> BounceIn : register(t0, space0);
SamplerState BounceSampler : register(s0, space0);
Texture3D<float4> Source : register(t1, space0);
SamplerState SourceSampler : register(s1, space0);
Texture3D<float4> Medium : register(t2, space0);
SamplerState MediumSampler : register(s2, space0);
[[vk::image_format("rgba16f")]] RWTexture3D<float4> BounceOut : register(u0, space1);

// What half-grid cell n passes on to each neighbour.
float3 passed_on(int3 n)
{
    uint3 dims = Light.half_dims.xyz;
    if (any(n < 0) || any(n >= int3(dims)))
        return float3(0.0f, 0.0f, 0.0f);
    float3 uvw    = (float3(n) + 0.5f) / float3(dims);
    float4 medium = Medium.SampleLevel(MediumSampler, uvw, 0.0f);
    float  h      = Light.origin.w * float(SMOKE_HALF);
    float  share  = smoke_bounce_share(medium.x * Light.medium.x * h,
                                       smoke_albedo(medium.x, medium.z, Light.medium.y, Light.medium.z));
    return BounceIn.SampleLevel(BounceSampler, uvw, 0.0f).rgb * share;
}

[numthreads(4, 4, 4)]
void main(uint3 id : SV_DispatchThreadID)
{
    uint3 dims = Light.half_dims.xyz;
    if (any(id >= dims))
        return;

    int3   c        = int3(id);
    float3 source   = Source.SampleLevel(SourceSampler, (float3(id) + 0.5f) / float3(dims), 0.0f).rgb;
    float3 gathered = passed_on(c + int3(1, 0, 0)) + passed_on(c - int3(1, 0, 0)) +
                      passed_on(c + int3(0, 1, 0)) + passed_on(c - int3(0, 1, 0)) +
                      passed_on(c + int3(0, 0, 1)) + passed_on(c - int3(0, 0, 1));
    BounceOut[id] = float4(source + gathered, 0.0f);
}
