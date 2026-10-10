// Particle kernel: simulate. One thread per particle in the alive list (the
// alive ones plus this frame's newborns). Ages it, applies gravity, drag,
// curl noise and force fields, moves it, collides it against last frame's
// G-buffer, and then writes:
//   * its new state (Particles);
//   * what it looks like this frame (Render), for the draw passes;
//   * its slot flags (alive, which draw list, shadow, which sub-emitter
//     fires), from which the scan builds every list;
//   * its light, added into the light volume with integer atomics.
//
// Sampled: last frame's depth, normal and material targets.
// Read: effects, curves, force fields, the alive list, counters.
// Read-write: particles, render data, slot flags, the light accumulator.
#include "gbuffer_layout.h"
#include "material_ids.h"
#include "particle_constants.h"

Texture2D<float> DepthTexture : register(t0, space0);
SamplerState DepthSampler : register(s0, space0);
Texture2D<float4> NormalTexture : register(t1, space0);
SamplerState NormalSampler : register(s1, space0);
Texture2D<float> MaterialTexture : register(t2, space0);
SamplerState MaterialSampler : register(s2, space0);

LUMI_COMPUTE_CONSTANT_BUFFER(particle_frame_constants, Frame, 0);
LUMI_COMPUTE_BUFFER(gpu_effect_params, Effects, 3);
LUMI_COMPUTE_BUFFER(float4, Curves, 4);
LUMI_COMPUTE_BUFFER(gpu_force_field, Fields, 5);
LUMI_COMPUTE_BUFFER(uint, AliveList, 6);
LUMI_COMPUTE_BUFFER(uint, Counters, 7);
LUMI_COMPUTE_RW_BUFFER(gpu_particle, Particles, 0);
LUMI_COMPUTE_RW_BUFFER(gpu_particle_render, Render, 1);
LUMI_COMPUTE_RW_BUFFER(uint, Flags, 2);
LUMI_COMPUTE_RW_BUFFER(uint, LightAccum, 3);

#define LUMI_PARTICLE_CURVES
#include "particle_sim.h"

// Impact speed along the normal below which a bounce does not fire the
// collision sub-emitter, so a particle settling on the floor does not fire
// one every frame.
static const float EVENT_IMPACT_SPEED = 20.0f;

// Acceleration from one force field on a particle at p, or `killed`.
float3 apply_force_field(gpu_force_field field, float3 p, inout bool killed)
{
    float3 centre   = field.position_radius.xyz;
    float  radius   = max(field.position_radius.w, 1e-3f);
    float3 dir      = field.direction_strength.xyz;
    float  strength = field.direction_strength.w;
    bool   in_box   = all(p >= field.box_min.xyz) && all(p <= field.box_max.xyz);

    switch (field.info.x) {
        case FORCE_FIELD_ATTRACTOR: {
            float3 d    = centre - p;
            float  dist = length(d);
            if (dist < radius && dist > 1e-3f)
                return d / dist * strength * (1.0f - dist / radius);
            break;
        }
        case FORCE_FIELD_VORTEX: {
            float3 r    = p - centre;
            float3 perp = r - dir * dot(r, dir);
            float  dist = length(perp);
            if (dist < radius && dist > 1e-3f)
                return cross(dir, perp / dist) * strength * (1.0f - dist / radius);
            break;
        }
        case FORCE_FIELD_WIND:
            if (in_box)
                return dir * strength;
            break;
        case FORCE_FIELD_KILL:
            if (in_box)
                killed = true;
            break;
    }
    return float3(0.0f, 0.0f, 0.0f);
}

// Whether a particle at p is behind a surface the camera saw last frame, by
// less than `thickness`. Fills where that surface is and its normal.
bool hit_scene(float3 p, float thickness, out float3 surface, out float3 normal)
{
    surface = p;
    normal  = float3(0.0f, 1.0f, 0.0f);

    float4 clip = mul(Frame.previous_view_projection, float4(p, 1.0f));
    if (clip.w <= 1e-4f)
        return false;
    float3 ndc = clip.xyz / clip.w;
    if (any(abs(ndc.xy) >= 1.0f))
        return false;
    float2 uv = float2(ndc.x * 0.5f + 0.5f, 0.5f - ndc.y * 0.5f);

    uint material = decode_material_id(MaterialTexture.SampleLevel(MaterialSampler, uv, 0.0f));
    if (material == MATERIAL_ID_NONE || material == MATERIAL_ID_PARTICLE)
        return false;

    float  depth = DepthTexture.SampleLevel(DepthSampler, uv, 0.0f);
    float4 world = mul(Frame.previous_inverse_view_projection, float4(ndc.xy, depth, 1.0f));
    surface      = world.xyz / world.w;

    float4 view   = Frame.previous_view_depth;
    float  behind = (dot(p, view.xyz) + view.w) - (dot(surface, view.xyz) + view.w);
    if (behind <= 0.0f || behind > thickness)
        return false;

    normal = decode_normal(NormalTexture.SampleLevel(NormalSampler, uv, 0.0f));
    return true;
}

