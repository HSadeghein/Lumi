#ifndef LUMI_PARTICLE_CONSTANTS_H
#define LUMI_PARTICLE_CONSTANTS_H

#include "shader_shared.h"

// The GPU particle system's data, declared once for C++ and HLSL. The design
// - which pass reads and writes what, and why - is in docs/particles.md; the
// owner of every buffer here is render/particle_system.hpp.

// ---- Mirrors of the core enums (core/particle_effect.hpp) -------------------
// The renderer static_asserts each one against its enum.

static const uint PARTICLE_SHAPE_POINT      = 0;
static const uint PARTICLE_SHAPE_SPHERE     = 1;
static const uint PARTICLE_SHAPE_HEMISPHERE = 2;
static const uint PARTICLE_SHAPE_BOX        = 3;
static const uint PARTICLE_SHAPE_CONE       = 4;
static const uint PARTICLE_SHAPE_CIRCLE     = 5;
static const uint PARTICLE_SHAPE_LINE       = 6;
static const uint PARTICLE_SHAPE_RECT_EDGE  = 7;

static const uint PARTICLE_BLEND_ADDITIVE = 0;
static const uint PARTICLE_BLEND_ALPHA    = 1;
static const uint PARTICLE_BLEND_SOLID    = 2;
static const uint PARTICLE_BLEND_VOLUME   = 3;

static const uint PARTICLE_ORIENT_BILLBOARD        = 0;
static const uint PARTICLE_ORIENT_VELOCITY_STRETCH = 1;
static const uint PARTICLE_ORIENT_LANE_FLAT        = 2;
static const uint PARTICLE_ORIENT_FIXED_AXIS       = 3;

static const uint PARTICLE_SPRITE_SOFT_CIRCLE = 0;
static const uint PARTICLE_SPRITE_CIRCLE      = 1;
static const uint PARTICLE_SPRITE_SQUARE      = 2;
static const uint PARTICLE_SPRITE_RING        = 3;
static const uint PARTICLE_SPRITE_SPARK       = 4;

static const uint PARTICLE_COLLISION_NONE   = 0;
static const uint PARTICLE_COLLISION_BOUNCE = 1;
static const uint PARTICLE_COLLISION_KILL   = 2;
static const uint PARTICLE_COLLISION_STICK  = 3;

static const uint FORCE_FIELD_ATTRACTOR = 0;
static const uint FORCE_FIELD_VORTEX    = 1;
static const uint FORCE_FIELD_WIND      = 2;
static const uint FORCE_FIELD_KILL      = 3;

// ---- Effect flags: gpu_effect_params::kind.w -------------------------------
static const uint PARTICLE_EFFECT_LANE_LOCKED  = 1u;
static const uint PARTICLE_EFFECT_LIT          = 2u;
static const uint PARTICLE_EFFECT_PIXEL_SNAP   = 4u;
static const uint PARTICLE_EFFECT_CASTS_SHADOW = 8u;
static const uint PARTICLE_EFFECT_FRAME_BLEND  = 16u;
static const uint PARTICLE_EFFECT_FLIPBOOK_FPS = 32u;
static const uint PARTICLE_EFFECT_TEXTURED     = 64u;
static const uint PARTICLE_EFFECT_EMITS_LIGHT  = 128u;

// gpu_effect_params::sub_effect for "no sub-emitter".
static const uint PARTICLE_NO_EFFECT = 0xFFFFu;

// ---- Per-particle state: gpu_particle::misc.x ------------------------------
// Low 16 bits: the effect index. High bits: these flags.
static const uint PARTICLE_EFFECT_MASK = 0xFFFFu;
static const uint PARTICLE_STATE_NEW   = 1u << 16;  // spawned this frame
static const uint PARTICLE_STATE_STUCK = 1u << 17;  // stick collision

