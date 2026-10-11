#pragma once

#include <cstdint>

#include "core/handles.hpp"
#include "core/math.hpp"

namespace lumi {

// A particle effect: everything about how one kind of particle is born, moves,
// looks and dies, as authored data. Effects live in assets/particles/*.particle
// (see assets/particle_effect_io.hpp), are edited in the Particles tab, and
// are baked by the renderer into the GPU form in shared/particle_constants.h.
// The design is in docs/particles.md.
//
// Every enum below follows the engine's enum + table rule. Adding a value
// touches these places, and nothing else:
//   1. the value here, its name in the *_NAMES table, the count;
//   2. the matching constant in shared/particle_constants.h (the renderer
//      static_asserts the two agree in render/particle_system.cpp);
//   3. the shader that switches on it:
//        particle_shape        -> particle_spawn_shape in shared/particle_sim.h
//        particle_blend        -> renderer::draw_particles, the scan's draw
//                                 lists (particle_scan_*.hlsl) and the class
//                                 flags in particles/simulate/simulate.hlsl
//        particle_orient       -> particle_corner in shared/particle_quad.h
//        particle_sprite_shape -> particle_sprite_alpha in shared/particle_quad.h
//        particle_collision    -> particle_collide in particles/simulate/simulate.hlsl
//        force_field_type      -> apply_force_field in particles/simulate/simulate.hlsl
//   4. the editor picks the name up from the table on its own.

// Most effects the asset pool holds; the GPU effect buffer is sized to match.
inline constexpr uint32_t MAX_PARTICLE_EFFECTS = 128;

// Where new particles appear, and which way they first move.
enum class particle_shape : uint32_t {
    // At the emitter, moving along `direction` give or take `spread`.
    point = 0,
    // In a ball of radius shape_size.x, moving outwards.
    sphere,
    // The half of that ball on the `direction` side.
    hemisphere,
    // In a box of shape_size, moving along `direction`.
    box,
    // At the emitter, moving within `spread` of `direction`; a cone of
    // directions rather than of positions.
    cone,
    // On a disc of radius shape_size.x facing `direction`, moving outwards
    // in its plane.
    circle,
    // On the segment from -shape_size/2 to +shape_size/2, along `direction`.
    line,
    // On the outline of a shape_size.x by shape_size.y rectangle in the lane
    // plane, moving outwards: the edge of a sprite, a door, a window.
    rect_edge,
};
inline constexpr uint32_t    PARTICLE_SHAPE_COUNT                       = 8;
inline constexpr const char* PARTICLE_SHAPE_NAMES[PARTICLE_SHAPE_COUNT] = {
    "point", "sphere", "hemisphere", "box",
    "cone",  "circle", "line",       "rect_edge",
};

// How particles are composited, which also decides which pass draws them.
enum class particle_blend : uint32_t {
    // Light added to the HDR scene after composite. Order-independent, no
    // sort: sparks, embers, magic.
    additive = 0,
    // Premultiplied alpha over the HDR scene, sorted back to front: smoke,
    // dust, anything that hides what is behind it.
    alpha,
    // Alpha-tested into the G-buffer, so the composite pass lights and
    // shadows them like any sprite: debris, shards, leaves.
    solid,
    // Not drawn: invisible brushes that inject smoke into the volumetric
    // smoke grid (the effect's `volume` fields), which carries them and is
    // drawn instead. See docs/volumetric_smoke.md.
    volume,
};
inline constexpr uint32_t    PARTICLE_BLEND_COUNT                       = 4;
inline constexpr const char* PARTICLE_BLEND_NAMES[PARTICLE_BLEND_COUNT] = {
    "additive", "alpha", "solid", "volume"};

// Which way each particle's quad faces.
enum class particle_orient : uint32_t {
    // Facing the camera, turned by the particle's rotation.
    billboard = 0,
    // Facing the camera, long axis along the on-screen velocity and
    // stretched by speed: sparks, rain, streaks.
    velocity_stretch,
    // Lying in the lane (xy) plane, whatever the camera does.
    lane_flat,
    // Facing `orient_axis`: a ground decal, a shockwave ring.
    fixed_axis,
};
inline constexpr uint32_t    PARTICLE_ORIENT_COUNT                        = 4;
inline constexpr const char* PARTICLE_ORIENT_NAMES[PARTICLE_ORIENT_COUNT] = {
    "billboard", "velocity_stretch", "lane_flat", "fixed_axis"};

// The procedural image a particle draws when its effect has no texture.
enum class particle_sprite_shape : uint32_t {
    soft_circle = 0,
    circle,
    square,
    ring,
    // A soft-ended streak, brightest along its long axis.
    spark,
};
inline constexpr uint32_t PARTICLE_SPRITE_SHAPE_COUNT = 5;
inline constexpr const char*
    PARTICLE_SPRITE_SHAPE_NAMES[PARTICLE_SPRITE_SHAPE_COUNT] = {
        "soft_circle", "circle", "square", "ring", "spark"};

// What a particle does when it hits the scene. Collision is against the
// previous frame's G-buffer depth: whatever the camera saw is solid.
enum class particle_collision : uint32_t {
    none = 0,
    // Reflects off the surface, losing speed by restitution and friction.
    bounce,
    // Dies on contact.
    kill,
    // Stops where it hit and stays until its lifetime ends.
    stick,
};
inline constexpr uint32_t PARTICLE_COLLISION_COUNT = 4;
inline constexpr const char*
    PARTICLE_COLLISION_NAMES[PARTICLE_COLLISION_COUNT] = {"none", "bounce",
                                                          "kill", "stick"};

// How a flipbook texture advances through its frames.
enum class particle_flipbook_mode : uint32_t {
    // Once over the particle's life.
    over_life = 0,
    // At flipbook_fps, looping.
    fps,
};
inline constexpr uint32_t PARTICLE_FLIPBOOK_MODE_COUNT = 2;
inline constexpr const char*
    PARTICLE_FLIPBOOK_MODE_NAMES[PARTICLE_FLIPBOOK_MODE_COUNT] = {"over_life",
                                                                  "fps"};

// What a scene force field does to the particles inside it (see the
// particle_force_field component).
enum class force_field_type : uint32_t {
    // Pulls towards the field's centre within its radius; negative strength
    // pushes away.
    attractor = 0,
    // Swirls around the axis `direction` through the centre, within radius.
    vortex,
    // Pushes along `direction` everywhere inside the entity's box.
    wind,
    // Kills every particle inside the entity's box.
    kill,
};
inline constexpr uint32_t    FORCE_FIELD_TYPE_COUNT                         = 4;
inline constexpr const char* FORCE_FIELD_TYPE_NAMES[FORCE_FIELD_TYPE_COUNT] = {
    "attractor", "vortex", "wind", "kill"};

// ---- Tracks ------------------------------------------------------------------

inline constexpr uint32_t PARTICLE_CURVE_MAX_KEYS = 8;

// One point of a curve: `value` at normalised age `t`. Scalar curves use x.
struct particle_curve_key {
    float  t = 0.0f;
    float4 value{1.0f, 1.0f, 1.0f, 1.0f};
};

// A piecewise-linear curve over a particle's normalised age, 0 at birth and 1
// at death. Before the first key it holds the first value, after the last the
// last. No keys means the constant 1, which is what "no curve" should do to a
// multiplier. Keys must be sorted by t; the editor keeps them so.
struct particle_curve {
    uint32_t           key_count = 0;
    particle_curve_key keys[PARTICLE_CURVE_MAX_KEYS]{};
};

// One property that can change over a particle's life, in the single shape
// every property shares:
//
//   value(t) = lerp(min, max, r1) * lerp(curve(t), curve_b(t), r2)
//
// where r1 and r2 are the particle's own random numbers for this property.
// A constant is min == max with no curve; a random range is min != max; a
// curve over life is min == max == scale with a curve; "random between two
// curves" sets curve_b and random_between_curves.
struct particle_track {
    float          min = 1.0f;
    float          max = 1.0f;
    particle_curve curve{};
    particle_curve curve_b{};
    bool           random_between_curves = false;
};

// A colour track: the same shape as particle_track with rgba values. Colours
// are sRGB as picked; the baker linearizes them.
struct particle_color_track {
    float4         min{1.0f, 1.0f, 1.0f, 1.0f};
    float4         max{1.0f, 1.0f, 1.0f, 1.0f};
    particle_curve gradient{};
    particle_curve gradient_b{};
    bool           random_between_gradients = false;
};

// A track that is `value` all life long.
[[nodiscard]] constexpr particle_track constant_track(float value)
{
    particle_track track;
    track.min = value;
    track.max = value;
    return track;
}

// ---- Emission (what the simulation needs) ----------------------------------

inline constexpr uint32_t PARTICLE_MAX_BURSTS = 4;

// `count` particles at `time` seconds into each emitter cycle, repeated
// `cycles` times `interval` seconds apart (cycles 0 repeats for the whole
// cycle).
struct particle_burst {
    float    time     = 0.0f;
    uint32_t count    = 10;
    uint32_t cycles   = 1;
    float    interval = 0.5f;
};

// A light at the emitter itself, through the ordinary light path: sharp and
// exact, for the few effects that need it (a torch, a fireball). Particle
// light from the light volume is soft by design.
struct particle_emitter_light {
    bool   enabled = false;
    float3 color{1.0f, 0.6f, 0.3f};  // sRGB as picked.
    float  intensity = 1.0f;
    float  range     = 200.0f;
    // How much the intensity wavers, 0..1, and how fast.
    float flicker       = 0.0f;
    float flicker_speed = 8.0f;
};

// When an emitter spawns and how many. This part of an effect runs on the CPU
// in the fixed-step simulation (particle_emitter_system), so it is copied
// into world::particle_emissions; everything else stays with the renderer.
struct particle_emission {
    // Particles per second, continuously.
    float rate = 20.0f;
    // Length of one emitter cycle in seconds; 0 is one endless cycle.
    float duration = 0.0f;
    // Whether the cycle restarts when it ends. A non-looping emitter goes
    // quiet after one cycle.
    bool                   looping     = true;
    uint32_t               burst_count = 0;
    particle_burst         bursts[PARTICLE_MAX_BURSTS]{};
    particle_emitter_light light{};
};

// One sub-emitter: `count` particles of `effect` born where a particle of
// this effect spawned, died or collided.
struct particle_sub_emitter {
    particle_effect_handle effect{};
    uint32_t               count = 1;
};

// What a `blend = volume` particle injects into the volumetric smoke grid
// while it lives (docs/volumetric_smoke.md, section 10). Every rate is at the
// brush's centre, falling off to nothing at half its size.
struct particle_volume {
    // Density added per second (track over life).
    particle_track density = constant_track(2.0f);
    // Heat added per second: heat rises, and glows when the medium has glow.
    particle_track heat = constant_track(0.0f);
    // Target divergence, 1/s: how hard the smoke pushes outwards to fill
    // the space around it.
    particle_track expansion = constant_track(0.0f);
    // 0 clean white smoke .. 1 black soot that swallows light.
    float soot = 0.0f;
    // Seconds for this smoke's density to halve once injected.
    float half_life = 8.0f;
    // 0..1: how strongly the brush's own velocity is imposed on the fluid.
    float transfer = 0.5f;
    // 0..1: how much the brush is carried by the fluid instead of moving
    // on its own.
    float follow = 0.5f;
};

// ---- The effect ------------------------------------------------------------

struct particle_effect {
    particle_emission emission{};