// Adds a light of `radiance` and `radius` at p into this frame's half of
// the light accumulator. Integer adds, so the sums do not depend on the
// order threads arrive in.
void inject_light(float3 p, float3 radiance, float radius)
{
    float3 cell_f = (p - Frame.light_origin.xyz) / Frame.light_cell.xyz;
    int3   cell   = int3(floor(cell_f));
    uint3  dims   = Frame.light_dims.xyz;
    if (any(cell < 0) || any(cell >= int3(dims)))
        return;

    uint index = Frame.light_dims.w +
                 (uint(cell.z) * dims.y + uint(cell.y)) * dims.x + uint(cell.x);
    uint base  = index * PARTICLE_LIGHT_CELL_UINTS;

    float  luminance = dot(radiance, float3(0.2126f, 0.7152f, 0.0722f));
    uint   weight    = particle_light_fixed(luminance, PARTICLE_LIGHT_WEIGHT_SCALE);
    float3 inside    = saturate(cell_f - float3(cell)) * PARTICLE_LIGHT_POSITION_STEPS;
    radius           = min(radius, Frame.light_cell.w);

    InterlockedAdd(LightAccum[base + 0u], particle_light_fixed(radiance.r, PARTICLE_LIGHT_RADIANCE_SCALE));
    InterlockedAdd(LightAccum[base + 1u], particle_light_fixed(radiance.g, PARTICLE_LIGHT_RADIANCE_SCALE));
    InterlockedAdd(LightAccum[base + 2u], particle_light_fixed(radiance.b, PARTICLE_LIGHT_RADIANCE_SCALE));
    if (weight == 0u)
        return;
    InterlockedAdd(LightAccum[base + 3u], weight);
    InterlockedAdd(LightAccum[base + 4u], uint(inside.x) * weight);
    InterlockedAdd(LightAccum[base + 5u], uint(inside.y) * weight);
    InterlockedAdd(LightAccum[base + 6u], uint(inside.z) * weight);
    InterlockedAdd(LightAccum[base + 7u], uint(radius) * weight);
}

// Slot flags for a particle that fires sub-emitter event `event` (one of
// PARTICLE_EVENT_*) if its effect has one there.
uint event_flags(gpu_effect_params e, uint event)
{
    uint effect = PARTICLE_NO_EFFECT;
    uint count  = 0u;
    if (event == PARTICLE_EVENT_SPAWN) {
        effect = e.sub_effect.x;
        count  = e.sub_count.x;
    } else if (event == PARTICLE_EVENT_DEATH) {
        effect = e.sub_effect.y;
        count  = e.sub_count.y;
    } else if (event == PARTICLE_EVENT_COLLISION) {
        effect = e.sub_effect.z;
        count  = e.sub_count.z;
    }
    if (effect == PARTICLE_NO_EFFECT || count == 0u)
        return 0u;
    return (event << PARTICLE_SLOT_EVENT_SHIFT) |
           (count << PARTICLE_SLOT_CHILDREN_SHIFT);
}

