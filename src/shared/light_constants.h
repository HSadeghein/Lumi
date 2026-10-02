#ifndef LUMI_LIGHT_CONSTANTS_H
#define LUMI_LIGHT_CONSTANTS_H

#include "shader_shared.h"

// Values of gpu_light::type. Mirrors lumi::light_type (core/light_type.hpp);
// the renderer static_asserts that the two agree.
static const uint LIGHT_TYPE_POINT = 0;

// One light, one entry per light in the frame's light storage buffer, read by
// the lighting pass. Deliberately generic rather than one struct per type:
// every type shares this layout and reads only the fields it needs, so a new
// type is a new `type` value and a new evaluate function, never a new buffer.
struct gpu_light {
    // xyz = world-space position (point). w = range: the distance at which the
    // light has faded to exactly zero.
    float4 position_range;
    // xyz = world-space direction the light travels, normalised. w:
    // type-specific. Unused by point lights; reserved for directional and
    // spot lights.
    float4 direction;
    // rgb = linear colour, w = intensity multiplier.
    float4 color_intensity;
    // Type-specific parameters (a spot light's cone angles, say). Unused by
    // point lights.
    float4 params;
    // One of the LIGHT_TYPE_* values above.
    uint type;
    uint pad0;
    uint pad1;
    uint pad2;
};

#endif  // LUMI_LIGHT_CONSTANTS_H
