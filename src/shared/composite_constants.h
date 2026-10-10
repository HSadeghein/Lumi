#ifndef LUMI_COMPOSITE_CONSTANTS_H
#define LUMI_COMPOSITE_CONSTANTS_H

#include "shader_shared.h"

// Which G-buffer target the composite pass puts on screen. FINAL is the lit
// image; the others show one target on its own, for debugging.
static const uint GBUFFER_VIEW_FINAL    = 0;
static const uint GBUFFER_VIEW_ALBEDO   = 1;
static const uint GBUFFER_VIEW_NORMAL   = 2;
static const uint GBUFFER_VIEW_EMISSIVE = 3;
static const uint GBUFFER_VIEW_MATERIAL = 4;
static const uint GBUFFER_VIEW_DEPTH    = 5;
// The sun's shadow, tinted by which cascade it came from: red, green, blue,
// yellow from the nearest out.
static const uint GBUFFER_VIEW_SHADOW = 6;
// Only the light the particle light volume throws on each surface.
static const uint GBUFFER_VIEW_PARTICLE_LIGHT = 7;
// Particles alone, each adding a constant: the brighter, the more particle
// layers cover the pixel - the fill-rate cost.
static const uint GBUFFER_VIEW_PARTICLE_OVERDRAW = 8;
// The volumetric smoke alone (docs/volumetric_smoke.md): how much it hides,
// as grey (white = opaque).
static const uint GBUFFER_VIEW_SMOKE_DENSITY = 9;
// Only the light the smoke scatters towards the camera.
static const uint GBUFFER_VIEW_SMOKE_LIGHT = 10;
// A slice through the smoke grid at the camera target's depth: solid cells
// (grey) and movers (coloured by their velocity).
static const uint GBUFFER_VIEW_SMOKE_OBSTACLES = 11;
// The same slice: the fluid's velocity, direction as hue.
static const uint GBUFFER_VIEW_SMOKE_VELOCITY = 12;
static const uint GBUFFER_VIEW_COUNT          = 13;

// Pushed to fragment uniform slot 0 before the composite pass's one draw.
// Every colour here is linear (the renderer converts the authored sRGB).
struct composite_constants {
    // Turns a pixel's uv and depth back into its world-space position.
    float4x4 inverse_view_projection;
    // Hemisphere ambient: rgb light arriving from straight above and from
    // straight below, blended by the surface normal's y. w: unused.
    float4 ambient_sky;
    float4 ambient_ground;
    // xyz = unit vector from the scene towards the sun. w: unused.
    float4 sun_to_light;
    // rgb = sun colour times intensity; black when the sun is off. w: unused.
    float4 sun_color;
    // The sky gradient's colours (see sky.h). w: unused.
    float4 sky_zenith;
    float4 sky_horizon;
    float4 sky_ground;
    // The direction the sky is seen in at each pixel: the pixel at clip-space
    // (x, y) looks along normalize(forward + x * right + y * up). Exact rays
    // for the perspective free camera; for the orthographic game camera, whose
    // rays are all parallel, a level virtual lens, so the sky still has a
    // horizon and a zenith. w: unused.
    float4 sky_forward;
    float4 sky_right;
    float4 sky_up;
    // One of the GBUFFER_VIEW_* values above.
    uint view;
    // Entries of the light buffer in use this frame.
    uint light_count;
    uint pad0;
    uint pad1;
    // The volumetric smoke's shadow and sky occlusion on surfaces (see
    // shared/smoke_volume.h): xyz = domain min corner, w = 1 when there is
    // smoke this frame.
    float4 smoke_origin;
    // xyz = 1 / domain extent, w = how much the smoke's sky occlusion
    // darkens ambient (0..1).
    float4 smoke_inv_extent;
};

#endif  // LUMI_COMPOSITE_CONSTANTS_H
