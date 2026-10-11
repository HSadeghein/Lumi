#ifndef LUMI_PARTICLE_SIM_H
#define LUMI_PARTICLE_SIM_H

// HLSL only: what the emit and simulate kernels share - curve and track
// sampling, spawn shapes, particle initialisation and curl noise. A kernel
// that includes this declares `Curves` (StructuredBuffer<float4>, the baked
// curve rows) first when it samples tracks.
#ifndef __cplusplus

#include "particle_constants.h"
#include "particle_math.h"

static const float PARTICLE_PI = 3.14159265f;

// ---- Directions ----------------------------------------------------------------

// Any two unit vectors that make a right-handed frame with unit `n`.
void particle_basis(float3 n, out float3 t, out float3 b)
{
    float3 up =
        abs(n.y) < 0.99f ? float3(0.0f, 1.0f, 0.0f) : float3(1.0f, 0.0f, 0.0f);
    t = normalize(cross(up, n));
    b = cross(n, t);
}

// A direction within `spread` radians of unit `axis`, uniform over that cap
// of the sphere for the random numbers u, v.
float3 particle_cone(float3 axis, float spread, float u, float v)
{
    float  cos_theta = lerp(1.0f, cos(min(spread, PARTICLE_PI)), u);
    float  sin_theta = sqrt(saturate(1.0f - cos_theta * cos_theta));
    float  phi       = 2.0f * PARTICLE_PI * v;
    float3 t, b;
    particle_basis(axis, t, b);
    return normalize(axis * cos_theta +
                     (t * cos(phi) + b * sin(phi)) * sin_theta);
}

// A uniform direction on the whole sphere.
float3 particle_sphere_direction(float u, float v)
{
    float z   = u * 2.0f - 1.0f;
    float r   = sqrt(saturate(1.0f - z * z));
    float phi = 2.0f * PARTICLE_PI * v;
    return float3(r * cos(phi), r * sin(phi), z);
}

// Distance from the centre for a point uniform in a ball shell whose inner
// radius is (1 - thickness) of `radius`, for random w; `power` is 3 for a
// ball, 2 for a disc.
float particle_shell_radius(float radius, float thickness, float w, float power)
{
    float inner = pow(saturate(1.0f - thickness), power);
    return radius * pow(lerp(inner, 1.0f, w), 1.0f / power);
}

// ---- Spawn shapes --------------------------------------------------------------

