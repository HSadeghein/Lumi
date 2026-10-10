// Smoke resolve: lays the march target over the HDR scene.
//
// Vertex stage: the full-screen triangle, as composite.hlsl.
//
// Fragment stage: upsamples the march target to this pixel - bilinear,
// weighted towards the march texels whose depth matches this pixel's, so
// smoke stays behind the edge of anything in front of it - or nearest, for
// the pixel-art look, which also bands the smoke's opacity with the 4x4
// Bayer pattern. Writes (light, transmittance) for the fixed-function blend
//     scene = light * 1 + scene * transmittance
// which composites the smoke in one pass. The smoke views write alpha 0, so
// they replace the scene instead.
//
// Every texture is read through a point sampler: the filtering is done here.
#include "color_space.h"
#include "composite_constants.h"
#include "pixel_art.h"
#include "smoke_constants.h"

Texture2D<float4> MarchTexture : register(t0, space2);
SamplerState MarchSampler : register(s0, space2);
Texture2D<float> MarchDepth : register(t1, space2);
SamplerState MarchDepthSampler : register(s1, space2);
Texture2D<float> SceneDepth : register(t2, space2);
SamplerState SceneDepthSampler : register(s2, space2);

LUMI_FRAGMENT_CONSTANT_BUFFER(smoke_resolve_constants, Resolve, 0);

struct VertexOutput
{
    float2 UV : TEXCOORD0;
    float4 Position : SV_Position;
};

VertexOutput vertex_main(uint vertex_id : SV_VertexID)
{
    float2 uv = float2((vertex_id << 1) & 2, vertex_id & 2);

    VertexOutput output;
    output.UV       = uv;
    output.Position = float4(uv.x * 2.0f - 1.0f, 1.0f - uv.y * 2.0f, 0.0f, 1.0f);
    return output;
}

// Depth difference over which two samples stop counting as the same
// surface: about ten world units under the orthographic camera.
static const float DEPTH_SIGMA = 0.005f;

float4 march_at(float2 texel)
{
    return MarchTexture.SampleLevel(MarchSampler, (texel + 0.5f) * Resolve.march_size.zw, 0.0f);
}

float march_depth_at(float2 texel)
{
    return MarchDepth.SampleLevel(MarchDepthSampler, (texel + 0.5f) * Resolve.march_size.zw, 0.0f);
}

// The march target at uv, upsampled towards this pixel's own depth.
float4 upsampled(float2 uv, float depth)
{
    float2 f    = uv * Resolve.march_size.xy - 0.5f;
    float2 base = floor(f);
    float2 w    = f - base;
    float2 last = Resolve.march_size.xy - 1.0f;

    float4 sum        = float4(0.0f, 0.0f, 0.0f, 0.0f);
    float  weights    = 0.0f;
    float4 closest    = float4(0.0f, 0.0f, 0.0f, 1.0f);
    float  closest_dd = 1e9f;
    for (uint k = 0u; k < 4u; ++k) {
        float2 o        = float2(k & 1u, k >> 1u);
        float2 texel    = clamp(base + o, 0.0f, last);
        float  bilinear = (o.x > 0.5f ? w.x : 1.0f - w.x) * (o.y > 0.5f ? w.y : 1.0f - w.y);
        float  dd       = abs(march_depth_at(texel) - depth);
        float4 value    = march_at(texel);
        float  weight   = bilinear * exp(-dd / DEPTH_SIGMA);
        sum += value * weight;
        weights += weight;
        if (dd < closest_dd) {
            closest_dd = dd;
            closest    = value;
        }
    }
    return weights > 1e-4f ? sum / weights : closest;
}

float4 fragment_main(VertexOutput input) : SV_Target0
{
    float2 uv = input.UV;
    float4 smoke;
    if (Resolve.mode.y > 0.5f) {
        float2 texel = min(floor(uv * Resolve.march_size.xy), Resolve.march_size.xy - 1.0f);
        smoke        = march_at(texel);

        // Pixel-art bands: the opacity rounded to a few steps, the Bayer
        // threshold deciding which way each art pixel near an edge rounds,
        // and the light scaled along so its colour per opacity is kept.
        float bands = Resolve.mode.z;
        if (bands > 0.0f) {
            float opacity   = 1.0f - smoke.a;
            float threshold = 0.5f + (bayer4(texel) - 0.5f) * Resolve.mode.w;
            float banded    = saturate(floor(opacity * bands + threshold) / bands);
            smoke.rgb *= banded / max(opacity, 1e-4f);
            smoke.a = 1.0f - banded;
        }
    } else {
        float depth = SceneDepth.SampleLevel(SceneDepthSampler, uv, 0.0f);
        smoke       = upsampled(uv, depth);
    }

    uint view = uint(Resolve.mode.x + 0.5f);
    if (view == GBUFFER_VIEW_SMOKE_DENSITY)
        return float4((1.0f - smoke.a).xxx, 0.0f);
    if (view == GBUFFER_VIEW_SMOKE_LIGHT)
        return float4(linear_to_srgb(smoke.rgb), 0.0f);
    return smoke;
}
