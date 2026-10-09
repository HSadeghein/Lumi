#ifndef LUMI_TONEMAP_H
#define LUMI_TONEMAP_H

// HLSL only: the tonemap curves the post pass applies. Each takes linear HDR
// (already scaled by exposure) and returns linear 0..1 ready for sRGB
// encoding. Adding a curve: see the checklist in core/tonemap_operator.hpp.
#ifndef __cplusplus

#include "post_constants.h"

// ---- AgX ---------------------------------------------------------------------
// Troy Sobotka's AgX, in the widely used minimal fit by Benjamin Wrensch
// (iolite engine): the inset matrix pulls colours slightly towards the
// achromatic axis, a log2 encoding spans -12.47..+4.03 EV around mid-grey, a
// polynomial sigmoid shapes contrast, and the outset matrix undoes the inset.
// The matrices are listed column by column, so they multiply as mul(v, M).

static const float3x3 AGX_INSET = {
    0.842479062253094f,  0.0423282422610123f, 0.0423756549057051f,
    0.0784335999999992f, 0.878468636469772f,  0.0784336f,
    0.0792237451477643f, 0.0791661274605434f, 0.879142973793104f,
};

static const float3x3 AGX_OUTSET = {
    1.19687900512017f,    -0.0528968517574562f, -0.0529716355144438f,
    -0.0980208811401368f, 1.15190312990417f,    -0.0980434501171241f,
    -0.0990297440797205f, -0.0989611768448433f, 1.15107367264116f,
};

static const float AGX_MIN_EV = -12.47393f;
static const float AGX_MAX_EV = 4.026069f;

// Sixth-order fit of AgX's default contrast sigmoid over [0, 1].
float3 agx_contrast(float3 x)
{
    float3 x2 = x * x;
    float3 x4 = x2 * x2;
    return 15.5f * x4 * x2 - 40.14f * x4 * x + 31.96f * x4 - 6.868f * x2 * x +
           0.4298f * x2 + 0.1191f * x - 0.00232f;
}

// Linear HDR to AgX's display-encoded output (before the outset).
float3 agx_curve(float3 color)
{
    color = mul(max(color, 0.0f), AGX_INSET);
    // log2(0) is -inf, which the clamp turns into the bottom of the range.
    color = clamp(log2(color), AGX_MIN_EV, AGX_MAX_EV);
    color = (color - AGX_MIN_EV) / (AGX_MAX_EV - AGX_MIN_EV);
    return agx_contrast(color);
}

// The standard looks, as an ASC CDL (slope, power, saturation) on the
// display-encoded output.
float3 agx_apply_look(float3 color, uint look)
{
    float3 slope      = float3(1.0f, 1.0f, 1.0f);
    float3 power      = float3(1.0f, 1.0f, 1.0f);
    float  saturation = 1.0f;
    if (look == AGX_LOOK_GOLDEN) {
        slope      = float3(1.0f, 0.9f, 0.5f);
        power      = float3(0.8f, 0.8f, 0.8f);
        saturation = 0.8f;
    } else if (look == AGX_LOOK_PUNCHY) {
        power      = float3(1.35f, 1.35f, 1.35f);
        saturation = 1.4f;
    } else {
        return color;
    }

    float luma = dot(color, float3(0.2126f, 0.7152f, 0.0722f));
    color      = pow(max(color * slope, 0.0f), power);
    return luma + saturation * (color - luma);
}

// Undoes the inset and decodes AgX's 2.2-gamma display output back to linear,
// so every operator hands linear values to the same sRGB encode.
float3 agx_to_linear(float3 color)
{
    color = mul(color, AGX_OUTSET);
    return pow(saturate(color), 2.2f);
}

// ---- Dispatch ----------------------------------------------------------------

// Linear HDR in, linear 0..1 out, by `op` (a TONEMAP_* value).
float3 apply_tonemap(float3 color, uint op, uint look)
{
    if (op == TONEMAP_AGX)
        return agx_to_linear(agx_apply_look(agx_curve(color), look));
    return saturate(color);
}

#endif  // __cplusplus

#endif  // LUMI_TONEMAP_H
