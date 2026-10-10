// Smoke kernel: pressure. One thread per cell, run N times (one compute
// pass each, since SDL_GPU does not order dispatches within a pass). One
// Jacobi iteration of the Poisson equation lap(p) = div:
//   p = (sum of the six neighbours - div h^2) / 6
// A solid neighbour counts as this cell's own pressure (no flow through a
// wall); the border is held at 0 (open air). The first iteration starts
// from last step's pressure, read through the domain shift, which is most
// of the answer already.
//
// Sampled: the pressure in (point), the divergence (point). Read: obstacle
// cells. Read-write: the pressure out.
#include "smoke_constants.h"

LUMI_COMPUTE_CONSTANT_BUFFER(smoke_step_constants, Step, 0);
Texture3D<float> PressureIn : register(t0, space0);
SamplerState PressureSampler : register(s0, space0);
Texture3D<float> Divergence : register(t1, space0);
SamplerState DivergenceSampler : register(s1, space0);
LUMI_COMPUTE_BUFFER(uint, ObstacleCells, 2);
[[vk::image_format("r32f")]] RWTexture3D<float> PressureOut : register(u0, space1);

#define LUMI_SMOKE_SOLID_ONLY
#include "smoke_sim.h"

float pressure_at(int3 cell, float own)
{
    if (smoke_solid(smoke_obstacle_at(cell, Step.dims.xyz)))
        return own;
    if (smoke_is_border(cell, Step.dims.xyz))
        return 0.0f;
    float3 uvw = Step.pass.z != 0u ? smoke_previous_uvw(Step, float3(cell))
                                   : smoke_uvw(float3(cell), Step.dims.xyz);
    return PressureIn.SampleLevel(PressureSampler, uvw, 0.0f);
}

[numthreads(4, 4, 4)]
void main(uint3 id : SV_DispatchThreadID)
{
    uint3 dims = Step.dims.xyz;
    if (any(id >= dims))
        return;

    int3 c = int3(id);
    if (smoke_is_border(c, dims) || smoke_solid(smoke_obstacle_at(c, dims))) {
        PressureOut[id] = 0.0f;
        return;
    }
    float own = pressure_at(c, 0.0f);
    float sum = pressure_at(c + int3(1, 0, 0), own) + pressure_at(c - int3(1, 0, 0), own) +
                pressure_at(c + int3(0, 1, 0), own) + pressure_at(c - int3(0, 1, 0), own) +
                pressure_at(c + int3(0, 0, 1), own) + pressure_at(c - int3(0, 0, 1), own);
    float h         = Step.origin.w;
    float div       = Divergence.SampleLevel(DivergenceSampler, smoke_uvw(float3(c), dims), 0.0f);
    PressureOut[id] = (sum - div * h * h) / 6.0f;
}
