#ifndef LUMI_SMOKE_CONSTANTS_H
#define LUMI_SMOKE_CONSTANTS_H

#include "shader_shared.h"

// The volumetric smoke's GPU data, declared once for C++ and HLSL. The design
// - which pass reads and writes what, and why - is in
// docs/volumetric_smoke.md; the owner of every texture and buffer here is
// render/smoke_system.hpp.

// ---- Sizes the kernels are written for ---------------------------------------
// Every grid kernel runs numthreads(4, 4, 4), one thread per cell. The
// domain's cell counts are whole multiples of SMOKE_BRICK, so every dispatch
// is exact.
static const uint SMOKE_GROUP = 4;
// Cells per side of one occupancy brick, for skipping empty space.
static const uint SMOKE_BRICK = 8;
// Fine cells per side of one cell of the half-resolution grids: the brush
// accumulator and the bounce light.
static const uint SMOKE_HALF = 2;
// Threads per group of the march (8 x 8 pixels).
static const uint SMOKE_MARCH_GROUP = 8;
// Cells inside the empty border over which the march fades the smoke out
// towards the domain's x and y faces, so its edge never shows as a line.
// Less than the x margin (frame_config::smoke_margin_x), so at the default
// it happens off screen.
static const uint SMOKE_EDGE_FADE = 16;

// ---- Mirrors of core/smoke_impulse.hpp -----------------------------------------
static const uint SMOKE_IMPULSE_BLAST = 0;
static const uint SMOKE_IMPULSE_SHOT  = 1;

// gpu_smoke_carve::info.x: the carved shape.
static const uint SMOKE_CARVE_CAPSULE = 0;  // a shot's tunnel
static const uint SMOKE_CARVE_BOX     = 1;  // a mover's box, grown

// ---- The obstacle buffer: one uint per cell, written by smoke_voxelize --------
// Bit 0: solid. Bits 8-15: which obstacle (its index + 1), so a solid cell
// can look up the velocity it imposes; 0 for none.
static const uint SMOKE_OBSTACLE_SOLID       = 1u;
static const uint SMOKE_OBSTACLE_INDEX_SHIFT = 8u;
// The obstacle list is indexed by 8 bits.
static const uint SMOKE_MAX_OBSTACLES = 255;

// ---- The brush accumulator: SMOKE_BRUSH_UINTS uints per half-grid cell ---------
// Volume particles (blend = volume) add what they inject this frame with
// integer atomics, so the sums do not depend on thread order. Signed values
// are added as two's complement and read back as int.
static const uint SMOKE_BRUSH_DENSITY   = 0;  // density added this frame
static const uint SMOKE_BRUSH_HEAT      = 1;  // heat added
static const uint SMOKE_BRUSH_SOOT      = 2;  // density x soot added
static const uint SMOKE_BRUSH_DECAY     = 3;  // density x decay rate added
static const uint SMOKE_BRUSH_EXPANSION = 4;  // target divergence, 1/s
static const uint SMOKE_BRUSH_MOMENTUM  = 5;  // 5..7: weight x velocity xyz
static const uint SMOKE_BRUSH_WEIGHT    = 8;  // sum of transfer weights
static const uint SMOKE_BRUSH_UINTS     = 9;
// Fixed-point steps per unit of density, heat, soot, decay, expansion and
// weight, and per unit of weight x velocity (units/s, which run larger).
static const float SMOKE_BRUSH_SCALE          = 4096.0f;
static const float SMOKE_BRUSH_MOMENTUM_SCALE = 32.0f;

// ---- Structs ------------------------------------------------------------------

// A box smoke cannot enter: a solid collider, or a mover that also pushes
// the smoke with its velocity. One per smoke_obstacle_draw.
struct gpu_smoke_obstacle {
    float4 box_min;   // xyz, w unused
    float4 box_max;   // xyz, w unused
    float4 velocity;  // xyz imposed on the fluid, w unused
};

// A one-off disturbance this frame (see core/smoke_impulse.hpp).
struct gpu_smoke_impulse {
    // xyz = the blast's centre, or where the shot starts; w = radius.
    float4 from_radius;
    // xyz = where the shot ends (the centre again for a blast); w = push
    // strength, units per second.
    float4 to_strength;
    // x = share of the density cleared at the centre, 0..1. yzw unused.
    float4 params;
    // x = SMOKE_IMPULSE_*.
    uint4 info;
};

// A shape cut out of the smoke at draw time, for a crisp edge the coarse
// grid cannot hold: a shot's tunnel, a mover's silhouette.
struct gpu_smoke_carve {
    // Capsule: xyz = one end, w = radius. Box: xyz = min, w = padding.
    float4 a;
    // Capsule: xyz = the other end. Box: xyz = max. w unused.
    float4 b;
    // x = SMOKE_CARVE_*. y = 1 when a box also cuts the smoke between it
    // and the camera, so its entity stays visible inside smoke.
    uint4 info;
};