    // ---- Birth
    float2         lifetime{1.0f, 2.0f};  // seconds, random in [x, y]
    float2         speed{40.0f, 80.0f};   // units per second, random in [x, y]
    float          inherit_velocity = 0.0f;  // of the emitter's own motion
    particle_shape shape            = particle_shape::point;
    // Sphere/circle: x = radius. Box: full size. Line: the segment.
    // Rect edge: x by y.
    float3 shape_size{0.0f, 0.0f, 0.0f};
    // 0 spawns on the shape's surface only, 1 anywhere inside it.
    float  shape_thickness = 1.0f;
    float3 direction{0.0f, 1.0f, 0.0f};
    // Random angle away from the shape's own direction, in degrees.
    float spread_degrees = 15.0f;
    // Particles stay on the emitter's depth lane: no motion along z.
    bool   lane_locked = false;
    float2 rotation_degrees{0.0f, 0.0f};  // initial, random in [x, y]

    // ---- Over life
    particle_color_track color{};
    particle_track       size = constant_track(8.0f);  // world units
    // Multiplies size per quad axis: (1, 3) is three times taller than wide.
    float2         size_axes{1.0f, 1.0f};
    particle_track rotation_speed = constant_track(0.0f);  // degrees / second
    // HDR multiplier on the colour: how brightly the particle itself glows.
    particle_track emission_intensity = constant_track(1.0f);
    // How much light it throws on its surroundings (0 = none), through the
    // light volume, and how far, in world units.
    particle_track light_intensity = constant_track(0.0f);
    particle_track light_radius    = constant_track(64.0f);
    // Multiplies the velocity it moves with, without changing the velocity
    // itself: a burst that slows to a hover and keeps its direction.
    particle_track speed_scale    = constant_track(1.0f);
    particle_track drag           = constant_track(0.0f);  // per second
    particle_track noise_strength = constant_track(0.0f);  // units / second^2