[numthreads(64, 1, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= Counters[PARTICLE_COUNTER_SIMULATE])
        return;

    uint         slot         = AliveList[id.x];
    gpu_particle p            = Particles[slot];
    uint         effect_index = p.misc.x & PARTICLE_EFFECT_MASK;
    uint         state        = p.misc.x & ~PARTICLE_EFFECT_MASK;
    uint         seed         = p.misc.y;
    gpu_effect_params e       = Effects[effect_index];

    // A particle born partway through the frame has a negative age: it has
    // only lived dt + age of this frame's seconds.
    float dt       = Frame.time.x;
    float age      = p.position_age.w;
    float lived_dt = age < 0.0f ? max(dt + age, 0.0f) : dt;
    age += dt;
    float t = age * p.velocity_inv_life.w;

    float3 position = p.position_age.xyz;
    float3 velocity = p.velocity_inv_life.xyz;
    float  rotation = asfloat(p.misc.z);

    // At most one event per particle per frame; a later one wins.
    uint flags = 0u;
    if ((state & PARTICLE_STATE_NEW) != 0u)
        flags = event_flags(e, PARTICLE_EVENT_SPAWN);
    state &= ~PARTICLE_STATE_NEW;

    bool killed      = t >= 1.0f;
    bool collided    = false;
    bool lane_locked = (e.kind.w & PARTICLE_EFFECT_LANE_LOCKED) != 0u;
    float speed_scale = particle_track(e.speed_scale, PARTICLE_TRACK_SPEED_SCALE, seed, t);

    if (!killed && lived_dt > 0.0f && (state & PARTICLE_STATE_STUCK) == 0u) {
        float3 acceleration = e.gravity_inherit.xyz;

        float noise = particle_track(e.noise_strength, PARTICLE_TRACK_NOISE, seed, t);
        if (noise != 0.0f) {
            float  frequency = e.noise.x;
            float3 scroll    = Frame.time.y * e.noise.y * float3(0.31f, 1.0f, 0.17f);
            acceleration += particle_curl_noise((position + scroll) * frequency,
                                                uint(e.noise.z)) * noise;
        }

        for (uint f = 0u; f < Frame.counts.z; ++f)
            if ((Fields[f].info.y & e.physics.y) != 0u)
                acceleration += apply_force_field(Fields[f], position, killed);

        velocity += acceleration * lived_dt;
        float drag = particle_track(e.drag, PARTICLE_TRACK_DRAG, seed, t);
        velocity *= 1.0f / (1.0f + max(drag, 0.0f) * lived_dt);
        if (lane_locked)
            velocity.z = 0.0f;
        position += velocity * speed_scale * lived_dt;

        uint mode = e.physics.x;
        float3 surface, normal;
        if (mode != PARTICLE_COLLISION_NONE && Frame.counts.w != 0u &&
            hit_scene(position, e.collision.z, surface, normal)) {
            float into = dot(velocity, normal);
            if (mode == PARTICLE_COLLISION_KILL) {
                killed   = true;
                collided = true;
            } else if (mode == PARTICLE_COLLISION_STICK) {
                position = surface + normal * 0.5f;
                velocity = float3(0.0f, 0.0f, 0.0f);
                state |= PARTICLE_STATE_STUCK;
                collided = true;
            } else if (into < 0.0f) {
                float3 along = velocity - normal * into;
                velocity     = along * (1.0f - e.collision.y) - normal * into * e.collision.x;
                position     = surface + normal * 0.5f;
                collided     = -into > EVENT_IMPACT_SPEED;
            }
            if (lane_locked)
                velocity.z = 0.0f;
        }
    }

    if (collided) {
        uint event = event_flags(e, PARTICLE_EVENT_COLLISION);
        if (event != 0u)
            flags = event;
    }
    if (killed) {
        // A particle killed by a collision fires its collision sub-emitter
        // if it has one, its death one otherwise.
        uint event = flags >> PARTICLE_SLOT_EVENT_SHIFT & 3u;
        if (!(collided && event == PARTICLE_EVENT_COLLISION))
            flags = event_flags(e, PARTICLE_EVENT_DEATH);
    }

    rotation += particle_track(e.rotation_speed, PARTICLE_TRACK_ROTATION_SPEED, seed, t) * lived_dt;

    p.position_age      = float4(position, age);
    p.velocity_inv_life = float4(velocity, p.velocity_inv_life.w);
    p.misc              = uint4(effect_index | state, seed, asuint(rotation), 0u);
    Particles[slot]     = p;

    if (killed) {
        // Dead: the scan frees the slot and records the event, if any.
        Flags[slot] = flags;
        return;
    }

    float  tc       = saturate(t);
    float4 color    = particle_color(e, seed, tc);
    float  size     = particle_track(e.size, PARTICLE_TRACK_SIZE, seed, tc);
    float  emission = particle_track(e.emission, PARTICLE_TRACK_EMISSION, seed, tc);

    float frames = float(max(e.sprite.w, 1u));
    float frame  = (e.kind.w & PARTICLE_EFFECT_FLIPBOOK_FPS) != 0u
                       ? fmod(max(age, 0.0f) * e.look.z, frames)
                       : min(tc * frames, frames - 0.001f);

    gpu_particle_render r;
    r.position_rotation = float4(position, rotation);
    r.color             = color;
    r.velocity_effect   = float4(velocity * speed_scale, float(effect_index));
    r.size_frame        = float4(size * e.rotation_size_axes.zw, frame, emission);
    Render[slot]        = r;

    // Drawn only when on screen and not fully transparent; a shadow caster
    // off screen can still shadow what is on it.
    float4 clip    = mul(Frame.view_projection, float4(position, 1.0f));
    float  reach   = max(r.size_frame.x, r.size_frame.y) * 2.0f + length(r.velocity_effect.xyz) * e.look.x;
    float  margin  = reach * length(Frame.view_projection[0].xyz) / max(clip.w, 1e-4f);
    bool   visible = clip.w > 1e-4f &&
                     all(abs(clip.xy / clip.w) <= 1.0f + margin) &&
                     color.a > 0.002f;

    flags |= PARTICLE_SLOT_ALIVE;
    if (visible)
        flags |= (e.kind.y + 1u) << PARTICLE_SLOT_CLASS_SHIFT;
    if ((e.kind.w & PARTICLE_EFFECT_CASTS_SHADOW) != 0u && color.a > 0.002f)
        flags |= PARTICLE_SLOT_SHADOW;
    Flags[slot] = flags;

    if ((e.kind.w & PARTICLE_EFFECT_EMITS_LIGHT) != 0u && Frame.light_origin.w > 0.0f) {
        float intensity = particle_track(e.light_intensity, PARTICLE_TRACK_LIGHT_INTENSITY, seed, tc);
        if (intensity > 0.0f) {
            float radius = particle_track(e.light_radius, PARTICLE_TRACK_LIGHT_RADIUS, seed, tc);
            inject_light(position, color.rgb * (intensity * color.a * Frame.light_origin.w), radius);
        }
    }
}
