#ifndef LUMI_PARTICLE_MATH_H
#define LUMI_PARTICLE_MATH_H

// The particle maths both sides must agree on bit for bit, compiled by C++
// (tests/test_particles.cpp checks it) and by HLSL (the particle kernels run
// it): the random numbers, the track formula and the light volume's fixed
// point. Kept to plain arithmetic both languages spell the same way.

#include "shader_shared.h"

#ifdef __cplusplus
#define LUMI_PARTICLE_FN inline
#else
#define LUMI_PARTICLE_FN
#endif

// PCG hash (Jarzynski & Olano, 2020): a well-mixed 32-bit integer from any
// other. Stateless, so a particle needs no random state of its own.
LUMI_PARTICLE_FN uint particle_hash(uint value)
{
    uint state = value * 747796405u + 2891336453u;
    uint word  = ((state >> ((state >> 28u) + 4u)) ^ state) * 277803737u;
    return (word >> 22u) ^ word;
}

// A particle's own random number in [0, 1) for `stream`: the same seed and
// stream always give the same number, and different streams are unrelated.
LUMI_PARTICLE_FN float particle_random(uint seed, uint stream)
{
    return float(particle_hash(seed ^ particle_hash(stream + 0x9E3779B9u)) >>
                 8u) *
           (1.0f / 16777216.0f);
}

// The seed of a spawned particle: its emitter's seed and its spawn serial.
LUMI_PARTICLE_FN uint particle_seed(uint emitter_seed, uint serial)
{
    return particle_hash(emitter_seed ^ particle_hash(serial));
}

// Random streams. Each track draws two: range and curve choice.
static const uint PARTICLE_STREAM_LIFETIME = 0u;
static const uint PARTICLE_STREAM_SPEED    = 1u;
static const uint PARTICLE_STREAM_DIR_U    = 2u;
static const uint PARTICLE_STREAM_DIR_V    = 3u;
static const uint PARTICLE_STREAM_SHAPE_U  = 4u;
static const uint PARTICLE_STREAM_SHAPE_V  = 5u;
static const uint PARTICLE_STREAM_SHAPE_W  = 6u;
static const uint PARTICLE_STREAM_ROTATION = 7u;
static const uint PARTICLE_STREAM_TRACKS   = 16u;

static const uint PARTICLE_TRACK_SIZE             = 0u;
static const uint PARTICLE_TRACK_ROTATION_SPEED   = 1u;
static const uint PARTICLE_TRACK_EMISSION         = 2u;
static const uint PARTICLE_TRACK_LIGHT_INTENSITY  = 3u;
static const uint PARTICLE_TRACK_LIGHT_RADIUS     = 4u;
static const uint PARTICLE_TRACK_SPEED_SCALE      = 5u;
static const uint PARTICLE_TRACK_DRAG             = 6u;
static const uint PARTICLE_TRACK_NOISE            = 7u;
static const uint PARTICLE_TRACK_COLOR            = 8u;
static const uint PARTICLE_TRACK_VOLUME_DENSITY   = 9u;
static const uint PARTICLE_TRACK_VOLUME_HEAT      = 10u;
static const uint PARTICLE_TRACK_VOLUME_EXPANSION = 11u;

// The two random numbers of `track` for a particle: x picks within the
// range, y between the two curves.
LUMI_PARTICLE_FN float2 particle_track_randoms(uint seed, uint track)
{
    return float2(
        particle_random(seed, PARTICLE_STREAM_TRACKS + track * 2u),
        particle_random(seed, PARTICLE_STREAM_TRACKS + track * 2u + 1u));
}

// The track formula (see particle_track in core/particle_effect.hpp), given
// the two curves already sampled at the particle's age:
//   lerp(min, max, r.x) * lerp(curve_a, curve_b, r.y)
LUMI_PARTICLE_FN float particle_track_value(float min_value, float max_value,
                                            float curve_a, float curve_b,
                                            float2 r)
{
    return (min_value + (max_value - min_value) * r.x) *
           (curve_a + (curve_b - curve_a) * r.y);
}

// ---- Light volume fixed point -------------------------------------------------
// Particles add their light into the volume with integer atomics: integer
// sums come out the same in any order, so a frame is identical on every run,
// which float atomics would not be.

// Radiance steps per unit: the dimmest light a particle can add is 1/256.
static const float PARTICLE_LIGHT_RADIANCE_SCALE = 256.0f;
// Weight steps per unit of radiance, for the centroid and radius averages.
static const float PARTICLE_LIGHT_WEIGHT_SCALE = 16.0f;
// Steps across one cell for the light's position inside it.
static const float PARTICLE_LIGHT_POSITION_STEPS = 64.0f;

// Truncates: a light just under one step adds nothing.
LUMI_PARTICLE_FN uint particle_light_fixed(float value, float scale)
{
    return value > 0.0f ? uint(value * scale) : 0u;
}

#endif  // LUMI_PARTICLE_MATH_H