    // ---- Forces
    float3 gravity{0.0f, 0.0f, 0.0f};
    // Curl noise: frequency in cycles per world unit, scroll in units per
    // second along the noise field, octaves 1..3.
    float    noise_frequency = 0.01f;
    float    noise_scroll    = 20.0f;
    uint32_t noise_octaves   = 1;
    // Which force-field layers (bit n = layer n) push this effect around.
    uint32_t force_field_mask = 1;

    // ---- Collision
    particle_collision collision   = particle_collision::none;
    float              restitution = 0.4f;  // 1 keeps all normal speed
    float              friction    = 0.2f;  // 1 stops all sliding
    // How far behind a surface still counts as hitting it, in world units.
    // Thinner than the scenery, or particles snag on what is behind it.
    float collision_thickness = 24.0f;

    // ---- Sub-emitters
    particle_sub_emitter on_spawn{};
    particle_sub_emitter on_death{};
    particle_sub_emitter on_collision{};

    // ---- Look
    particle_blend  blend  = particle_blend::additive;
    particle_orient orient = particle_orient::billboard;
    // velocity_stretch: extra quad length per unit of speed.
    float  stretch = 0.05f;
    float3 orient_axis{0.0f, 0.0f, 1.0f};
    // Drawn when there is no texture.
    particle_sprite_shape sprite_shape = particle_sprite_shape::soft_circle;
    texture_handle        texture{};
    // The texture as a grid of flipbook frames, played left to right, top
    // to bottom.
    uint32_t               flipbook_columns = 1;
    uint32_t               flipbook_rows    = 1;
    uint32_t               flipbook_frames  = 1;
    particle_flipbook_mode flipbook_mode    = particle_flipbook_mode::over_life;
    float                  flipbook_fps     = 10.0f;
    // Cross-fades between frames instead of cutting.
    bool frame_blend = false;
    // Alpha and additive particles fade out this close to a surface behind
    // them, in world units, instead of cutting a hard line into it.
    float soft_fade = 16.0f;
    // Alpha particles take the scene's light (ambient, sun, lights, particle
    // light) instead of showing their colour as is.
    bool lit = false;
    // Snap to the art-pixel grid and draw in whole art pixels.
    bool pixel_snap   = false;
    bool casts_shadow = false;