// Compute uniform slot 0 of every simulation kernel: the domain and this
// step.
struct smoke_step_constants {
    // xyz = world-space min corner of cell (0, 0, 0), w = cell size.
    float4 origin;
    // xyz = this domain's origin minus last step's, in cells: last step's
    // fields hold local cell i at i + shift. w = 1 / cell size.
    float4 shift;
    // xyz = cells per axis, w = all cells.
    uint4 dims;
    // xyz = half-grid cells per axis (brush accumulator, bounce light),
    // w = all of them.
    uint4 half_dims;
    // x = obstacles, y = impulses, z = force fields, w = the force-field
    // layer bits that push smoke.
    uint4 counts;
    // x = the accumulator half volume particles added to this frame, as a
    // cell offset; y = the half to clear for next frame. z = 1 on the first
    // pressure iteration, which reads last step's pressure through `shift`.
    // w = 1 when last step's fields are valid (else they read as empty).
    uint4 pass;
    // x = seconds this step, y = simulation time, zw unused.
    float4 time;
    // x = lift per unit of heat, y = sinking per unit of density,
    // z = vorticity confinement, w = lane damping (1/s on z velocity).
    float4 forces;
    // x = heat cooling rate (1/s), y = how strongly brush velocity is
    // imposed (0..1 per step), zw unused.
    float4 decay;
};

// Compute uniform slot 0 of the light kernels (smoke_light_env,
// smoke_light_local, smoke_light_bounce).
struct smoke_light_constants {
    // As smoke_step_constants: xyz = min corner, w = cell size.
    float4 origin;
    uint4  dims;
    uint4  half_dims;
    // xyz = unit vector towards the sun, w = 1 when the sun shines.
    float4 sun_to_light;
    // x = extinction per world unit at density 1, y = albedo of clean smoke,
    // z = albedo of soot, w = heat glow strength.
    float4 medium;
    // rgb = scatter colour (linear), w unused.
    float4 scatter_color;
    // x = lights in the light buffer, y = march steps towards each light,
    // z = march steps towards the sun, w = steps up and down for the sky.
    uint4 counts;
};

// Compute uniform slot 0 of the march.
struct smoke_march_constants {
    float4x4 inverse_view_projection;
    // xyz = domain min corner, w = cell size.
    float4 origin;
    // xyz = domain extent in world units, w = 1 / cell size.
    float4 extent;
    // xyz = cells per axis, w = which view: a GBUFFER_VIEW_* value.
    uint4 dims;
    // xy = the march target's size, zw = the full-resolution depth's size.
    uint4 target;
    // xyz = unit vector towards the sun, w unused.
    float4 sun_to_light;
    // rgb = sun colour x intensity (linear), w unused.
    float4 sun_color;
    // rgb = hemisphere ambient (linear); ambient_sky.w = ambient strength.
    float4 ambient_sky;
    float4 ambient_ground;
    // As smoke_light_constants::medium.
    float4 medium;
    // rgb = scatter colour (linear), w = step length in cells.
    float4 scatter_color;
    // x = forward lobe g, y = back lobe g, z = back lobe share, w = powder.
    float4 phase;
    // x = octaves, y = extinction share per octave (a), z = energy share
    // (b), w = anisotropy share (c).
    float4 octaves;
    // x = erosion, y = 1 / noise scale, z = flow period (s), w = edge.
    float4 detail;
    // x = simulation time, y = carve softness, z = debug slice z (world),
    // w = density scale.
    float4 time;
    // x = carves, y = 1 for the pixel-art look (quantised light), zw unused.
    uint4 counts;
};

// How draws outside the simulation see the smoke (shared/smoke_volume.h):
// composite's fragment uniform slot 4 and the particle draws' vertex uniform
// slot 3. All zero reads as "no smoke".
struct smoke_volume_constants {
    // xyz = domain min corner, w = 1 when there is smoke this frame.
    float4 origin;
    // xyz = 1 / domain extent, w unused.
    float4 inv_extent;
    // x = extinction per world unit at density 1, y = how much the smoke's
    // sky occlusion darkens ambient on surfaces (0..1), zw unused.
    float4 medium;
    // xyz = unit direction towards the orthographic game camera; w = 1 for
    // the perspective free camera, which uses its eye position instead.
    float4 view;
};

// Fragment uniform slot 0 of the resolve: how the march target is laid
// over the scene.
struct smoke_resolve_constants {
    // xy = march target size, zw = 1 / that.
    float4 march_size;
    // xy = full-resolution size, zw = 1 / that.
    float4 full_size;
    // x = which view (GBUFFER_VIEW_*), y = 1 for nearest upsampling (the
    // pixel-art look), z = light bands (0: none), w = dither strength.
    float4 mode;
};

#ifndef __cplusplus

// ---- HLSL helpers shared by the kernels ------------------------------------

// The local cell `cell` of a domain with `dims` cells as a texture coordinate
// at the texel centre.
float3 smoke_cell_uvw(float3 cell, uint3 dims)
{
    return (cell + 0.5f) / float3(dims);
}

// Linear index of a cell, x fastest.
uint smoke_cell_index(uint3 cell, uint3 dims)
{
    return (cell.z * dims.y + cell.y) * dims.x + cell.x;
}

#endif

#endif  // LUMI_SMOKE_CONSTANTS_H