// Where on the effect's shape a particle with `seed` is born, relative to
// the emitter, and the direction it leaves in before spread.
void particle_spawn_shape(gpu_effect_params e, uint seed, out float3 offset,
                          out float3 direction)
{
    float  u     = particle_random(seed, PARTICLE_STREAM_SHAPE_U);
    float  v     = particle_random(seed, PARTICLE_STREAM_SHAPE_V);
    float  w     = particle_random(seed, PARTICLE_STREAM_SHAPE_W);
    float3 size  = e.shape_size.xyz;
    float  thick = e.shape_size.w;
    float3 axis  = e.direction_spread.xyz;

    offset    = float3(0.0f, 0.0f, 0.0f);
    direction = axis;

    switch (e.kind.x) {
        case PARTICLE_SHAPE_SPHERE:
        case PARTICLE_SHAPE_HEMISPHERE: {
            float3 d = particle_sphere_direction(u, v);
            if (e.kind.x == PARTICLE_SHAPE_HEMISPHERE && dot(d, axis) < 0.0f)
                d = -d;
            offset    = d * particle_shell_radius(size.x, thick, w, 3.0f);
            direction = d;
            break;
        }
        case PARTICLE_SHAPE_BOX: {
            float3 p = float3(u, v, w) - 0.5f;
            // On a face rather than inside, (1 - thickness) of the time:
            // the largest axis is pushed out to its face.
            float on_face =
                particle_random(seed, PARTICLE_STREAM_SHAPE_W + 100u);
            if (on_face >= thick) {
                float3 a = abs(p);
                if (a.x >= a.y && a.x >= a.z)
                    p.x = sign(p.x) * 0.5f;
                else if (a.y >= a.z)
                    p.y = sign(p.y) * 0.5f;
                else
                    p.z = sign(p.z) * 0.5f;
            }
            offset = p * size;
            break;
        }
        case PARTICLE_SHAPE_CONE:
        case PARTICLE_SHAPE_CIRCLE: {
            float3 t, b;
            particle_basis(axis, t, b);
            float  phi    = 2.0f * PARTICLE_PI * u;
            float3 radial = t * cos(phi) + b * sin(phi);
            offset = radial * particle_shell_radius(size.x, thick, v, 2.0f);
            // A cone leaves along its axis from a disc base; a circle
            // throws outwards in its own plane.
            if (e.kind.x == PARTICLE_SHAPE_CIRCLE)
                direction = radial;
            break;
        }
        case PARTICLE_SHAPE_LINE:
            offset = (u - 0.5f) * size;
            break;
        case PARTICLE_SHAPE_RECT_EDGE: {
            // Walk the perimeter, so each edge gets its share by length.
            float2 half_size = size.xy * 0.5f;
            float  perimeter = 2.0f * (size.x + size.y);
            float  d         = u * perimeter;
            if (d < size.x) {
                offset    = float3(d - half_size.x, half_size.y, 0.0f);
                direction = float3(0.0f, 1.0f, 0.0f);
            } else if (d < size.x + size.y) {
                offset = float3(half_size.x, half_size.y - (d - size.x), 0.0f);
                direction = float3(1.0f, 0.0f, 0.0f);
            } else if (d < 2.0f * size.x + size.y) {
                offset    = float3(half_size.x - (d - size.x - size.y),
                                   -half_size.y, 0.0f);
                direction = float3(0.0f, -1.0f, 0.0f);
            } else {
                offset =
                    float3(-half_size.x,
                           -half_size.y + (d - 2.0f * size.x - size.y), 0.0f);
                direction = float3(-1.0f, 0.0f, 0.0f);
            }
            break;
        }
        default:  // PARTICLE_SHAPE_POINT
            break;
    }
}

// A new particle of effect `effect_index` born at `origin` (the emitter)
// moving with `emitter_velocity`, `age` seconds old (negative: born that much
// before the end of the frame, see particles/simulate/simulate.hlsl).
gpu_particle particle_create(gpu_effect_params e, uint effect_index, uint seed,
                             float3 origin, float3 emitter_velocity, float age)
{
    float3 offset, shape_direction;
    particle_spawn_shape(e, seed, offset, shape_direction);

    float3 direction =
        particle_cone(normalize(shape_direction), e.direction_spread.w,
                      particle_random(seed, PARTICLE_STREAM_DIR_U),
                      particle_random(seed, PARTICLE_STREAM_DIR_V));
    float  speed = lerp(e.lifetime_speed.z, e.lifetime_speed.w,
                        particle_random(seed, PARTICLE_STREAM_SPEED));
    float3 velocity =
        direction * speed + emitter_velocity * e.gravity_inherit.w;

    if ((e.kind.w & PARTICLE_EFFECT_LANE_LOCKED) != 0u) {
        offset.z   = 0.0f;
        velocity.z = 0.0f;
    }

    float lifetime = max(lerp(e.lifetime_speed.x, e.lifetime_speed.y,
                              particle_random(seed, PARTICLE_STREAM_LIFETIME)),
                         1e-3f);
    float rotation = lerp(e.rotation_size_axes.x, e.rotation_size_axes.y,
                          particle_random(seed, PARTICLE_STREAM_ROTATION));

    gpu_particle p;
    p.position_age      = float4(origin + offset, age);
    p.velocity_inv_life = float4(velocity, 1.0f / lifetime);
    p.misc =
        uint4(effect_index | PARTICLE_STATE_NEW, seed, asuint(rotation), 0u);
    return p;
}

#ifdef LUMI_PARTICLE_CURVES

// ---- Tracks (needs Curves) -----------------------------------------------------

// Baked curve `row` at normalised age t, linearly between its samples.
float4 particle_curve(uint row, float t)
{
    float x  = saturate(t) * float(PARTICLE_CURVE_SAMPLES - 1u);
    uint  i0 = uint(x);
    uint  i1 = min(i0 + 1u, PARTICLE_CURVE_SAMPLES - 1u);
    uint  at = row * PARTICLE_CURVE_SAMPLES;
    return lerp(Curves[at + i0], Curves[at + i1], x - float(i0));
}

