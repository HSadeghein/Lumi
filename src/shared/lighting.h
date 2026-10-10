#ifndef LUMI_LIGHTING_H
#define LUMI_LIGHTING_H

// HLSL only: how much light reaches a surface, one function per light type.
// The lighting pass calls evaluate_light once per light per pixel and knows
// nothing about the individual types, so adding a type means adding its
// evaluate_*_light below and one case to evaluate_light - see the checklist in
// core/light_type.hpp.
#ifndef __cplusplus

#include "light_constants.h"

// What a light needs to know about the point it is lighting.
struct surface {
    float3 position;  // World space.
    float3 normal;    // World space, normalised.
    // Lit by distance alone, ignoring which way the surface faces. Sprites use
    // this: their camera-facing normal says nothing about the character drawn
    // on them, and would leave a sprite dark next to a light beside it.
    bool ignore_normal;
};

// Lambert's cosine term, or full strength for a surface that ignores its
// normal.
float facing(surface s, float3 to_light)
{
    return s.ignore_normal ? 1.0f : saturate(dot(s.normal, to_light));
}

// Falls from 1 at the light to exactly 0 at `range`, with no hard edge. Not
// physical inverse-square: the world is measured in screen pixels, so real
// falloff would need huge intensities, and this one is tuned by range alone.
float range_falloff(float distance, float range)
{
    float fade = saturate(1.0f - (distance * distance) / (range * range));
    return fade * fade;
}

float3 evaluate_point_light(gpu_light light, surface s)
{
    float3 to_light = light.position_range.xyz - s.position;
    float  distance = length(to_light);
    float  range    = light.position_range.w;
    if (distance >= range)
        return float3(0.0f, 0.0f, 0.0f);

    float3 direction = to_light / max(distance, 1e-4f);
    return light.color_intensity.rgb * light.color_intensity.w *
           range_falloff(distance, range) * facing(s, direction);
}

// The sun: parallel light from `to_sun` (normalised, towards the sun) with no
// falloff, scaled by `shadow` (1 = fully lit). Not a light-buffer type: there
// is exactly one, it lives in the composite constants, and it is the only light
// that casts shadows.
float3 evaluate_sun_light(float3 to_sun, float3 color, float shadow, surface s)
{
    return color * facing(s, to_sun) * shadow;
}

// Light arriving at `s` from `light`, whatever its type.
float3 evaluate_light(gpu_light light, surface s)
{
    switch (light.type) {
        case LIGHT_TYPE_POINT:
            return evaluate_point_light(light, s);
        default:
            return float3(0.0f, 0.0f, 0.0f);
    }
}

#endif

#endif  // LUMI_LIGHTING_H
