// Smoke kernel: forces. One thread per cell. Last step's velocity plus this
// step's forces, into the other velocity texture:
//   * buoyancy - heat rises, density sinks;
//   * vorticity confinement - spins up the eddies the curl kernel found;
//   * the scene's force fields, for fields on the smoke's layers;
//   * this frame's shots, as an instant push along their line;
//   * the volume brushes' own velocity, imposed in their footprint;
//   * lane damping on z, which keeps a cloud near the lane it started in.
// Solid cells take their obstacle's velocity. The brushes' expansion goes
// into w, for the divergence kernel, and so does a blast's: a radial push
// has no curl, so the pressure solve would take it straight back out - an
// explosion is an expansion, which the solve turns into the outward rush.
//
// Sampled: last step's velocity, the curl, last step's medium (all point).
// Read: obstacle cells and list, force fields, impulses, the brush
// accumulator. Read-write: the next velocity.
#include "particle_fields.h"
#include "smoke_constants.h"

LUMI_COMPUTE_CONSTANT_BUFFER(smoke_step_constants, Step, 0);
Texture3D<float4> VelocityPrevious : register(t0, space0);
SamplerState VelocitySampler : register(s0, space0);
Texture3D<float4> Curl : register(t1, space0);
SamplerState CurlSampler : register(s1, space0);
Texture3D<float4> MediumPrevious : register(t2, space0);
SamplerState MediumSampler : register(s2, space0);
LUMI_COMPUTE_BUFFER(uint, ObstacleCells, 3);
LUMI_COMPUTE_BUFFER(gpu_smoke_obstacle, Obstacles, 4);
LUMI_COMPUTE_BUFFER(gpu_force_field, Fields, 5);
LUMI_COMPUTE_BUFFER(gpu_smoke_impulse, Impulses, 6);
LUMI_COMPUTE_BUFFER(uint, Brush, 7);
[[vk::image_format("rgba16f")]] RWTexture3D<float4> VelocityNext : register(u0, space1);

#define LUMI_SMOKE_OBSTACLES
#define LUMI_SMOKE_BRUSH
#include "smoke_sim.h"

float curl_strength(float3 cell)
{
    return Curl.SampleLevel(CurlSampler, smoke_uvw(cell, Step.dims.xyz), 0.0f).w;
}

[numthreads(4, 4, 4)]
void main(uint3 id : SV_DispatchThreadID)
{
    uint3 dims = Step.dims.xyz;
    if (any(id >= dims))
        return;

    int3 cell     = int3(id);
    uint obstacle = smoke_obstacle_at(cell, dims);
    if (smoke_is_border(cell, dims)) {
        VelocityNext[id] = float4(0.0f, 0.0f, 0.0f, 0.0f);
        return;
    }
    if (smoke_solid(obstacle)) {
        VelocityNext[id] = float4(smoke_obstacle_velocity(obstacle), 0.0f);
        return;
    }

    float  dt  = Step.time.x;
    float3 c   = float3(id);
    float3 p   = smoke_cell_centre(Step, c);
    float3 u   = VelocityPrevious.SampleLevel(VelocitySampler, smoke_previous_uvw(Step, c), 0.0f).xyz;
    float4 med = MediumPrevious.SampleLevel(MediumSampler, smoke_previous_uvw(Step, c), 0.0f);

    // Buoyancy.
    float3 force = float3(0.0f, Step.forces.x * med.y - Step.forces.y * med.x, 0.0f);

    // Vorticity confinement: push along N x w, N pointing up the slope of
    // |w|, which tightens each eddy around its own core.
    float3 eta = float3(curl_strength(c + float3(1, 0, 0)) - curl_strength(c - float3(1, 0, 0)),
                        curl_strength(c + float3(0, 1, 0)) - curl_strength(c - float3(0, 1, 0)),
                        curl_strength(c + float3(0, 0, 1)) - curl_strength(c - float3(0, 0, 1)));
    float eta_length = length(eta);
    if (eta_length > 1e-5f && Step.forces.z > 0.0f) {
        float3 w = Curl.SampleLevel(CurlSampler, smoke_uvw(c, dims), 0.0f).xyz;
        force += Step.forces.z * Step.origin.w * cross(eta / eta_length, w);
    }

    // Force fields; a kill field acts on the medium instead (a sink).
    bool killed = false;
    for (uint f = 0u; f < Step.counts.z; ++f)
        if ((Fields[f].info.y & Step.counts.w) != 0u)
            force += apply_force_field(Fields[f], p, killed);

    u += force * dt;

    // Blasts expand from their centre (a divergence of 3 strength / radius
    // there, which drives an outward flow of about `strength`); shots push
    // along their line at once.
    float blast = 0.0f;
    for (uint i = 0u; i < Step.counts.y; ++i) {
        gpu_smoke_impulse impulse  = Impulses[i];
        float3            from     = impulse.from_radius.xyz;
        float             radius   = impulse.from_radius.w;
        float             strength = impulse.to_strength.w;
        if (impulse.info.x == SMOKE_IMPULSE_BLAST) {
            float r = length(p - from);
            blast += 3.0f * strength / radius * smoke_falloff(r, radius);
        } else {
            float3 to    = impulse.to_strength.xyz;
            float  r     = smoke_segment_distance(p, from, to);
            float3 along = to - from;
            float  span  = length(along);
            if (r < radius * 2.0f && span > 1e-3f)
                u += along / span * strength * 0.25f * smoke_falloff(r, radius * 2.0f);
        }
    }

    // The brushes' velocity, in proportion to how strongly they impose it.
    float weight = smoke_brush_sample(Step, c, SMOKE_BRUSH_WEIGHT, SMOKE_BRUSH_SCALE);
    if (weight > 1e-4f) {
        float3 momentum = float3(
            smoke_brush_sample(Step, c, SMOKE_BRUSH_MOMENTUM + 0u, SMOKE_BRUSH_MOMENTUM_SCALE),
            smoke_brush_sample(Step, c, SMOKE_BRUSH_MOMENTUM + 1u, SMOKE_BRUSH_MOMENTUM_SCALE),
            smoke_brush_sample(Step, c, SMOKE_BRUSH_MOMENTUM + 2u, SMOKE_BRUSH_MOMENTUM_SCALE));
        u = lerp(u, momentum / weight, saturate(weight * Step.decay.y));
    }

    u.z *= 1.0f / (1.0f + Step.forces.w * dt);

    float expansion  = smoke_brush_sample(Step, c, SMOKE_BRUSH_EXPANSION, SMOKE_BRUSH_SCALE);
    VelocityNext[id] = float4(u, expansion + blast);
}
