#ifndef LUMI_SKY_H
#define LUMI_SKY_H

// HLSL only: the sky the composite pass draws wherever no geometry is.
// Procedural rather than a cubemap: it costs a few ALU ops and no texture
// reads, follows the sun wherever the editor puts it, and its smooth gradient
// is exactly what the post pass' palette snap and dither are built for.
#ifndef __cplusplus

#include "composite_constants.h"

// The sun disk's angular radius is about 1.2 degrees: cos(1.2 deg).
static const float SKY_SUN_DISK_COS = 0.99978f;
// How much brighter than the sunlight the disk itself is drawn, so it blooms
// through the tonemapper as a white-hot spot.
static const float SKY_SUN_DISK_BRIGHTNESS = 24.0f;

// Linear HDR radiance seen looking along `direction` (normalised, world space).
float3 sky_radiance(composite_constants c, float3 direction)
{
    float  up = direction.y;
    float3 color;
    if (up >= 0.0f)
        // Most of the colour change happens near the horizon, as in a real sky.
        color = lerp(c.sky_horizon.rgb, c.sky_zenith.rgb, pow(up, 0.45f));
    else
        // A short blend below the horizon hides the seam.
        color = lerp(c.sky_horizon.rgb, c.sky_ground.rgb, saturate(-up * 6.0f));

    // Glow around the sun: a broad haze and a tighter halo, then the disk,
    // which only shows above the horizon.
    float mu   = saturate(dot(direction, c.sun_to_light.xyz));
    float glow = 0.25f * pow(mu, 6.0f) + 0.6f * pow(mu, 96.0f);
    float disk = smoothstep(SKY_SUN_DISK_COS - 0.00008f, SKY_SUN_DISK_COS, mu) *
                 step(0.0f, up);
    return color + c.sun_color.rgb * (glow + disk * SKY_SUN_DISK_BRIGHTNESS);
}

#endif

#endif  // LUMI_SKY_H
