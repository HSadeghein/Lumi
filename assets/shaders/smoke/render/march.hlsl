// Smoke kernel: march. One thread per pixel of the march target (half the
// screen, or one art pixel each for the pixel-art look). Marches the camera
// ray through the smoke domain up to the scene's surface and writes the
// light the smoke scatters towards the camera (rgb, premultiplied) and how
// much of the scene behind still shows through (a); the resolve lays that
// over the scene. Also writes the scene depth it stopped at, which the
// resolve's depth-aware upsampling compares against.
//
// Per sample (docs/volumetric_smoke.md, section 8): density with detail
// noise that churns with the flow, sharpened at its edge, minus the carves,
// faded out towards the domain's x and y faces;
// lit by the sun (phase, octaves, powder, the scene's shadow), the sky
// (occluded by the smoke above and below) and the bounce grid; integrated
// with the energy-conserving step. Bricks with no smoke are skipped whole.
// The start is jittered by a fixed 4x4 Bayer pattern: no temporal history,
// so every frame stands alone and replays exactly.
//
// The obstacle and velocity debug views show a slice of the grid instead.
//
// Sampled: scene depth (point), medium, light env, bounce, velocity
// (linear), detail noise (linear, wrapping), occupancy (point). Read: the
// carves, obstacle cells and list. Read-write: the march colour and depth.
#include "composite_constants.h"
#include "pixel_art.h"
#include "smoke_constants.h"

LUMI_COMPUTE_CONSTANT_BUFFER(smoke_march_constants, March, 0);
LUMI_COMPUTE_TEXTURE2D(float, Depth, DepthSampler, 0);
LUMI_COMPUTE_TEXTURE3D(float4, Medium, MediumSampler, 1);
LUMI_COMPUTE_TEXTURE3D(float4, LightEnv, LightEnvSampler, 2);
LUMI_COMPUTE_TEXTURE3D(float4, Bounce, BounceSampler, 3);
LUMI_COMPUTE_TEXTURE3D(float4, Noise, NoiseSampler, 4);
LUMI_COMPUTE_TEXTURE3D(float, Occupancy, OccupancySampler, 5);
LUMI_COMPUTE_TEXTURE3D(float4, Velocity, VelocitySampler, 6);
LUMI_COMPUTE_BUFFER(gpu_smoke_carve, Carves, 0);
LUMI_COMPUTE_BUFFER(uint, ObstacleCells, 1);
LUMI_COMPUTE_BUFFER(gpu_smoke_obstacle, Obstacles, 2);
LUMI_COMPUTE_RW_TEXTURE2D(float4, "rgba16f", MarchOut, 0);
LUMI_COMPUTE_RW_TEXTURE2D(float, "r32f", MarchDepth, 1);

#include "smoke_sim.h"

// Most samples one ray takes; empty bricks cost none.
static const uint MAX_STEPS = 192u;

// The world point at uv (0..1, v down) and device depth.
float3 unproject(float2 uv, float depth)
{
    float4 clip  = float4(uv.x * 2.0f - 1.0f, 1.0f - uv.y * 2.0f, depth, 1.0f);
    float4 world = mul(March.inverse_view_projection, clip);
    return world.xyz / world.w;
}

// Where the ray from `origin` along `inv_dir` (1 / direction) enters and
// leaves the box lo..hi.
float2 ray_box(float3 origin, float3 inv_dir, float3 lo, float3 hi)
{
    float3 t0 = (lo - origin) * inv_dir;
    float3 t1 = (hi - origin) * inv_dir;
    float3 near_t = min(t0, t1);
    float3 far_t  = max(t0, t1);
    return float2(max(max(near_t.x, near_t.y), near_t.z), min(min(far_t.x, far_t.y), far_t.z));
}

// Detail noise at p, 0..1: two layers scrolled along the flow half a period
// apart, each cross-faded out as it resets, so the detail churns with the
// smoke without ever stretching without bound.
float flow_noise(float3 p, float3 uvw)
{
    float3 v      = Velocity.SampleLevel(VelocitySampler, uvw, 0.0f).xyz;
    float  period = max(March.detail.z, 0.05f);
    float  phase  = frac(March.time.x / period);
    float3 q0     = (p - v * (phase * period)) * March.detail.y;
    float3 q1     = (p - v * (frac(phase + 0.5f) * period)) * March.detail.y + 0.37f;
    float4 n0     = Noise.SampleLevel(NoiseSampler, q0, 0.0f);
    float4 n1     = Noise.SampleLevel(NoiseSampler, q1, 0.0f);
    float  a      = n0.r * 0.7f + n0.g * 0.3f;
    float  b      = n1.r * 0.7f + n1.g * 0.3f;
    return lerp(a, b, abs(1.0f - 2.0f * phase));
}

// p slid along the view ray `dir` onto the plane z = `depth`: carving at
// that point instead of at p cuts the same shape through every depth along
// the line of sight.
float3 along_view(float3 p, float3 dir, float depth)
{
    return abs(dir.z) > 1e-4f ? p - dir * ((p.z - depth) / dir.z) : p;
}

