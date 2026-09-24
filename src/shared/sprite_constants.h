#ifndef LUMI_SPRITE_CONSTANTS_H
#define LUMI_SPRITE_CONSTANTS_H

#include "shader_shared.h"

// One sprite quad, one entry per sprite in the sprite storage buffer. The quad
// has no vertices of its own: the vertex shader expands it from SV_VertexID,
// facing the camera and standing on `anchor`.
struct sprite_instance {
    // xyz = world-space point the quad's bottom edge is centred on. w: unused.
    float4 anchor;
    // xy = quad size in world units. The fixed camera maps one world unit to
    // one screen pixel, so this is also its on-screen size. zw: unused.
    float4 size;
    // xy = uv of the quad's top-left corner, zw = bottom-right. A horizontal
    // flip is just x and z swapped.
    float4 uv_rect;
    // Multiplied into the sampled colour.
    float4 tint;
};

// Pushed to vertex uniform slot 1 before each sprite draw. Sprites are drawn
// one instanced draw per texture, and this is where that draw's instances
// start in the sprite buffer: SV_InstanceID counts from 0 within each draw.
struct sprite_batch_constants {
    uint first_instance;
    uint pad0;
    uint pad1;
    uint pad2;
};

#endif  // LUMI_SPRITE_CONSTANTS_H
