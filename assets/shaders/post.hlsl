// Post pass: the composite pass's linear HDR scene to the 8-bit swapchain.
//
//   exposure -> tonemap (tonemap.h) -> sRGB encode -> palette snap or dither
//
// Drawn as one full-screen triangle. The G-buffer's depth, normal and
// material are read only to lay the palette dither on the world's art-pixel
// grid, so the pattern sticks to surfaces as the camera moves.

#include "color_space.h"
#include "composite_constants.h"
#include "gbuffer_layout.h"
#include "material_ids.h"
#include "pixel_art.h"
#include "post_constants.h"
#include "tonemap.h"

Texture2D<float4> SceneTexture : register(t0, space2);
SamplerState SceneSampler : register(s0, space2);
Texture2D<float> DepthTexture : register(t1, space2);
SamplerState DepthSampler : register(s1, space2);
Texture2D<float4> NormalTexture : register(t2, space2);
SamplerState NormalSampler : register(s2, space2);
Texture2D<float> MaterialTexture : register(t3, space2);
SamplerState MaterialSampler : register(s3, space2);

LUMI_FRAGMENT_CONSTANT_BUFFER(post_constants, Post, 0);
LUMI_FRAGMENT_CONSTANT_BUFFER(palette_constants, Palette, 1);

struct VertexOutput
{
    float2 UV : TEXCOORD0;
    float4 Position : SV_Position;
};

VertexOutput vertex_main(uint vertex_id : SV_VertexID)
{
    // (0,0), (2,0), (0,2): covers [0,1] in uv, [-1,1] in clip space.
    float2 uv = float2((vertex_id << 1) & 2, vertex_id & 2);

    VertexOutput output;
    output.UV = uv;
    // Texture v runs down while clip-space y runs up.
    output.Position = float4(uv.x * 2.0f - 1.0f, 1.0f - uv.y * 2.0f, 0.0f, 1.0f);
    return output;
}

// Ordered-dither threshold in [0, 1) for this pixel. On geometry the 4x4
// Bayer pattern is laid on the surface's art-pixel cells - the same cells the
// composite pass bands light on - so it moves with the world. The background
// has no surface; it uses art-pixel-sized blocks of the screen (the fixed
// camera maps one world unit to one screen pixel), so its checker is no finer
// than the art.
float dither_threshold(float2 uv, float2 screen_pixel)
{
    uint material =
        decode_material_id(MaterialTexture.Sample(MaterialSampler, uv));
    if (material == MATERIAL_ID_NONE)
        return bayer4(floor(screen_pixel / Post.cell_size.x));

    float depth = DepthTexture.Sample(DepthSampler, uv);
    float3 normal = decode_normal(NormalTexture.Sample(NormalSampler, uv));
    float4 clip = float4(uv.x * 2.0f - 1.0f, 1.0f - uv.y * 2.0f, depth, 1.0f);
    float4 world = mul(Post.inverse_view_projection, clip);

    float3 cell_size = Post.cell_size.xyz;
    // Half a cell into the surface, so the face's own cell is used rather
    // than flickering between the two its plane splits.
    float3 cell = pixel_cell(world.xyz / world.w - normal * (cell_size * 0.5f),
                             cell_size);
    return bayer4(face_axes(cell, normal));
}

// The palette colour nearest to `display` (display-encoded sRGB), measured in
// OKLab. The dither nudges the colour before matching, so a shade between two
// palette entries becomes a checker of both instead of a hard band.
float3 snap_to_palette(float3 display, float threshold)
{
    display = saturate(display + (threshold - 0.5f) * Post.palette_dither);
    float3 lab = linear_to_oklab(srgb_to_linear(display));

    uint best = 0;
    float best_distance = 1e30f;
    for (uint i = 0; i < Post.palette_count; ++i) {
        float3 delta = lab - Palette.oklab[i].xyz;
        float distance = dot(delta, delta);
        if (distance < best_distance) {
            best_distance = distance;
            best = i;
        }
    }
    return Palette.srgb[best].rgb;
}

float4 fragment_main(VertexOutput input) : SV_Target0
{
    float3 scene = SceneTexture.Sample(SceneSampler, input.UV).rgb;

    // The G-buffer debug views are already display values - except the
    // smoke slices, which are drawn over the lit scene and tonemapped with
    // it.
    if (Post.view != GBUFFER_VIEW_FINAL &&
        Post.view != GBUFFER_VIEW_SMOKE_OBSTACLES &&
        Post.view != GBUFFER_VIEW_SMOKE_VELOCITY)
        return float4(scene, 1.0f);

    float3 display = linear_to_srgb(
        apply_tonemap(scene * Post.exposure, Post.tonemap, Post.agx_look));

    if (Post.palette_count > 0)
        return float4(
            snap_to_palette(display,
                            dither_threshold(input.UV, input.Position.xy)),
            1.0f);

    // Half a quantization step either way, in an ordered pattern: smooth
    // gradients stop showing 8-bit bands, and the noise is invisible.
    display += (bayer4(floor(input.Position.xy)) - 0.5f) * Post.output_dither /
               255.0f;
    return float4(display, 1.0f);
}
