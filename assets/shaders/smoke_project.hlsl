// Smoke kernel: project. One thread per cell. Subtracts the pressure
// gradient from the velocity, which leaves it divergence-free except where
// brushes asked for expansion: smoke flows around obstacles and fills space
// instead of piling up. This is the step's final velocity, which the medium
// is advected by and next step starts from.
//
// Sampled: the advected velocity (point), the solved pressure (point).
// Read: obstacle cells and list. Read-write: the final velocity.
#include "smoke_constants.h"

LUMI_COMPUTE_CONSTANT_BUFFER(smoke_step_constants, Step, 0);
Texture3D<float4> Velocity : register(t0, space0);
SamplerState VelocitySampler : register(s0, space0);
Texture3D<float> Pressure : register(t1, space0);
SamplerState PressureSampler : register(s1, space0);
LUMI_COMPUTE_BUFFER(uint, ObstacleCells, 2);
LUMI_COMPUTE_BUFFER(gpu_smoke_obstacle, Obstacles, 3);
[[vk::image_format("rgba16f")]] RWTexture3D<float4> VelocityOut : register(u0, space1);

#define LUMI_SMOKE_OBSTACLES
#include "smoke_sim.h"

float pressure_at(int3 cell, float own)
{
    if (smoke_solid(smoke_obstacle_at(cell, Step.dims.xyz)))
        return own;
    return Pressure.SampleLevel(PressureSampler, smoke_uvw(float3(cell), Step.dims.xyz), 0.0f);
}

[numthreads(4, 4, 4)]
void main(uint3 id : SV_DispatchThreadID)
{
    uint3 dims = Step.dims.xyz;
    if (any(id >= dims))
        return;

    int3 c        = int3(id);
    uint obstacle = smoke_obstacle_at(c, dims);
    if (smoke_is_border(c, dims)) {
        VelocityOut[id] = float4(0.0f, 0.0f, 0.0f, 0.0f);
        return;
    }
    if (smoke_solid(obstacle)) {
        VelocityOut[id] = float4(smoke_obstacle_velocity(obstacle), 0.0f);
        return;
    }

    float  own      = pressure_at(c, 0.0f);
    float3 gradient = float3(pressure_at(c + int3(1, 0, 0), own) - pressure_at(c - int3(1, 0, 0), own),
                             pressure_at(c + int3(0, 1, 0), own) - pressure_at(c - int3(0, 1, 0), own),
                             pressure_at(c + int3(0, 0, 1), own) - pressure_at(c - int3(0, 0, 1), own)) *
                      (0.5f * Step.shift.w);
    float3 u        = Velocity.SampleLevel(VelocitySampler, smoke_uvw(float3(c), dims), 0.0f).xyz;
    VelocityOut[id] = float4(u - gradient, 0.0f);
}
