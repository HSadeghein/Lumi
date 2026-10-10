// Smoke kernel: advect velocity. One thread per cell. Semi-Lagrangian: each
// cell takes the velocity found where its own velocity carried the fluid
// from one step ago, trilinearly. Solid cells keep their obstacle's
// velocity; w (this step's expansion) stays with its cell.
//
// Sampled: the velocity after forces (linear). Read: obstacle cells and
// list. Read-write: the advected velocity.
#include "smoke_constants.h"

LUMI_COMPUTE_CONSTANT_BUFFER(smoke_step_constants, Step, 0);
Texture3D<float4> Velocity : register(t0, space0);
SamplerState LinearSampler : register(s0, space0);
LUMI_COMPUTE_BUFFER(uint, ObstacleCells, 1);
LUMI_COMPUTE_BUFFER(gpu_smoke_obstacle, Obstacles, 2);
[[vk::image_format("rgba16f")]] RWTexture3D<float4> VelocityOut : register(u0, space1);

#define LUMI_SMOKE_OBSTACLES
#include "smoke_sim.h"

[numthreads(4, 4, 4)]
void main(uint3 id : SV_DispatchThreadID)
{
    uint3 dims = Step.dims.xyz;
    if (any(id >= dims))
        return;

    int3 cell     = int3(id);
    uint obstacle = smoke_obstacle_at(cell, dims);
    if (smoke_is_border(cell, dims)) {
        VelocityOut[id] = float4(0.0f, 0.0f, 0.0f, 0.0f);
        return;
    }
    if (smoke_solid(obstacle)) {
        VelocityOut[id] = float4(smoke_obstacle_velocity(obstacle), 0.0f);
        return;
    }

    float3 c        = float3(id);
    float4 here     = Velocity.SampleLevel(LinearSampler, smoke_uvw(c, dims), 0.0f);
    float3 from     = c - here.xyz * (Step.time.x * Step.shift.w);
    float3 moved    = Velocity.SampleLevel(LinearSampler, smoke_uvw(from, dims), 0.0f).xyz;
    VelocityOut[id] = float4(moved, here.w);
}
