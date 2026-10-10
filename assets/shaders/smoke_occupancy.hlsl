// Smoke kernel: occupancy. One thread per brick of SMOKE_BRICK^3 cells. The
// most density in the brick and the one cell around it (trilinear sampling
// at a brick's edge reaches that far), so the march can skip any brick that
// is 0 without missing smoke at its border.
//
// Sampled: the medium (point). Read-write: the occupancy bricks.
#include "smoke_sim.h"

LUMI_COMPUTE_CONSTANT_BUFFER(smoke_step_constants, Step, 0);
Texture3D<float4> Medium : register(t0, space0);
SamplerState PointSampler : register(s0, space0);
[[vk::image_format("r16f")]] RWTexture3D<float> Occupancy : register(u0, space1);

[numthreads(4, 4, 4)]
void main(uint3 id : SV_DispatchThreadID)
{
    uint3 dims   = Step.dims.xyz;
    uint3 bricks = dims / SMOKE_BRICK;
    if (any(id >= bricks))
        return;

    int3  lo      = int3(id * SMOKE_BRICK) - 1;
    float densest = 0.0f;
    for (int z = 0; z < int(SMOKE_BRICK) + 2; ++z)
        for (int y = 0; y < int(SMOKE_BRICK) + 2; ++y)
            for (int x = 0; x < int(SMOKE_BRICK) + 2; ++x) {
                float3 cell = clamp(float3(lo + int3(x, y, z)), 0.0f, float3(dims) - 1.0f);
                densest = max(densest, Medium.SampleLevel(PointSampler, smoke_uvw(cell, dims), 0.0f).x);
            }
    Occupancy[id] = densest;
}
