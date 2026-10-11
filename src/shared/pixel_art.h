#ifndef LUMI_PIXEL_ART_H
#define LUMI_PIXEL_ART_H

#include "shader_shared.h"

// The pixel-art surface style, applied to anything drawn with
// MATERIAL_ID_PIXEL_ART. Two halves share one grid of "art pixels" laid over
// the world, so they always line up:
//   * the geometry pass (geometry/mesh.hlsl) gives each art pixel a slightly
//     different shade and draws one-pixel rims along the box's edges;
//   * the lighting pass (lighting/composite.hlsl) lights each art pixel as one
//     block, snaps the light into a few bands and dithers between them.
//
// Pushed to the mesh pipeline's fragment uniform slot 0 and the composite
// pipeline's fragment uniform slot 1, from renderer::m_pixel_art.
struct pixel_art_constants {
    // World units per art pixel. The fixed camera maps one world unit to one
    // screen pixel and the hero sprite is drawn at 2x, so 2 puts the scenery
    // on the same grid as the character.
    float pixel_size;
    // Light levels per unit of brightness: a pixel's light is rounded to a
    // multiple of 1 / light_bands. Fewer reads as more hand-drawn.
    float light_bands;
    // How much ordered dithering blends neighbouring bands: 0 gives hard
    // steps, 1 a full checker transition between them.
    float dither;
    // Per-pixel shade variation in the albedo, as a fraction either way.
    float texture_noise;
    // Brightness added to the lit rim along a box's top/front edge, and taken
    // from the dark rim along its other edges.
    float edge_strength;
    // How much longer an art pixel is along world z than along x. The fixed
    // camera looks down at the floor at a slant, which squashes z on screen
    // (to about 0.38 px per unit); without this, floor pixels would be under
    // one screen pixel tall and their dither pattern would alias into stripes.
    // Measured from the camera every frame by the renderer, not tuned.
    float depth_stretch;
    float pad0;
    float pad1;
};

#ifndef __cplusplus

// World-space size of one art pixel along each axis.
float3 pixel_cell_size(pixel_art_constants style)
{
    return style.pixel_size * float3(1.0f, 1.0f, style.depth_stretch);
}

// Art-pixel cell containing world point `p`.
float3 pixel_cell(float3 p, float3 cell_size)
{
    return floor(p / cell_size);
}

// The two axes that lie along a surface facing `normal`, as a swizzle of a
// world-space vector: xz for floors and ceilings, xy for faces towards or
// away from the camera, zy for the sides. Box faces are axis-aligned, so the
// dominant axis of the normal says which plane the face is in.
float2 face_axes(float3 v, float3 normal)
{
    float3 n = abs(normal);
    if (n.y >= n.x && n.y >= n.z)
        return v.xz;
    if (n.z >= n.x)
        return v.xy;
    return v.zy;
}

// Cheap, stable hash of an integer cell to [0, 1). Stable is what matters:
// the same cell must get the same value every frame, or the texture crawls.
float cell_hash(float3 cell)
{
    float3 p = frac(cell * float3(0.1031f, 0.1030f, 0.0973f));
    p += dot(p, p.yxz + 33.33f);
    return frac((p.x + p.y) * p.z);
}

// 4x4 Bayer threshold for a cell, in [0, 1). Ordered rather than random, so
// dithered gradients form the regular patterns pixel art uses.
float bayer4(float2 cell)
{
    static const float BAYER[16] = {
        0.0f, 8.0f,  2.0f, 10.0f, 12.0f, 4.0f, 14.0f, 6.0f,
        3.0f, 11.0f, 1.0f, 9.0f,  15.0f, 7.0f, 13.0f, 5.0f,
    };
    uint2 i = uint2(fmod(fmod(cell, 4.0f) + 4.0f, 4.0f));
    return BAYER[i.y * 4 + i.x] / 16.0f;
}

#endif

#endif  // LUMI_PIXEL_ART_H
