// Smoke kernel: advect medium. One thread per cell. Carries density, heat,
// soot and decay along the step's final velocity (semi-Lagrangian, from last
// step's medium through the domain shift), then:
//   * decays it - density, soot and decay by each cell's own rate
//     (decay / density, set by the brushes that made it), heat by cooling;
//   * clears it inside kill fields (sinks) and by this frame's blasts;
//   * adds what the volume brushes injected this frame;
//   * empties solid and border cells.
// Last to read the brush accumulator this step, so it also clears the other
// half for next frame's brushes.
//
// Sampled: last step's medium (linear), the final velocity (point). Read:
// obstacle cells, force fields, impulses. Read-write: the next medium, the
// brush accumulator.
#include "particle_fields.h"
#include "smoke_constants.h"

LUMI_COMPUTE_CONSTANT_BUFFER(smoke_step_constants, Step, 0);
Texture3D<float4> MediumPrevious : register(t0, space0);
SamplerState LinearSampler : register(s0, space0);
Texture3D<float4> Velocity : register(t1, space0);
SamplerState PointSampler : register(s1, space0);
LUMI_COMPUTE_BUFFER(uint, ObstacleCells, 2);
LUMI_COMPUTE_BUFFER(gpu_force_field, Fields, 3);
LUMI_COMPUTE_BUFFER(gpu_smoke_impulse, Impulses, 4);
[[vk::image_format("rgba16f")]] RWTexture3D<float4> MediumOut : register(u0, space1);
LUMI_COMPUTE_RW_BUFFER(uint, Brush, 1);

#define LUMI_SMOKE_SOLID_ONLY
#define LUMI_SMOKE_BRUSH
#include "smoke_sim.h"

float4 advected_medium(uint3 id)
{
    uint3 dims = Step.dims.xyz;
    int3  cell = int3(id);
    if (smoke_is_border(cell, dims) || smoke_solid(smoke_obstacle_at(cell, dims)))
        return float4(0.0f, 0.0f, 0.0f, 0.0f);

    float  dt   = Step.time.x;
    float3 c    = float3(id);
    float3 p    = smoke_cell_centre(Step, c);
    float3 u    = Velocity.SampleLevel(PointSampler, smoke_uvw(c, dims), 0.0f).xyz;
    float3 from = c - u * (dt * Step.shift.w);
    float4 m    = MediumPrevious.SampleLevel(LinearSampler, smoke_previous_uvw(Step, from), 0.0f);

    // x density, y heat, z density x soot, w density x decay rate: the
    // products stay products when decayed, since the ratio is unchanged.
    float rate = m.x > 1e-5f ? m.w / m.x : 0.0f;
    float keep = exp2(-dt * rate);
    m.xzw *= keep;
    m.y *= exp(-Step.decay.x * dt);

    bool killed = false;
    for (uint f = 0u; f < Step.counts.z; ++f)
        if ((Fields[f].info.y & Step.counts.w) != 0u)
            apply_force_field(Fields[f], p, killed);
    if (killed)
        m = float4(0.0f, 0.0f, 0.0f, 0.0f);

    for (uint i = 0u; i < Step.counts.y; ++i) {
        gpu_smoke_impulse impulse = Impulses[i];
        if (impulse.info.x != SMOKE_IMPULSE_BLAST)
            continue;
        float r = length(p - impulse.from_radius.xyz);
        m *= 1.0f - impulse.params.x * smoke_blast_clear(r, impulse.from_radius.w);
    }

    m.x += smoke_brush_sample(Step, c, SMOKE_BRUSH_DENSITY, SMOKE_BRUSH_SCALE);
    m.y += smoke_brush_sample(Step, c, SMOKE_BRUSH_HEAT, SMOKE_BRUSH_SCALE);
    m.z += smoke_brush_sample(Step, c, SMOKE_BRUSH_SOOT, SMOKE_BRUSH_SCALE);
    m.w += smoke_brush_sample(Step, c, SMOKE_BRUSH_DECAY, SMOKE_BRUSH_SCALE);
    return max(m, 0.0f);
}

[numthreads(4, 4, 4)]
void main(uint3 id : SV_DispatchThreadID)
{
    if (any(id >= Step.dims.xyz))
        return;

    MediumOut[id] = advected_medium(id);

    // One fine cell per half-grid cell clears it for next frame. Every read
    // of this frame's half happened above or in an earlier pass.
    if (all((id % SMOKE_HALF) == 0u)) {
        uint index = Step.pass.y + smoke_cell_index(id / SMOKE_HALF, Step.half_dims.xyz);
        for (uint c = 0u; c < SMOKE_BRUSH_UINTS; ++c)
            Brush[index * SMOKE_BRUSH_UINTS + c] = 0u;
    }
}
