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
static const uint GBUFFER_VIEW_COUNT    = 6;

// Pushed to fragment uniform slot 0 before the composite pass's one draw.
struct composite_constants {
    // Turns a pixel's uv and depth back into its world-space position.
    float4x4 inverse_view_projection;
    // Colour for pixels whose material id is MATERIAL_ID_NONE.
    float4 background;
    // Hemisphere ambient: rgb light arriving from straight above and from
    // straight below, blended by the surface normal's y. w: unused.
    float4 ambient_sky;
    float4 ambient_ground;
    // One of the GBUFFER_VIEW_* values above.
    uint view;
    // Entries of the light buffer in use this frame.
    uint light_count;
    uint pad0;
    uint pad1;
};

#endif  // LUMI_COMPOSITE_CONSTANTS_H
