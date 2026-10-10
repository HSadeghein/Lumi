// Particle kernel: simulate. One thread per particle in the alive list (the
// alive ones plus this frame's newborns). Ages it, applies gravity, drag,
// curl noise and force fields, moves it, collides it against last frame's
// G-buffer, and then writes:
//   * its new state (Particles);
//   * what it looks like this frame (Render), for the draw passes;
//   * its slot flags (alive, which draw list, shadow, which sub-emitter
//     fires), from which the scan builds every list;
//   * its light, added into the light volume with integer atomics;
//   * for volume particles (blend = volume), the smoke it injects, added
//     into the smoke brush accumulator with integer atomics.
//
// Sampled: last frame's depth, normal and material targets; last step's
// smoke velocity, which carries volume particles.
// Read: effects, curves, force fields, the alive list, counters.
// Read-write: particles, render data, slot flags, the light accumulator,
// the smoke brush accumulator.
#include "gbuffer_layout.h"
#include "material_ids.h"
#include "particle_constants.h"
#include "smoke_constants.h"
#include "smoke_math.h"

Texture2D<float> DepthTexture : register(t0, space0);
SamplerState DepthSampler : register(s0, space0);
Texture2D<float4> NormalTexture : register(t1, space0);
SamplerState NormalSampler : register(s1, space0);
Texture2D<float> MaterialTexture : register(t2, space0);
SamplerState MaterialSampler : register(s2, space0);
Texture3D<float4> SmokeFlow : register(t3, space0);
SamplerState SmokeFlowSampler : register(s3, space0);

LUMI_COMPUTE_CONSTANT_BUFFER(particle_frame_constants, Frame, 0);
LUMI_COMPUTE_BUFFER(gpu_effect_params, Effects, 4);
LUMI_COMPUTE_BUFFER(float4, Curves, 5);
LUMI_COMPUTE_BUFFER(gpu_force_field, Fields, 6);
LUMI_COMPUTE_BUFFER(uint, AliveList, 7);
LUMI_COMPUTE_BUFFER(uint, Counters, 8);
LUMI_COMPUTE_RW_BUFFER(gpu_particle, Particles, 0);
LUMI_COMPUTE_RW_BUFFER(gpu_particle_render, Render, 1);
LUMI_COMPUTE_RW_BUFFER(uint, Flags, 2);
LUMI_COMPUTE_RW_BUFFER(uint, LightAccum, 3);
LUMI_COMPUTE_RW_BUFFER(uint, SmokeBrush, 4);

#define LUMI_PARTICLE_CURVES
#include "particle_fields.h"
#include "particle_sim.h"

// Impact speed along the normal below which a bounce does not fire the
// collision sub-emitter, so a particle settling on the floor does not fire
// one every frame.
static const float EVENT_IMPACT_SPEED = 20.0f;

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

// Adds `value` (in the brush's units) to one channel of brush cell `index`.
void add_brush(uint index, uint channel, float value, float scale)
{
    int fixed_value = smoke_brush_fixed(value, scale);
    if (fixed_value != 0)
        InterlockedAdd(SmokeBrush[index * SMOKE_BRUSH_UINTS + channel], uint(fixed_value));
}