    // ---- Volume: read only when blend is volume.
    particle_volume volume{};
};

// ---- Pure functions (core/particle_effect.cpp) -----------------------------

// `curve` at normalised age `t`; see particle_curve.
[[nodiscard]] float4 sample_particle_curve(const particle_curve& curve,
                                           float                 t);

// A track's value at age `t` for the random numbers r1, r2 in [0, 1]. The CPU
// mirror of what the GPU evaluates from the baked curves; used by the editor
// preview and the tests.
[[nodiscard]] float evaluate_particle_track(const particle_track& track,
                                            float t, float r1, float r2);

// Inserts a key at `t`, keeping the keys sorted, with the value the curve has
// there. Returns false when the curve is full.
bool add_particle_curve_key(particle_curve& curve, float t);

// Removes key `index`, keeping the rest in order.
void remove_particle_curve_key(particle_curve& curve, uint32_t index);

// Re-sorts the keys by t after an edit moved one past a neighbour.
void sort_particle_curve(particle_curve& curve);

// Where an emitter is in its cycle, carried from step to step.
struct particle_emitter_clock {
    float time  = 0.0f;  // seconds since the emitter started
    float carry = 0.0f;  // fraction of a particle owed by `rate`
};

// How many particles `emission` spawns over the step from clock.time to
// clock.time + dt, with the rate scaled by `rate_scale`. Advances the clock.
// Pure and deterministic: the same steps always give the same counts, which
// is what lets the GPU particles replay exactly.
[[nodiscard]] uint32_t advance_particle_emission(
    const particle_emission& emission, float rate_scale, float dt,
    particle_emitter_clock& clock);

// The longest any particle of `effect` can live.
[[nodiscard]] float particle_effect_max_lifetime(const particle_effect& effect);

// How long smoke a `volume` effect injects can outlive the particle that
// injected it: until it decays to 1/1000 of its density. 0 for any other
// blend.
[[nodiscard]] float particle_effect_smoke_tail(const particle_effect& effect);

}  // namespace lumi
