// Smoke kernel: divergence. One thread per cell. How much fluid leaves each
// cell (central differences), minus the brushes' expansion there: the
// right-hand side the pressure solve removes. A solid neighbour counts with
// its obstacle's velocity, so smoke slides along walls and is pushed by
// movers instead of flowing into them.
//
// Sampled: the advected velocity (point). Read: obstacle cells and list.
// Read-write: the divergence.
#include "smoke_constants.h"

LUMI_COMPUTE_CONSTANT_BUFFER(smoke_step_constants, Step, 0);
Texture3D<float4> Velocity : register(t0, space0);
SamplerState PointSampler : register(s0, space0);
LUMI_COMPUTE_BUFFER(uint, ObstacleCells, 1);
LUMI_COMPUTE_BUFFER(gpu_smoke_obstacle, Obstacles, 2);
[[vk::image_format("r32f")]] RWTexture3D<float> Divergence : register(u0, space1);

#define LUMI_SMOKE_OBSTACLES
#include "smoke_sim.h"

float3 velocity_at(int3 cell)
{
    uint obstacle = smoke_obstacle_at(cell, Step.dims.xyz);
    if (smoke_solid(obstacle))
        return smoke_obstacle_velocity(obstacle);
    return Velocity.SampleLevel(PointSampler, smoke_uvw(float3(cell), Step.dims.xyz), 0.0f).xyz;
}

[numthreads(4, 4, 4)]
void main(uint3 id : SV_DispatchThreadID)
{
    uint3 dims = Step.dims.xyz;
    if (any(id >= dims))
        return;

    int3 c = int3(id);
    if (smoke_is_border(c, dims) || smoke_solid(smoke_obstacle_at(c, dims))) {
        Divergence[id] = 0.0f;
        return;
    }
    float div = (velocity_at(c + int3(1, 0, 0)).x - velocity_at(c - int3(1, 0, 0)).x +
                 velocity_at(c + int3(0, 1, 0)).y - velocity_at(c - int3(0, 1, 0)).y +
                 velocity_at(c + int3(0, 0, 1)).z - velocity_at(c - int3(0, 0, 1)).z) *
                (0.5f * Step.shift.w);
    float expansion = Velocity.SampleLevel(PointSampler, smoke_uvw(float3(c), dims), 0.0f).w;
    Divergence[id]  = div - expansion;
}
