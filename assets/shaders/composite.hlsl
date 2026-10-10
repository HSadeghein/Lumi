// Composite pass.
//
// Vertex stage: one triangle that covers the whole screen, generated from
// SV_VertexID with no vertex buffer. The triangle overshoots the viewport so
// the rasteriser clips it to exactly the screen, which avoids the seam a
// two-triangle quad has along its diagonal.
//
// Fragment stage: reads the G-buffer back, lights it, and writes the linear
// HDR scene target, which the post pass (post.hlsl) tonemaps to the screen.
// Every pixel gets hemisphere ambient, the sun (shadowed through the cascaded
// shadow atlas and by the volumetric smoke) and each light in the frame's
// light buffer; pixels with no geometry get the sky (sky.h). The debug views put a single target on screen
// instead.
//
// Every target is bound as a texture/sampler pair in slot order, matching
// renderer.cpp, and read through a point sampler so each pixel gets exactly
// its own texel.
#include "color_space.h"
#include "composite_constants.h"
#include "gbuffer_layout.h"
#include "lighting.h"
#include "material_ids.h"
#include "particle_light.h"
#include "pixel_art.h"
#include "shadow_constants.h"
#include "sky.h"
#include "smoke_volume.h"

Texture2D<float4> AlbedoTexture : register(t0, space2);
SamplerState AlbedoSampler : register(s0, space2);
Texture2D<float4> EmissiveTexture : register(t1, space2);
SamplerState EmissiveSampler : register(s1, space2);
Texture2D<float> MaterialTexture : register(t2, space2);
SamplerState MaterialSampler : register(s2, space2);
Texture2D<float4> NormalTexture : register(t3, space2);
SamplerState NormalSampler : register(s3, space2);
Texture2D<float> DepthTexture : register(t4, space2);
SamplerState DepthSampler : register(s4, space2);
// The sun's shadow atlas, read through a comparison sampler: each lookup
// returns the filtered fraction of texels the point is in front of.
Texture2D<float> ShadowTexture : register(t5, space2);
SamplerComparisonState ShadowSampler : register(s5, space2);

// The particle light volume (particle_light.h): one L1 spherical harmonic
// atlas per colour channel, each read through its own linear sampler.
Texture2D<float4> ParticleLightR : register(t6, space2);
SamplerState ParticleLightSamplerR : register(s6, space2);
Texture2D<float4> ParticleLightG : register(t7, space2);
SamplerState ParticleLightSamplerG : register(s7, space2);
Texture2D<float4> ParticleLightB : register(t8, space2);
SamplerState ParticleLightSamplerB : register(s8, space2);

// The volumetric smoke's light environment (smoke_volume.h): its
// transmittance towards the sun and its sky occlusion, per cell.
Texture3D<float4> SmokeEnv : register(t9, space2);
SamplerState SmokeEnvSampler : register(s9, space2);

// Storage buffer slot 0, which SDL_GPU numbers after the ten samplers above.
LUMI_FRAGMENT_STRUCTURED_BUFFER(gpu_light, Lights, 10);

LUMI_FRAGMENT_CONSTANT_BUFFER(composite_constants, Composite, 0);
LUMI_FRAGMENT_CONSTANT_BUFFER(pixel_art_constants, PixelArt, 1);
LUMI_FRAGMENT_CONSTANT_BUFFER(shadow_constants, Shadow, 2);
LUMI_FRAGMENT_CONSTANT_BUFFER(particle_light_constants, ParticleLight, 3);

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

// A distinct, saturated colour per material id, so neighbouring ids are easy to
// tell apart. NONE stays black.
float3 material_debug_color(uint id)
{
    if (id == MATERIAL_ID_NONE)
        return float3(0.0f, 0.0f, 0.0f);
    float hue = frac(float(id) * 0.618034f);
    float3 rgb = saturate(abs(frac(hue + float3(0.0f, 2.0f, 1.0f) / 3.0f) * 6.0f - 3.0f) - 1.0f);
    return lerp(float3(0.25f, 0.25f, 0.25f), rgb, 0.85f);
}

// The world-space point this pixel's depth sample lies on. SDL_GPU's clip
// space is y-up with depth in [0, 1], while uv runs down the screen.
float3 world_position(float2 uv, float depth)
{
    float4 clip = float4(uv.x * 2.0f - 1.0f, 1.0f - uv.y * 2.0f, depth, 1.0f);
    float4 world = mul(Composite.inverse_view_projection, clip);
    return world.xyz / world.w;
}