// How much of the smoke at p, seen along `dir`, survives the carves: 0
// inside one, 1 clear of all of them, soft over `softness` world units.
//   * A shot's capsule cuts through the whole depth along the view: from the
//     side, a tunnel across the line of sight would stay hidden behind the
//     smoke in front of it, so it reads as a slit instead.
//   * A mover's box, grown by its padding, cuts its silhouette; one that
//     reveals also cuts everything between it and the camera.
float carve(float3 p, float3 dir)
{
    float keep     = 1.0f;
    float softness = max(March.time.y, 1e-3f);
    for (uint i = 0u; i < March.counts.x; ++i) {
        gpu_smoke_carve c = Carves[i];
        float           distance;
        if (c.info.x == SMOKE_CARVE_CAPSULE) {
            float3 q = along_view(p, dir, (c.a.z + c.b.z) * 0.5f);
            distance = smoke_segment_distance(q, c.a.xyz, c.b.xyz) - c.a.w;
        } else {
            float3 centre = (c.a.xyz + c.b.xyz) * 0.5f;
            // In front of the box (closer to the camera than its middle):
            // slid back onto its middle plane, so the cut reaches the eye.
            float  t = c.info.y != 0u && abs(dir.z) > 1e-4f ? (p.z - centre.z) / dir.z : 0.0f;
            float3 q = t < 0.0f ? p - dir * t : p;
            float3 d = abs(q - centre) - ((c.b.xyz - c.a.xyz) * 0.5f + c.a.w);
            distance = length(max(d, 0.0f)) + min(max(d.x, max(d.y, d.z)), 0.0f);
            // A revealing window fades over three times the softness, so it
            // reads as the smoke thinning around the entity, not a cut-out.
            if (c.info.y != 0u) {
                keep *= smoothstep(-softness, softness * 3.0f, distance);
                continue;
            }
        }
        keep *= smoothstep(0.0f, softness, distance);
    }
    return keep;
}

// 1 inside the domain, falling to 0 over SMOKE_EDGE_FADE cells towards its
// x and y faces' empty border: smoke the domain cuts off thins out instead
// of ending in a straight line. z is left alone: the domain spans the
// lanes' depth, and fading there would thin the front and back lanes.
float edge_fade(float3 uvw)
{
    float2 cells = uvw.xy * float2(March.dims.xy);
    float2 inside = min(cells, float2(March.dims.xy) - cells) - 1.0f;
    float2 fade   = smoothstep(0.0f, 1.0f, saturate(inside / float(SMOKE_EDGE_FADE)));
    // Cubed: thick smoke stays opaque until its density is nearly gone, so
    // a gentler ramp would still end in a visible edge.
    fade = fade * fade * fade;
    return fade.x * fade.y;
}

// A saturated colour for an angle in radians.
float3 hue(float angle)
{
    float h = frac(angle / 6.2831853f);
    return saturate(abs(frac(h + float3(0.0f, 2.0f, 1.0f) / 3.0f) * 6.0f - 3.0f) - 1.0f);
}