// A volume particle's injection into the smoke this frame
// (docs/volumetric_smoke.md, section 4): density, heat, soot and decay at
// their rate times the seconds it lived, expansion and its velocity as they
// are, all weighted by a smooth falloff over the brush cells within half its
// size (at least one cell, at most two and a half).
void splat_volume(gpu_effect_params e, uint seed, float t, float3 p,
                  float3 velocity, float size, float dt)
{
    float4 origin = Frame.smoke_brush_origin;
    if (origin.w <= 0.0f || dt <= 0.0f)
        return;

    float density   = max(particle_track(e.volume_density, PARTICLE_TRACK_VOLUME_DENSITY, seed, t), 0.0f) * dt;
    float heat      = particle_track(e.volume_heat, PARTICLE_TRACK_VOLUME_HEAT, seed, t) * dt;
    float expansion = particle_track(e.volume_expansion, PARTICLE_TRACK_VOLUME_EXPANSION, seed, t);
    float soot      = e.volume_params.x;
    float decay     = e.volume_params.y;
    float transfer  = e.volume_params.z;

    float  cell   = origin.w;
    uint3  dims   = Frame.smoke_brush_dims.xyz;
    float  radius = clamp(size * 0.5f, cell, cell * 2.5f);
    float3 f      = (p - origin.xyz) / cell - 0.5f;
    int3   lo     = max(int3(floor(f - radius / cell)), int3(0, 0, 0));
    int3   hi     = min(int3(ceil(f + radius / cell)), int3(dims) - 1);
    for (int z = lo.z; z <= hi.z; ++z)
        for (int y = lo.y; y <= hi.y; ++y)
            for (int x = lo.x; x <= hi.x; ++x) {
                float3 centre = origin.xyz + (float3(x, y, z) + 0.5f) * cell;
                float  d      = length(centre - p);
                if (d >= radius)
                    continue;
                float k = 1.0f - d * d / (radius * radius);
                k *= k;
                uint index = Frame.smoke_brush_dims.w + (uint(z) * dims.y + uint(y)) * dims.x + uint(x);
                add_brush(index, SMOKE_BRUSH_DENSITY, density * k, SMOKE_BRUSH_SCALE);
                add_brush(index, SMOKE_BRUSH_HEAT, heat * k, SMOKE_BRUSH_SCALE);
                add_brush(index, SMOKE_BRUSH_SOOT, density * soot * k, SMOKE_BRUSH_SCALE);
                add_brush(index, SMOKE_BRUSH_DECAY, density * decay * k, SMOKE_BRUSH_SCALE);
                add_brush(index, SMOKE_BRUSH_EXPANSION, expansion * k, SMOKE_BRUSH_SCALE);
                add_brush(index, SMOKE_BRUSH_WEIGHT, transfer * k, SMOKE_BRUSH_SCALE);
                add_brush(index, SMOKE_BRUSH_MOMENTUM + 0u, velocity.x * transfer * k, SMOKE_BRUSH_MOMENTUM_SCALE);
                add_brush(index, SMOKE_BRUSH_MOMENTUM + 1u, velocity.y * transfer * k, SMOKE_BRUSH_MOMENTUM_SCALE);
                add_brush(index, SMOKE_BRUSH_MOMENTUM + 2u, velocity.z * transfer * k, SMOKE_BRUSH_MOMENTUM_SCALE);
            }
}

// The smoke's velocity at p, last step's: what carries volume particles.
// Zero outside the domain or with no smoke.
float3 smoke_flow(float3 p)
{
    float4 origin = Frame.smoke_flow_origin;
    if (origin.w <= 0.0f)
        return float3(0.0f, 0.0f, 0.0f);
    float3 uvw = (p - origin.xyz) * Frame.smoke_flow_inv_extent.xyz;
    if (any(uvw <= 0.0f) || any(uvw >= 1.0f))
        return float3(0.0f, 0.0f, 0.0f);
    return SmokeFlow.SampleLevel(SmokeFlowSampler, uvw, 0.0f).xyz;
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
        // A volume brush drifts with the smoke it makes, as much as it
        // follows it; its own velocity keeps decaying under drag.
        float3 moving = velocity * speed_scale;
        if (e.kind.y == PARTICLE_BLEND_VOLUME)
            moving = lerp(moving, smoke_flow(position), saturate(e.volume_params.w));
        position += moving * lived_dt;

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

    // A volume particle is never drawn: the smoke it injects is.
    bool volume = e.kind.y == PARTICLE_BLEND_VOLUME;
    flags |= PARTICLE_SLOT_ALIVE;
    if (visible && !volume)
        flags |= (e.kind.y + 1u) << PARTICLE_SLOT_CLASS_SHIFT;
    if ((e.kind.w & PARTICLE_EFFECT_CASTS_SHADOW) != 0u && color.a > 0.002f && !volume)
        flags |= PARTICLE_SLOT_SHADOW;
    Flags[slot] = flags;

    if (volume)
        splat_volume(e, seed, tc, position, velocity * speed_scale, size, lived_dt);

    if ((e.kind.w & PARTICLE_EFFECT_EMITS_LIGHT) != 0u && Frame.light_origin.w > 0.0f) {
        float intensity = particle_track(e.light_intensity, PARTICLE_TRACK_LIGHT_INTENSITY, seed, tc);
        if (intensity > 0.0f) {
            float radius = particle_track(e.light_radius, PARTICLE_TRACK_LIGHT_RADIUS, seed, tc);
            inject_light(position, color.rgb * (intensity * color.a * Frame.light_origin.w), radius);
        }
    }
}
