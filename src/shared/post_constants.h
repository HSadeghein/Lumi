#ifndef LUMI_POST_CONSTANTS_H
#define LUMI_POST_CONSTANTS_H

#include "shader_shared.h"

// The post pass (post/post.hlsl) turns the composite pass's linear HDR scene into
// the image on screen: exposure, tonemap, optional palette snap, sRGB encode
// and a dither against banding.

// Tonemap curves; mirror lumi::tonemap_operator (core/tonemap_operator.hpp).
static const uint TONEMAP_NONE = 0;
static const uint TONEMAP_AGX  = 1;

// AgX looks; mirror lumi::agx_look.
static const uint AGX_LOOK_BASE   = 0;
static const uint AGX_LOOK_GOLDEN = 1;
static const uint AGX_LOOK_PUNCHY = 2;

// Most colours a snap palette may have. Matches assets' MAX_PALETTE_COLORS
// (the renderer static_asserts it).
static const uint POST_MAX_PALETTE_COLORS = 64;

// Pushed to fragment uniform slot 0 before the post pass's one draw.
struct post_constants {
    // Turns a pixel's uv and depth back into its world-space position, so the
    // palette dither can stick to surfaces instead of to the screen.
    float4x4 inverse_view_projection;
    // World size of one art pixel per axis (see pixel_art.h). w: unused.
    float4 cell_size;
    // Linear multiplier applied before the curve: 2^EV.
    float exposure;
    // One of the TONEMAP_* values.
    uint tonemap;
    // One of the AGX_LOOK_* values.
    uint agx_look;
    // GBUFFER_VIEW_* from composite_constants.h. Anything but the final view
    // is a debug image the composite pass already encoded; it passes through.
    uint view;
    // Colours of palette_constants in use; 0 turns palette snapping off.
    uint palette_count;
    // How far, in display-encoded units, the ordered dither may push a pixel
    // before it is matched to the palette: 0 snaps hard, larger values mix
    // neighbouring palette colours in a checker.
    float palette_dither;
    // Amplitude of the dither added before 8-bit output, in 1/255 steps.
    // Breaks up banding in dark gradients; 0 turns it off.
    float output_dither;
    float pad0;
};

// The snap palette, pushed to fragment uniform slot 1. Both forms of each
// colour are precomputed on the CPU: OKLab to measure distance in, display
// sRGB to output exactly the authored colour. w: unused.
struct palette_constants {
    float4 srgb[POST_MAX_PALETTE_COLORS];
    float4 oklab[POST_MAX_PALETTE_COLORS];
};

#endif  // LUMI_POST_CONSTANTS_H
