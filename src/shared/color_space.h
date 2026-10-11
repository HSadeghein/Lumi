#ifndef LUMI_COLOR_SPACE_H
#define LUMI_COLOR_SPACE_H

// Colour-space conversions, in one place for both sides: sRGB <-> linear (the
// exact piecewise IEC 61966-2-1 curves) and linear sRGB -> OKLab, the
// perceptual space palette matching measures distance in.
//
// The engine's colour pipeline:
//   * Colours a person picks - box colours, tints, light colours, ambient,
//     the background, sprite textures - are sRGB, as a colour picker or an
//     image editor shows them. They are converted to linear exactly once:
//     authored constants by the renderer when it packs them for the GPU
//     (srgb_to_linear below), textures by the GPU itself (their format is
//     *_UNORM_SRGB, so sampling decodes).
//   * glTF material and vertex colours are linear by the glTF spec and are
//     used as they are.
//   * Lighting runs in linear and the composite pass writes linear HDR into
//     the scene target. The post pass (post/post.hlsl) tonemaps it and encodes to
//     sRGB (linear_to_srgb) because the swapchain is a plain UNORM format that
//     stores whatever value it is given.

#ifdef __cplusplus

#include <cmath>

#include "core/math.hpp"

namespace lumi {

[[nodiscard]] inline float srgb_to_linear(float c)
{
    return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
}

[[nodiscard]] inline float linear_to_srgb(float c)
{
    return c <= 0.0031308f ? c * 12.92f
                           : 1.055f * std::pow(c, 1.0f / 2.4f) - 0.055f;
}

[[nodiscard]] inline float3 srgb_to_linear(const float3& c)
{
    return {srgb_to_linear(c.x), srgb_to_linear(c.y), srgb_to_linear(c.z)};
}

// Alpha is coverage, not colour, and stays as it is.
[[nodiscard]] inline float4 srgb_to_linear(const float4& c)
{
    return {srgb_to_linear(c.x), srgb_to_linear(c.y), srgb_to_linear(c.z), c.w};
}

// Linear sRGB to OKLab (Bjorn Ottosson, 2020): L is perceived lightness in
// [0, 1], a/b the green-red and blue-yellow axes. Equal distances look about
// equally different, which is what nearest-colour matching needs.
[[nodiscard]] inline float3 linear_to_oklab(const float3& c)
{
    const float l = std::cbrt(0.4122214708f * c.x + 0.5363325363f * c.y +
                              0.0514459929f * c.z);
    const float m = std::cbrt(0.2119034982f * c.x + 0.6806995451f * c.y +
                              0.1073969566f * c.z);
    const float s = std::cbrt(0.0883024619f * c.x + 0.2817188376f * c.y +
                              0.6299787005f * c.z);
    return {0.2104542553f * l + 0.7936177850f * m - 0.0040720468f * s,
            1.9779984951f * l - 2.4285922050f * m + 0.4505937099f * s,
            0.0259040371f * l + 0.7827717662f * m - 0.8086757660f * s};
}

}  // namespace lumi

#else  // HLSL

float3 srgb_to_linear(float3 c)
{
    return select(c <= 0.04045f, c / 12.92f, pow((c + 0.055f) / 1.055f, 2.4f));
}

// Negative input (which no lit colour should produce) is clamped rather than
// fed to pow, which would return NaN.
float3 linear_to_srgb(float3 c)
{
    c = max(c, 0.0f);
    return select(c <= 0.0031308f, c * 12.92f,
                  1.055f * pow(c, 1.0f / 2.4f) - 0.055f);
}

// Linear sRGB to OKLab; see the C++ version above. The cube root of a
// negative value is kept negative rather than becoming NaN.
float3 linear_to_oklab(float3 c)
{
    float3 lms =
        float3(dot(c, float3(0.4122214708f, 0.5363325363f, 0.0514459929f)),
               dot(c, float3(0.2119034982f, 0.6806995451f, 0.1073969566f)),
               dot(c, float3(0.0883024619f, 0.2817188376f, 0.6299787005f)));
    lms = sign(lms) * pow(abs(lms), 1.0f / 3.0f);
    return float3(
        dot(lms, float3(0.2104542553f, 0.7936177850f, -0.0040720468f)),
        dot(lms, float3(1.9779984951f, -2.4285922050f, 0.4505937099f)),
        dot(lms, float3(0.0259040371f, 0.7827717662f, -0.8086757660f)));
}

#endif  // __cplusplus

#endif  // LUMI_COLOR_SPACE_H