// The obstacle and velocity views: the grid's slice at the camera target's
// depth, drawn over everything - a solid's own front face would hide it.
float4 debug_slice(float3 near_point, float3 dir)
{
    if (abs(dir.z) < 1e-5f)
        return float4(0.0f, 0.0f, 0.0f, 1.0f);
    float  t   = (March.time.z - near_point.z) / dir.z;
    float3 p   = near_point + dir * t;
    float3 uvw = (p - March.origin.xyz) / March.extent.xyz;
    if (t < 0.0f || any(uvw < 0.0f) || any(uvw >= 1.0f))
        return float4(0.0f, 0.0f, 0.0f, 1.0f);

    if (March.dims.w == GBUFFER_VIEW_SMOKE_OBSTACLES) {
        uint3 cell     = min(uint3(uvw * float3(March.dims.xyz)), March.dims.xyz - 1u);
        uint  obstacle = ObstacleCells[smoke_cell_index(cell, March.dims.xyz)];
        if ((obstacle & SMOKE_OBSTACLE_SOLID) == 0u)
            return float4(0.0f, 0.0f, 0.0f, 1.0f);
        uint index = obstacle >> SMOKE_OBSTACLE_INDEX_SHIFT;
        float3 v   = index > 0u ? Obstacles[index - 1u].velocity.xyz : float3(0.0f, 0.0f, 0.0f);
        float  speed = length(v);
        float3 color = speed > 1.0f ? hue(atan2(v.y, v.x)) * (0.4f + 0.6f * saturate(speed / 300.0f))
                                    : float3(0.45f, 0.45f, 0.45f);
        return float4(color * 0.8f, 0.2f);
    }
    float3 v     = Velocity.SampleLevel(VelocitySampler, uvw, 0.0f).xyz;
    float  speed = length(v);
    return float4(hue(atan2(v.y, v.x)) * saturate(speed / 200.0f), 0.3f);
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    if (any(id.xy >= March.target.xy))
        return;

    // The nearest scene surface under this texel's footprint, so smoke never
    // leaks over the edge of something in front of it.
    float2 size   = float2(March.target.xy);
    float2 uv     = (float2(id.xy) + 0.5f) / size;
    float2 corner = max(0.5f / size - 0.5f / float2(March.target.zw), 0.0f);
    float  depth  = min(min(Depth.SampleLevel(DepthSampler, uv + float2(-corner.x, -corner.y), 0.0f),
                            Depth.SampleLevel(DepthSampler, uv + float2(corner.x, -corner.y), 0.0f)),
                        min(Depth.SampleLevel(DepthSampler, uv + float2(-corner.x, corner.y), 0.0f),
                            Depth.SampleLevel(DepthSampler, uv + float2(corner.x, corner.y), 0.0f)));
    MarchDepth[id.xy] = depth;

    float3 near_point = unproject(uv, 0.0f);
    float3 dir        = normalize(unproject(uv, 1.0f) - near_point);
    float  t_surface  = dot(unproject(uv, depth) - near_point, dir);

    if (March.dims.w == GBUFFER_VIEW_SMOKE_OBSTACLES || March.dims.w == GBUFFER_VIEW_SMOKE_VELOCITY) {
        MarchOut[id.xy] = debug_slice(near_point, dir);
        return;
    }

    // The domain minus its always-empty border.
    float  cell    = March.origin.w;
    float3 lo      = March.origin.xyz + cell;
    float3 hi      = March.origin.xyz + March.extent.xyz - cell;
    float3 inv_dir = 1.0f / (dir + 1e-7f * (step(0.0f, dir) * 2.0f - 1.0f));
    float2 span    = ray_box(near_point, inv_dir, lo, hi);
    span.x         = max(span.x, 0.0f);
    span.y         = min(span.y, t_surface);

    float3 light         = float3(0.0f, 0.0f, 0.0f);
    float  transmittance = 1.0f;
    if (span.y > span.x) {
        float  step_length = cell * March.scatter_color.w;
        float  t           = span.x + step_length * bayer4(float2(id.xy));
        float  cos_theta   = dot(March.sun_to_light.xyz, dir);
        float  extinction  = March.medium.x;
        float3 brick_size  = float(SMOKE_BRICK) * cell;
        // Smoke sees the sky above it more than the ground below.
        float3 sky_light    = March.ambient_sky.rgb * (0.65f * March.ambient_sky.w);
        float3 ground_light = March.ambient_ground.rgb * (0.35f * March.ambient_sky.w);

        for (uint i = 0u; i < MAX_STEPS && t < span.y; ++i) {
            float3 p   = near_point + dir * t;
            float3 uvw = (p - March.origin.xyz) / March.extent.xyz;

            // A brick with no smoke in or around it: jump to where the ray
            // leaves it.
            if (Occupancy.SampleLevel(OccupancySampler, uvw, 0.0f) <= 0.0f) {
                float3 brick_lo = March.origin.xyz +
                                  floor((p - March.origin.xyz) / brick_size) * brick_size;
                float  exit_t   = ray_box(near_point, inv_dir, brick_lo, brick_lo + brick_size).y;
                t = max(exit_t + 0.01f, t + step_length);
                continue;
            }

            float4 m = Medium.SampleLevel(MediumSampler, uvw, 0.0f);
            if (m.x > 1e-4f) {
                float d = smoke_detail_density(m.x, flow_noise(p, uvw), March.detail.x, March.detail.w) *
                          March.time.w * carve(p, dir) * edge_fade(uvw);
                if (d > 1e-5f) {
                    float  sigma  = d * extinction;
                    float  albedo = smoke_albedo(m.x, m.z, March.medium.y, March.medium.z);
                    float4 env    = LightEnv.SampleLevel(LightEnvSampler, uvw, 0.0f);
                    float  tau    = -log(max(env.x, 1e-4f));
                    float  sun    = env.w *
                                 smoke_sun_scatter(env.x, cos_theta, March.phase.x, March.phase.y,
                                                   March.phase.z, uint(March.octaves.x), March.octaves.y,
                                                   March.octaves.z, March.octaves.w) *
                                 smoke_powder(tau + sigma * cell, March.phase.w);
                    float3 incoming = March.sun_color.rgb * sun +
                                      sky_light * env.y + ground_light * env.z +
                                      Bounce.SampleLevel(BounceSampler, uvw, 0.0f).rgb;
                    float  caught = 1.0f - exp(-sigma * step_length);
                    light += transmittance * caught * albedo * March.scatter_color.rgb * incoming;
                    transmittance *= 1.0f - caught;
                    if (transmittance < 0.005f) {
                        transmittance = 0.0f;
                        break;
                    }
                }
            }
            t += step_length;
        }
    }
    MarchOut[id.xy] = float4(light, transmittance);
}
