#ifndef LUMI_SHADOW_CONSTANTS_H
#define LUMI_SHADOW_CONSTANTS_H

#include "shader_shared.h"

// The sun's cascaded shadow map, as the passes that use it see it.
//
//   * The shadow pass (shadow/mesh.hlsl) renders every caster into one depth atlas,
//     a 2x2 grid of tiles with one cascade per tile, once per cascade, through
//     shadow_pass_constants.
//   * The composite pass (lighting/composite.hlsl) reads it back through
//     shadow_constants and sun_shadow() below.
//
// Where the cascades sit is worked out on the CPU by fit_shadow_cascades
// (core/shadow_cascades.hpp); its header says how and why.

// Most cascades; matches lumi::MAX_SHADOW_CASCADES (the renderer
// static_asserts it).
static const uint SHADOW_MAX_CASCADES = 4;

// Pushed to vertex uniform slot 0 before each cascade's draws in the shadow
// pass.
struct shadow_pass_constants {
    // World to this cascade's clip space.
    float4x4 view_projection;
    // xyz = direction the sunlight travels, normalised. Sprites turn their
    // quad to face it, so a character's shadow keeps its width whichever way
    // the sun stands. w: unused.
    float4 light_direction;
};

// Pushed to the composite pass's fragment uniform slot 2.
struct shadow_constants {
    // World to each cascade's clip space; x, y in [-1, 1], depth in [0, 1].
    float4x4 cascade_view_projection[SHADOW_MAX_CASCADES];
    // Where each cascade's tile is in the atlas: atlas uv = tile uv * xy + zw.
    float4 cascade_atlas_rect[SHADOW_MAX_CASCADES];
    // x = world units one texel spans, y = 1 / the cascade's depth range in
    // world units (turns a world-space bias into depth), z = the camera view
    // depth the cascade is meant to cover up to. w: unused.
    float4 cascade_params[SHADOW_MAX_CASCADES];
    // x = normal offset, in texels of the cascade used: the lookup point is
    // pushed off the surface by this much, the main cure for shadow acne.
    // y = depth bias, in world units. z = how far a sprite's lookup is moved
    // towards the sun, in world units, so it is not shadowed by its own
    // caster quad. w = margin, in tile uv, a lookup keeps from a tile's edge
    // so the filter never reads the neighbouring cascade.
    float4 bias;
    // xy = size of one atlas texel in uv. zw: unused.
    float4 atlas_texel;
    // A world point's camera view depth is dot(xyz, point) + w.
    float4 view_depth;
    // Cascades in use; 0 means no shadows, everything is lit.
    uint cascade_count;
    // 0: one hardware-filtered tap (2x2 PCF). 1: four of them (a 3x3 tent),
    // softer edges for four times the reads.
    uint soft_filter;
    uint pad0;
    uint pad1;
};

#ifndef __cplusplus

// Fraction of sunlight reaching world point `position`, 1 = fully lit.
// The point is pushed along `offset_direction` by the bias' normal offset
// (scaled to the cascade's texel size) plus `extra_offset` world units before
// the lookup. `cascade` returns which cascade answered, SHADOW_MAX_CASCADES
// when none covers the point - which is then lit.
//
// The cascade is picked by the point's view depth - the one whose slice it is
// in, so every cascade's texels get used. Should the lookup fall outside that
// cascade's tile (a slice's box is snapped and padded, not exact), the next
// one out is tried, so a covered point never goes unshadowed.
float sun_shadow(shadow_constants shadow, Texture2D<float> atlas,
                 SamplerComparisonState atlas_sampler, float3 position,
                 float3 offset_direction, float extra_offset, out uint cascade)
{
    cascade = SHADOW_MAX_CASCADES;
    float view_depth =
        dot(shadow.view_depth.xyz, position) + shadow.view_depth.w;
    uint first = 0;
    while (first + 1 < shadow.cascade_count &&
           view_depth > shadow.cascade_params[first].z)
        ++first;
    for (uint i = first; i < shadow.cascade_count; ++i) {
        float offset =
            shadow.bias.x * shadow.cascade_params[i].x + extra_offset;
        float4 clip = mul(shadow.cascade_view_projection[i],
                          float4(position + offset_direction * offset, 1.0f));
        float2 uv   = clip.xy * float2(0.5f, -0.5f) + 0.5f;
        if (any(uv < shadow.bias.w) || any(uv > 1.0f - shadow.bias.w))
            continue;

        cascade         = i;
        float2 atlas_uv = uv * shadow.cascade_atlas_rect[i].xy +
                          shadow.cascade_atlas_rect[i].zw;
        float  depth    = clip.z - shadow.bias.y * shadow.cascade_params[i].y;

        // Explicit level zero: legal inside this divergent loop.
        if (shadow.soft_filter == 0)
            return atlas.SampleCmpLevelZero(atlas_sampler, atlas_uv, depth);

        float2 t = shadow.atlas_texel.xy * 0.5f;
        return 0.25f *
               (atlas.SampleCmpLevelZero(atlas_sampler,
                                         atlas_uv + float2(-t.x, -t.y), depth) +
                atlas.SampleCmpLevelZero(atlas_sampler,
                                         atlas_uv + float2(t.x, -t.y), depth) +
                atlas.SampleCmpLevelZero(atlas_sampler,
                                         atlas_uv + float2(-t.x, t.y), depth) +
                atlas.SampleCmpLevelZero(atlas_sampler,
                                         atlas_uv + float2(t.x, t.y), depth));
    }
    return 1.0f;
}

#endif

#endif  // LUMI_SHADOW_CONSTANTS_H