// ---- Slot flags: one uint per pool slot, written by simulate, read by the
// scan, which turns them into this frame's lists. -----------------------------
static const uint PARTICLE_SLOT_ALIVE = 1u;
// Bits 1-2: which draw list (0 = not drawn this frame, else blend + 1).
static const uint PARTICLE_SLOT_CLASS_SHIFT = 1u;
static const uint PARTICLE_SLOT_CLASS_MASK  = 3u;
static const uint PARTICLE_SLOT_SHADOW      = 8u;
// Bits 4-5: which sub-emitter fires (one of PARTICLE_EVENT_*).
static const uint PARTICLE_SLOT_EVENT_SHIFT = 4u;
static const uint PARTICLE_EVENT_NONE       = 0u;
static const uint PARTICLE_EVENT_SPAWN      = 1u;
static const uint PARTICLE_EVENT_DEATH      = 2u;
static const uint PARTICLE_EVENT_COLLISION  = 3u;
// Bits 8-31: how many children that event spawns.
static const uint PARTICLE_SLOT_CHILDREN_SHIFT = 8u;

// ---- Scan lanes: one prefix sum per lane, all from the same slot flags ------
static const uint PARTICLE_LANE_ALIVE    = 0;
static const uint PARTICLE_LANE_ADDITIVE = 1;
static const uint PARTICLE_LANE_ALPHA    = 2;
static const uint PARTICLE_LANE_SOLID    = 3;
static const uint PARTICLE_LANE_SHADOW   = 4;
static const uint PARTICLE_LANE_EVENTS   = 5;
static const uint PARTICLE_LANE_CHILDREN = 6;
static const uint PARTICLE_LANE_COUNT    = 7;

// ---- The counters buffer (uint[PARTICLE_COUNTER_COUNT]) ---------------------
// 0..6 are the scan lanes' totals, in lane order.
static const uint PARTICLE_COUNTER_DEAD = 8;
// Alive particles plus the ones emitted this frame: what simulate runs over.
static const uint PARTICLE_COUNTER_SIMULATE = 9;
// Particles actually emitted from this frame's spawn batches (fewer than
// asked when the pool is full).
static const uint PARTICLE_COUNTER_CPU_SPAWNED = 10;
static const uint PARTICLE_COUNTER_COUNT       = 16;

// ---- The indirect-arguments buffer (uint[PARTICLE_ARGS_COUNT]) --------------
// Dispatches are 3 uints, draws 4 (SDL_GPUIndirectDrawCommand).
static const uint PARTICLE_ARGS_SIMULATE      = 0;
static const uint PARTICLE_ARGS_EMIT_EVENTS   = 4;
static const uint PARTICLE_ARGS_DRAW_ADDITIVE = 8;
static const uint PARTICLE_ARGS_DRAW_ALPHA    = 12;
static const uint PARTICLE_ARGS_DRAW_SOLID    = 16;
static const uint PARTICLE_ARGS_DRAW_SHADOW   = 20;
static const uint PARTICLE_ARGS_COUNT         = 24;

// ---- Sizes the kernels are written for ---------------------------------------
// Threads per group of the per-particle kernels.
static const uint PARTICLE_THREADS = 64;
// Slots one scan group covers (256 threads x 4 slots). The pool is a whole
// number of these.
static const uint PARTICLE_SCAN_THREADS = 256;
static const uint PARTICLE_SCAN_BLOCK   = 1024;
// Keys one sort group sorts in shared memory (512 threads x 2). The sort
// capacity is a power of two of at least this.
static const uint PARTICLE_SORT_THREADS = 512;
static const uint PARTICLE_SORT_BLOCK   = 1024;
// Samples per baked curve row; row 0 is the constant 1.
static const uint PARTICLE_CURVE_SAMPLES = 64;
// Threads per group of the light-volume resolve, one per cell.
static const uint PARTICLE_LIGHT_THREADS = 64;
// Uints per light-volume cell in the accumulator: r, g, b radiance, weight,
// weighted x, y, z inside the cell, weighted radius.
static const uint PARTICLE_LIGHT_CELL_UINTS = 8;

// ---- Structs ------------------------------------------------------------------

// One particle's simulation state, one per pool slot. Persistent: written by
// emit and simulate, never by the CPU.
struct gpu_particle {
    // xyz = world position. w = age in seconds; negative for a particle born
    // later in the frame than its start (see particle_simulate.hlsl).
    float4 position_age;
    // xyz = velocity in units per second, w = 1 / lifetime.
    float4 velocity_inv_life;
    // x = effect index | PARTICLE_STATE_* flags, y = random seed,
    // z = rotation (radians, as float bits), w: unused.
    uint4 misc;
};

