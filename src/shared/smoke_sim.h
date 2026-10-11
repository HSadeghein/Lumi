#ifndef LUMI_SMOKE_SIM_H
#define LUMI_SMOKE_SIM_H

// HLSL only: what the smoke simulation kernels share (smoke/simulate/; the
// design is section 6 of docs/volumetric_smoke.md).
//
// Coordinates: a kernel thread is one local cell; cell i's centre sits at
// local position i, and at texture coordinate (i + 0.5) / dims. Fields
// written earlier this step are read at their own position; last step's
// fields are read through smoke_step_constants::shift, which is how the
// domain follows the camera without moving any data.
//
// Optional parts, each switched on by a define before the include:
//   LUMI_SMOKE_OBSTACLES - the kernel declares `ObstacleCells`
//       (StructuredBuffer<uint>, one per cell) and `Obstacles`
//       (StructuredBuffer<gpu_smoke_obstacle>);
//   LUMI_SMOKE_SOLID_ONLY - the kernel declares only `ObstacleCells`;
//   LUMI_SMOKE_BRUSH - the kernel declares `Brush`, the accumulator.
#ifndef __cplusplus

#include "smoke_constants.h"
#include "smoke_math.h"

// World-space centre of local cell `cell`.
float3 smoke_cell_centre(smoke_step_constants s, float3 cell)
{
    return s.origin.xyz + (cell + 0.5f) * s.origin.w;
}

// The one-cell shell around the domain: always empty and still, the open
// boundary the smoke drains through and the zero the samplers clamp to.
bool smoke_is_border(int3 cell, uint3 dims)
{
    return any(cell <= 0) || any(cell >= int3(dims) - 1);
}

// Texture coordinate of local position x in a field written this step.
float3 smoke_uvw(float3 x, uint3 dims)
{
    return (x + 0.5f) / float3(dims);
}

// Texture coordinate of local position x in last step's fields.
float3 smoke_previous_uvw(smoke_step_constants s, float3 x)
{
    return (x + s.shift.xyz + 0.5f) / float3(s.dims.xyz);
}

// Fraction left of a falloff that is 1 at distance 0 and 0 at `radius`.
float smoke_falloff(float distance, float radius)
{
    float f = saturate(1.0f - distance / max(radius, 1e-3f));
    return f * f;
}

// How much of the density a blast of `radius` clears at `distance`: all
// of it over the inner half, falling smoothly to none at the radius.
float smoke_blast_clear(float distance, float radius)
{
    return 1.0f - smoothstep(0.5f, 1.0f, distance / max(radius, 1e-3f));
}

// Distance from p to the segment a..b.
float smoke_segment_distance(float3 p, float3 a, float3 b)
{
    float3 ab = b - a;
    float  t  = saturate(dot(p - a, ab) / max(dot(ab, ab), 1e-6f));
    return length(p - (a + ab * t));
}

#if defined(LUMI_SMOKE_OBSTACLES) || defined(LUMI_SMOKE_SOLID_ONLY)

// The obstacle word of local cell `cell`; cells outside the domain are open.
uint smoke_obstacle_at(int3 cell, uint3 dims)
{
    if (any(cell < 0) || any(cell >= int3(dims)))
        return 0u;
    return ObstacleCells[smoke_cell_index(uint3(cell), dims)];
}

bool smoke_solid(uint obstacle)
{
    return (obstacle & SMOKE_OBSTACLE_SOLID) != 0u;
}

#endif

#ifdef LUMI_SMOKE_OBSTACLES

// The velocity a solid cell imposes on the fluid: its obstacle's, which is
// zero for anything that does not move.
float3 smoke_obstacle_velocity(uint obstacle)
{
    uint index = obstacle >> SMOKE_OBSTACLE_INDEX_SHIFT;
    if (index == 0u)
        return float3(0.0f, 0.0f, 0.0f);
    return Obstacles[index - 1u].velocity.xyz;
}

#endif

#ifdef LUMI_SMOKE_BRUSH

// One brush channel of half-grid cell `b`, in its own units.
float smoke_brush_read(smoke_step_constants s, uint3 b, uint channel,
                       float scale)
{
    uint index = s.pass.x + smoke_cell_index(b, s.half_dims.xyz);
    return float(int(Brush[index * SMOKE_BRUSH_UINTS + channel])) / scale;
}

// A brush channel at local cell `cell`, trilinear between the half-grid
// cells around it, so a brush's footprint has no blocky edge.
float smoke_brush_sample(smoke_step_constants s, float3 cell, uint channel,
                         float scale)
{
    float3 hd = float3(s.half_dims.xyz);
    float3 f = clamp((cell + 0.5f) / float(SMOKE_HALF) - 0.5f, 0.0f, hd - 1.0f);
    uint3  i0 = uint3(floor(f));
    uint3  i1 = min(i0 + 1u, s.half_dims.xyz - 1u);
    float3 w  = f - float3(i0);

    float c000 = smoke_brush_read(s, uint3(i0.x, i0.y, i0.z), channel, scale);
    float c100 = smoke_brush_read(s, uint3(i1.x, i0.y, i0.z), channel, scale);
    float c010 = smoke_brush_read(s, uint3(i0.x, i1.y, i0.z), channel, scale);
    float c110 = smoke_brush_read(s, uint3(i1.x, i1.y, i0.z), channel, scale);
    float c001 = smoke_brush_read(s, uint3(i0.x, i0.y, i1.z), channel, scale);
    float c101 = smoke_brush_read(s, uint3(i1.x, i0.y, i1.z), channel, scale);
    float c011 = smoke_brush_read(s, uint3(i0.x, i1.y, i1.z), channel, scale);
    float c111 = smoke_brush_read(s, uint3(i1.x, i1.y, i1.z), channel, scale);
    float c00  = lerp(c000, c100, w.x);
    float c10  = lerp(c010, c110, w.x);
    float c01  = lerp(c001, c101, w.x);
    float c11  = lerp(c011, c111, w.x);
    return lerp(lerp(c00, c10, w.y), lerp(c01, c11, w.y), w.z);
}

#endif

#endif

#endif  // LUMI_SMOKE_SIM_H