// The volumetric smoke's light environment at `s`; open air outside it.
float4 smoke_at(surface s)
{
    return smoke_volume_environment(Composite.smoke_origin,
                                    Composite.smoke_inv_extent, SmokeEnv,
                                    SmokeEnvSampler, s.position);
}

// Hemisphere ambient arriving at `s`, less what smoke above (or below)
// hides of the sky (or ground).
float3 ambient_light(surface s)
{
    float  up      = s.normal.y * 0.5f + 0.5f;
    float4 smoke   = smoke_at(s);
    float  visible = lerp(1.0f, lerp(smoke.z, smoke.y, up), Composite.smoke_inv_extent.w);
    return lerp(Composite.ambient_ground.rgb, Composite.ambient_sky.rgb, up) *
           visible;
}

// The sun's shadow at `s`, 1 = lit. Surfaces look up off their normal;
// sprites, whose normal faces the camera rather than anything drawn on them,
// look up from a point moved towards the sun, clear of their own caster.
float sun_shadow_at(surface s, out uint cascade)
{
    float3 to_sun = Composite.sun_to_light.xyz;
    return s.ignore_normal
               ? sun_shadow(Shadow, ShadowTexture, ShadowSampler, s.position,
                            to_sun, Shadow.bias.z, cascade)
               : sun_shadow(Shadow, ShadowTexture, ShadowSampler, s.position,
                            s.normal, 0.0f, cascade);
}

// The sun arriving at `s`. Faces turned away from it skip the shadow lookup
// entirely: they are dark either way.
float3 sun_light(surface s)
{
    float3 to_sun = Composite.sun_to_light.xyz;
    if (facing(s, to_sun) <= 0.0f || all(Composite.sun_color.rgb <= 0.0f))
        return float3(0.0f, 0.0f, 0.0f);
    uint cascade;
    return evaluate_sun_light(to_sun, Composite.sun_color.rgb,
                              sun_shadow_at(s, cascade) * smoke_at(s).x, s);
}

// Light from the particle light volume arriving at `s`.
float3 particle_light(surface s)
{
    float4 r, g, b;
    particle_volume_sample(ParticleLight, ParticleLightR, ParticleLightSamplerR,
                           ParticleLightG, ParticleLightSamplerG,
                           ParticleLightB, ParticleLightSamplerB, s.position,
                           r, g, b);
    return particle_volume_light(r, g, b, s.normal, s.ignore_normal);
}

// The sun, every light in the frame and the particles' light, arriving at
// `s`; ambient not included.
float3 direct_light(surface s)
{
    float3 light = sun_light(s) + particle_light(s);
    for (uint i = 0; i < Composite.light_count; ++i)
        light += evaluate_light(Lights[i], s);
    return light;
}

// Light for a pixel-art surface. The whole art pixel is lit as its centre, so
// light falls off in blocks rather than smoothly; then the brightness is
// rounded to one of a few bands, with a Bayer pattern deciding which way each
// pixel rounds near a band's edge. Both use the face's own cells, so the
// pattern sticks to the surface instead of swimming as the camera pans.
//
// Only the lights are banded. Ambient is the same across a whole face, so
// banding it would at best do nothing and at worst dither every flat face
// whose ambient level falls between two bands; pixel art keeps those flat.
float3 pixel_art_light(surface s)
{
    float3 px = pixel_cell_size(PixelArt);
    float3 cell = pixel_cell(s.position - s.normal * (px * 0.5f), px);

    // Snap only along the face: the axis the face points down stays where it
    // is, or the lit point would leave the surface.
    float3 n = abs(s.normal);
    float3 facing_axis = n.y >= n.x && n.y >= n.z ? float3(0.0f, 1.0f, 0.0f)
                       : n.z >= n.x               ? float3(0.0f, 0.0f, 1.0f)
                                                  : float3(1.0f, 0.0f, 0.0f);
    s.position = lerp((cell + 0.5f) * px, s.position, facing_axis);

    float3 light = direct_light(s);

    // Banded on brightness and scaled back onto the colour, so a warm light
    // stays warm instead of each channel stepping on its own.
    float brightness = max(light.r, max(light.g, light.b));
    float threshold = 0.5f + (bayer4(face_axes(cell, s.normal)) - 0.5f) * PixelArt.dither;
    float banded = floor(brightness * PixelArt.light_bands + threshold) /
                   PixelArt.light_bands;
    return ambient_light(s) + light * (banded / max(brightness, 1e-4f));
}

