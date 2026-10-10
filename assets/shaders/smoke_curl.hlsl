// Smoke kernel: curl. One thread per cell. The vorticity of last step's
// velocity, w = curl u, by central differences; smoke_forces turns it into
// vorticity confinement, which puts back the small eddies the coarse grid
// and its smoothing advection lose.
//
// Sampled: last step's velocity (point). Read-write: the curl.
#include "smoke_sim.h"

LUMI_COMPUTE_CONSTANT_BUFFER(smoke_step_constants, Step, 0);
Texture3D<float4> VelocityPrevious : register(t0, space0);
SamplerState PointSampler : register(s0, space0);
[[vk::image_format("rgba16f")]] RWTexture3D<float4> Curl : register(u0, space1);

float3 velocity_at(float3 cell)
{
    return VelocityPrevious.SampleLevel(PointSampler, smoke_previous_uvw(Step, cell), 0.0f).xyz;
}

[numthreads(4, 4, 4)]
void main(uint3 id : SV_DispatchThreadID)
{
    if (any(id >= Step.dims.xyz))
        return;

    float3 c  = float3(id);
    float3 dx = velocity_at(c + float3(1, 0, 0)) - velocity_at(c - float3(1, 0, 0));
    float3 dy = velocity_at(c + float3(0, 1, 0)) - velocity_at(c - float3(0, 1, 0));
    float3 dz = velocity_at(c + float3(0, 0, 1)) - velocity_at(c - float3(0, 0, 1));
    float3 w  = float3(dy.z - dz.y, dz.x - dx.z, dx.y - dy.x) * (0.5f * Step.shift.w);
    Curl[id]  = float4(w, length(w));
}