// What one particle looks like this frame, written by simulate for the draw
// passes, so they read 64 bytes instead of evaluating the effect again.
struct gpu_particle_render {
    // xyz = world position, w = rotation in radians.
    float4 position_rotation;
    // Linear rgb and alpha.
    float4 color;
    // xyz = velocity as drawn (speed scale applied), w = effect index as a
    // float value - not bit-cast: a small integer's bits are a denormal
    // float, which the GPU may flush to zero.
    float4 velocity_effect;
    // xy = quad size in world units, z = flipbook frame (the fraction is the
    // blend towards the next), w = emission multiplier.
    float4 size_frame;
};

// One effect, baked from particle_effect by the renderer. A scalar track is
// one float4: x = min, y = max, z = first curve row, w = second curve row
// (equal to z unless the track picks randomly between two curves).
struct gpu_effect_params {
    float4 lifetime_speed;      // xy lifetime range (s), zw speed range
    float4 shape_size;          // xyz shape size, w thickness
    float4 direction_spread;    // xyz unit direction, w spread (radians)
    float4 gravity_inherit;     // xyz gravity, w inherit velocity
    float4 noise;               // x frequency, y scroll, z octaves, w unused
    float4 collision;           // x restitution, y friction, z thickness
    float4 look;                // x stretch, y soft fade, z flipbook fps
    float4 orient_axis;         // xyz unit axis
    float4 rotation_size_axes;  // xy initial rotation range (rad), zw axes
    float4 atlas_rect;  // the texture in the particle atlas: uv min, max
    float4 color_min;   // linear
    float4 color_max;   // linear
    float4 color_rows;  // x first gradient row, y second
    float4 size;
    float4 rotation_speed;  // radians / second
    float4 emission;
    float4 light_intensity;
    float4 light_radius;
    float4 speed_scale;
    float4 drag;
    float4 noise_strength;
    uint4  kind;        // x shape, y blend, z orient, w PARTICLE_EFFECT_* flags
    uint4  sprite;      // x sprite shape, y flipbook columns, z rows, w frames
    uint4  physics;     // x collision mode, y force-field layer mask
    uint4  sub_effect;  // x on spawn, y on death, z on collision (or NO_EFFECT)
    uint4  sub_count;   // xyz children per event
    // blend = volume: what the brush injects into the smoke grid. Tracks as
    // above; volume_params x = soot, y = decay rate (1 / half-life),
    // z = transfer, w = follow.
    float4 volume_density;
    float4 volume_heat;
    float4 volume_expansion;
    float4 volume_params;
};

// One run of particles the CPU asks for: `count` of one effect from one
// emitter over one simulation step. Positions are spread along the emitter's
// path through the step and ages along its time, so a fast emitter draws a
// continuous trail instead of clumps.
struct gpu_spawn_batch {
    // xyz = emitter position at the step's start, w = the step's seconds.
    float4 position_from;
    // xyz = at the step's end, w = seconds from that end to the frame's end.
    float4 position_to;
    // xyz = the emitter's velocity, w: unused.
    float4 velocity;
    // x = effect, y = count, z = first (sum of the counts before this
    // batch), w = the emitter's seed.
    uint4 info;
    // x = spawn serial of the batch's first particle: with the seed, what
    // makes every particle's random numbers the same on every run.
    uint4 serial;
};

// A sub-emitter firing: written by the scan for each particle whose event bit
// was set, consumed by next frame's emit.
struct gpu_particle_event {
    float4 position;  // xyz, w unused
    float4 velocity;  // xyz of the parent, w unused
    // x = child effect, y = child count, z = first child (prefix over this
    // frame's events), w = seed.
    uint4 info;
};

// A scene force field, one per particle_force_field entity this frame.
struct gpu_force_field {
    float4 position_radius;     // xyz centre, w radius
    float4 direction_strength;  // xyz unit direction or axis, w strength
    float4 box_min;             // the entity's box, for wind and kill
    float4 box_max;
    uint4  info;  // x FORCE_FIELD_*, y layer bit
};