// Scalar track `track` (one gpu_effect_params row) of track id `id` at age t.
float particle_track(float4 track, uint id, uint seed, float t)
{
    float2 r       = particle_track_randoms(seed, id);
    uint   row_a   = uint(track.z);
    uint   row_b   = uint(track.w);
    float  curve_a = row_a == 0u ? 1.0f : particle_curve(row_a, t).x;
    float  curve_b = row_b == row_a ? curve_a : particle_curve(row_b, t).x;
    return particle_track_value(track.x, track.y, curve_a, curve_b, r);
}

// The colour track at age t: linear rgb and alpha.
float4 particle_color(gpu_effect_params e, uint seed, float t)
{
    float2 r     = particle_track_randoms(seed, PARTICLE_TRACK_COLOR);
    uint   row_a = uint(e.color_rows.x);
    uint   row_b = uint(e.color_rows.y);
    float4 a =
        row_a == 0u ? float4(1.0f, 1.0f, 1.0f, 1.0f) : particle_curve(row_a, t);
    float4 b = row_b == row_a ? a : particle_curve(row_b, t);
    return lerp(e.color_min, e.color_max, r.x) * lerp(a, b, r.y);
}

#endif  // LUMI_PARTICLE_CURVES

// ---- Curl noise ----------------------------------------------------------------

// A cell's value noise corner, in [-1, 1].
float particle_lattice(int3 cell)
{
    uint h = particle_hash(
        uint(cell.x) +
        particle_hash(uint(cell.y) + particle_hash(uint(cell.z))));
    return float(h >> 8u) * (2.0f / 16777216.0f) - 1.0f;
}

// Value noise at p with its analytic gradient (Quilez): x = value, yzw = the
// gradient. Quintic fade, so the gradient is continuous too.
float4 particle_value_noise(float3 p)
{
    int3   i  = int3(floor(p));
    float3 f  = frac(p);
    float3 u  = f * f * f * (f * (f * 6.0f - 15.0f) + 10.0f);
    float3 du = 30.0f * f * f * (f * (f - 2.0f) + 1.0f);

    float a = particle_lattice(i + int3(0, 0, 0));
    float b = particle_lattice(i + int3(1, 0, 0));
    float c = particle_lattice(i + int3(0, 1, 0));
    float d = particle_lattice(i + int3(1, 1, 0));
    float e = particle_lattice(i + int3(0, 0, 1));
    float g = particle_lattice(i + int3(1, 0, 1));
    float h = particle_lattice(i + int3(0, 1, 1));
    float k = particle_lattice(i + int3(1, 1, 1));

    float k1 = b - a;
    float k2 = c - a;
    float k3 = e - a;
    float k4 = a - b - c + d;
    float k5 = a - c - e + h;
    float k6 = a - b - e + g;
    float k7 = -a + b + c - d + e - g - h + k;

    float  value    = a + k1 * u.x + k2 * u.y + k3 * u.z + k4 * u.x * u.y +
                      k5 * u.y * u.z + k6 * u.z * u.x + k7 * u.x * u.y * u.z;
    float3 gradient = du * float3(k1 + k4 * u.y + k6 * u.z + k7 * u.y * u.z,
                                  k2 + k5 * u.z + k4 * u.x + k7 * u.z * u.x,
                                  k3 + k6 * u.x + k5 * u.y + k7 * u.x * u.y);
    return float4(value, gradient);
}

// Divergence-free swirl at p: the cross product of two noise gradients
// (Bridson's curl of a vector potential, in its cheap two-field form), so
// particles eddy around instead of bunching up. Roughly unit length.
float3 particle_curl_noise(float3 p, uint octaves)
{
    float3 curl      = float3(0.0f, 0.0f, 0.0f);
    float  amplitude = 1.0f;
    for (uint o = 0u; o < max(octaves, 1u); ++o) {
        float3 g1 = particle_value_noise(p).yzw;
        float3 g2 = particle_value_noise(p + float3(31.4f, 17.7f, 9.2f)).yzw;
        curl += cross(g1, g2) * amplitude;
        p *= 2.03f;
        amplitude *= 0.5f;
    }
    return curl;
}

#endif

#endif  // LUMI_PARTICLE_SIM_H
