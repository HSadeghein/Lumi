#ifndef LUMI_SMOKE_MATH_H
#define LUMI_SMOKE_MATH_H

// The volumetric smoke's lighting and detail maths, compiled by C++
// (tests/test_smoke.cpp checks it) and by HLSL (the smoke kernels run it).
// Scalars only, in plain arithmetic both languages spell the same way; the
// design is section 7 of docs/volumetric_smoke.md.

#include "shader_shared.h"

#ifdef __cplusplus
#include <cmath>
#define LUMI_SMOKE_FN inline
inline float smoke_exp(float x)
{
    return std::exp(x);
}
inline float smoke_sqrt(float x)
{
    return std::sqrt(x);
}
inline float smoke_pow(float x, float y)
{
    return std::pow(x, y);
}
inline float smoke_max(float a, float b)
{
    return a > b ? a : b;
}
inline float smoke_min(float a, float b)
{
    return a < b ? a : b;
}
#else
#define LUMI_SMOKE_FN
#define smoke_exp exp
#define smoke_sqrt sqrt
#define smoke_pow pow
#define smoke_max max
#define smoke_min min
#endif

// Henyey-Greenstein phase for scattering angle theta (cos_theta = 1 is
// straight on, forward) and anisotropy g in (-1, 1). Scaled by 4 pi from
// the textbook form, so it averages to 1 over all directions: isotropic
// scattering is exactly 1, and the lighting needs no 1 / (4 pi) anywhere.
LUMI_SMOKE_FN float smoke_hg(float cos_theta, float g)
{
    float g2    = g * g;
    float denom = smoke_max(1.0f + g2 - 2.0f * g * cos_theta, 1e-4f);
    return (1.0f - g2) / (denom * smoke_sqrt(denom));
}

// Two lobes: a forward one (the bright silver lining looking through a
// cloud's edge towards the sun) and a weaker back one, mixed by `back_mix`.
// Still averages to 1.
LUMI_SMOKE_FN float smoke_phase(float cos_theta, float g_forward, float g_back,
                                float back_mix)
{
    float forward = smoke_hg(cos_theta, g_forward);
    return forward + (smoke_hg(cos_theta, g_back) - forward) * back_mix;
}

// Sunlight scattered at a point whose transmittance towards the sun is
// `transmittance`, with multiple scattering approximated by Wrenninge's
// octaves: octave i keeps b^i of the energy, sees a^i of the extinction and
// c^i of the anisotropy. Light that would die in one scattering event
// survives in the softer octaves, which keeps thick cores from going black.
// Never more than the single-scatter term times sum(b^i).
LUMI_SMOKE_FN float smoke_sun_scatter(float transmittance, float cos_theta,
                                      float g_forward, float g_back,
                                      float back_mix, uint octaves, float a,
                                      float b, float c)
{
    float sum        = 0.0f;
    float energy     = 1.0f;
    float extinction = 1.0f;
    float anisotropy = 1.0f;
    for (uint i = 0u; i < octaves; ++i) {
        sum += energy * smoke_pow(smoke_max(transmittance, 0.0f), extinction) *
               smoke_phase(cos_theta, g_forward * anisotropy,
                           g_back * anisotropy, back_mix);
        energy *= b;
        extinction *= a;
        anisotropy *= c;
    }
    return sum;
}

// The "powder" darkening of a sun-facing rim (Schneider, Horizon Zero
// Dawn): light has had no depth to scatter into yet where the optical depth
// is small. 1 = no darkening; `strength` 0 turns it off.
LUMI_SMOKE_FN float smoke_powder(float optical_depth, float strength)
{
    float powder = 1.0f - smoke_exp(-2.0f * smoke_max(optical_depth, 0.0f));
    return 1.0f + (powder - 1.0f) * strength;
}

// How much of a cell's light reaches one neighbour in one bounce of the
// multiple-scattering diffusion: the share it catches, 1 - exp(-sigma_t h),
// times the share of that it scatters on rather than absorbs (`albedo`),
// split evenly between its six neighbours. Below 1/6 whenever albedo < 1, so
// every bounce is weaker than the last and the light dies out.
LUMI_SMOKE_FN float smoke_bounce_share(float optical_depth, float albedo)
{
    return albedo * (1.0f - smoke_exp(-smoke_max(optical_depth, 0.0f))) / 6.0f;
}

// Density as drawn: the simulated `density`, eroded by detail `noise` (0..1)
// where it is thin and left alone where it is thick, then cut at `edge` and
// rescaled so the boundary is crisp instead of a fog.
LUMI_SMOKE_FN float smoke_detail_density(float density, float noise,
                                         float erosion, float edge)
{
    float thin   = 1.0f - smoke_min(smoke_max(density, 0.0f), 1.0f);
    float eroded = smoke_max(density - erosion * noise * thin, 0.0f);
    return smoke_max(eroded - edge, 0.0f) / smoke_max(1.0f - edge, 1e-3f);
}

// Albedo of a cell holding `density` with `soot` (density x soot fraction):
// clean smoke scatters most light on, soot swallows it.
LUMI_SMOKE_FN float smoke_albedo(float density, float soot, float clean,
                                 float sooty)
{
    float share = density > 1e-5f
                      ? smoke_min(smoke_max(soot / density, 0.0f), 1.0f)
                      : 0.0f;
    return clean + (sooty - clean) * share;
}

// A brush value in the accumulator's fixed point. Truncates towards zero,
// so positive and negative values round alike.
LUMI_SMOKE_FN int smoke_brush_fixed(float value, float scale)
{
    return int(value * scale);
}

#endif  // LUMI_SMOKE_MATH_H