// The sky seen through this pixel; see composite_constants::sky_forward.
float3 sky_at(float2 uv)
{
    float2 ndc = float2(uv.x * 2.0f - 1.0f, 1.0f - uv.y * 2.0f);
    float3 direction = normalize(Composite.sky_forward.xyz +
                                 ndc.x * Composite.sky_right.xyz +
                                 ndc.y * Composite.sky_up.xyz);
    return sky_radiance(Composite, direction);
}

surface surface_at(uint material, float3 normal, float depth, float2 uv)
{
    surface s;
    s.position = world_position(uv, depth);
    s.normal = normal;
    s.ignore_normal =
        material == MATERIAL_ID_SPRITE || material == MATERIAL_ID_PARTICLE;
    return s;
}

// GBUFFER_VIEW_SHADOW: white where the sun reaches, dark where it is
// shadowed, tinted by the cascade that answered; grey where no cascade does.
float3 shadow_debug_color(uint material, float3 normal, float depth, float2 uv)
{
    static const float3 CASCADE_TINTS[SHADOW_MAX_CASCADES] = {
        float3(1.0f, 0.35f, 0.35f), float3(0.35f, 1.0f, 0.35f),
        float3(0.4f, 0.5f, 1.0f), float3(1.0f, 0.9f, 0.3f),
    };
    if (material == MATERIAL_ID_NONE)
        return float3(0.0f, 0.0f, 0.0f);
    uint cascade;
    float lit = sun_shadow_at(surface_at(material, normal, depth, uv), cascade);
    float3 tint = cascade < SHADOW_MAX_CASCADES ? CASCADE_TINTS[cascade]
                                                : float3(0.5f, 0.5f, 0.5f);
    return tint * (0.2f + 0.8f * lit);
}

float3 shade(uint material, float3 albedo, float3 emissive, float3 normal,
             float depth, float2 uv)
{
    if (material == MATERIAL_ID_NONE)
        return sky_at(uv);
    if (material == MATERIAL_ID_UNLIT)
        return albedo + emissive;

    surface s = surface_at(material, normal, depth, uv);

    float3 light = material == MATERIAL_ID_PIXEL_ART
                       ? pixel_art_light(s)
                       : ambient_light(s) + direct_light(s);
    return albedo * light + emissive;
}

float4 fragment_main(VertexOutput input) : SV_Target0
{
    uint material =
        decode_material_id(MaterialTexture.Sample(MaterialSampler, input.UV));
    float3 albedo = AlbedoTexture.Sample(AlbedoSampler, input.UV).rgb;
    float3 emissive = EmissiveTexture.Sample(EmissiveSampler, input.UV).rgb;
    float3 normal = decode_normal(NormalTexture.Sample(NormalSampler, input.UV));
    float depth = DepthTexture.Sample(DepthSampler, input.UV);

    // The final image is linear HDR for the post pass to tonemap. The debug
    // views are finished display values the post pass passes through: colour
    // targets encoded to sRGB, data targets (normals, ids, depth) raw.
    float3 color;
    if (Composite.view == GBUFFER_VIEW_ALBEDO)
        color = linear_to_srgb(albedo);
    else if (Composite.view == GBUFFER_VIEW_NORMAL)
        color = material == MATERIAL_ID_NONE ? float3(0.0f, 0.0f, 0.0f)
                                             : normal * 0.5f + 0.5f;
    else if (Composite.view == GBUFFER_VIEW_EMISSIVE)
        color = linear_to_srgb(emissive);
    else if (Composite.view == GBUFFER_VIEW_MATERIAL)
        color = material_debug_color(material);
    else if (Composite.view == GBUFFER_VIEW_DEPTH)
        // Raw device depth, near = white. Under the orthographic game camera
        // this is linear in distance; under the free camera's perspective it
        // bunches up towards the far end.
        color = (1.0f - depth).xxx;
    else if (Composite.view == GBUFFER_VIEW_SHADOW)
        color = shadow_debug_color(material, normal, depth, input.UV);
    else if (Composite.view == GBUFFER_VIEW_PARTICLE_LIGHT)
        color = material == MATERIAL_ID_NONE
                    ? float3(0.0f, 0.0f, 0.0f)
                    : linear_to_srgb(particle_light(surface_at(material, normal, depth, input.UV)));
    else if (Composite.view == GBUFFER_VIEW_PARTICLE_OVERDRAW)
        // Black: the particle pass adds each layer on top.
        color = float3(0.0f, 0.0f, 0.0f);
    else
        color = shade(material, albedo, emissive, normal, depth, input.UV);

    return float4(color, 1.0f);
}