// Compute uniform slot 0 of emit, simulate and the scan: the frame.
struct particle_frame_constants {
    float4x4 view_projection;
    float4x4 previous_view_projection;
    float4x4 previous_inverse_view_projection;
    // View depth of world point p is dot(p, xyz) + w: positive in front.
    float4 view_depth;
    float4 previous_view_depth;
    // x = seconds simulated this frame, y = simulation time (wrapped),
    // zw: unused.
    float4 time;
    // xy = size of the depth target collision reads, zw = 1 / size.
    float4 depth_size;
    // The light volume: xyz = min corner, w = light scale (0: no injection).
    float4 light_origin;
    // xyz = cell size, w = the largest light radius the gather reaches.
    float4 light_cell;
    // xyz = cells per axis, w = which half of the accumulator to inject into
    // (as a cell offset).
    uint4 light_dims;
    // x = spawn batches, y = particles they ask for, z = force fields,
    // w = 1 when collision may read the depth target.
    uint4 counts;
    // x = pool size, y = sort capacity, zw: unused.
    uint4 pool;
    // Volume particles splat into the smoke brush accumulator: xyz = its
    // min corner (the smoke domain's), w = brush cell size, 0 when there is
    // no smoke this frame and nothing is splatted.
    float4 smoke_brush_origin;
    // xyz = brush cells per axis, w = which half to add to (cell offset).
    uint4 smoke_brush_dims;
    // Last step's smoke velocity, which carries volume particles:
    // xyz = that domain's min corner, w = 1 when it holds a field.
    float4 smoke_flow_origin;
    // xyz = 1 / that domain's extent, w unused.
    float4 smoke_flow_inv_extent;
};

// Compute uniform slot 0 of the light-volume resolve.
struct particle_resolve_constants {
    float4 origin;  // xyz grid min corner
    float4 cell;    // xyz cell size
    // xyz = cells per axis, w = accumulator half to read (cell offset).
    uint4 dims;
    // x = neighbour cells gathered along x and y, y = along z, z = the
    // accumulator half to clear (cell offset).
    uint4 gather;
};

// Compute uniform slot 0 of the bitonic sort passes.
struct particle_sort_constants {
    // Sequence size and compare distance of a global pass, or k (0: the full
    // in-block presort) for a block pass.
    uint k;
    uint j;
    uint capacity;
    uint pad0;
};

// How a surface reads the particle light volume: composite (fragment slot 3)
// and lit particles. The volume is three RGBA16F 2D atlases of the z slices
// side by side, one per colour channel: (L0, L1.xyz) of an L1 spherical
// harmonic of the light arriving at each cell centre.
struct particle_light_constants {
    float4 origin;  // xyz grid min corner, w = 1 when the volume holds light
    float4 cell;    // xyz cell size
    float4 dims;    // xyz cells per axis
};

// Vertex uniform slot 1 and fragment uniform slot 0 of the particle draws.
struct particle_draw_constants {
    // Lighting for lit alpha particles, linear like composite_constants.
    float4 ambient_sky;
    float4 ambient_ground;
    float4 sun_to_light;
    float4 sun_color;
    // xyz = art pixel size along each axis (pixel snap), w: unused.
    float4 pixel_cell;
    // For soft particles: x = near, y = far, z = 1 for an orthographic
    // camera, w: unused.
    float4 depth_params;
    // x = which list: 0 an index list, 1 the sorted keys. y = lights in the
    // light buffer. z = where the index list starts. w = 1 draws the
    // overdraw view instead.
    uint4 list;
    // The volumetric smoke a particle is seen through and shaded by (see
    // shared/smoke_volume.h): xyz = domain min corner, w = 1 when there is
    // smoke this frame.
    float4 smoke_origin;
    // xyz = 1 / domain extent, w = extinction per world unit.
    float4 smoke_inv_extent;
    // xyz = unit direction towards the camera for the orthographic camera;
    // w = 1 for the perspective camera, which uses the eye position instead.
    float4 smoke_view;
};

#endif  // LUMI_PARTICLE_CONSTANTS_H
