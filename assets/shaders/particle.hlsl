// Particle draws.
//
// vertex_main: no vertex buffer. Each instance is one particle, found through
// this pass' list (an index list, or the sorted keys for alpha), its look read
// from the render data simulate wrote and its effect's params; the quad is
// expanded from SV_VertexID (particle_quad.h). Lit alpha particles are lit
// here, once per vertex at the particle's centre: ambient, sun (in the
// volumetric smoke's shadow), the frame's lights and the particle light
// volume. Alpha and additive particles fade by the smoke between them and
// the camera, since the smoke was composited before them. Shared by both
// pipelines below.
//
// fragment_main (particle pipeline): additive and premultiplied-alpha
// particles into the HDR scene target after composite. Soft particles fade
// against the G-buffer depth, read as a texture since nothing is bound as a
// depth target here.
//
// fragment_gbuffer (particle G-buffer pipeline): solid particles,
// alpha-tested into the G-buffer like sprites, so composite lights them.
#include "camera_constants.h"
#include "gbuffer_layout.h"
#include "lighting.h"
#include "material_ids.h"
#include "particle_constants.h"
#include "particle_light.h"
#include "particle_quad.h"
#include "smoke_volume.h"

LUMI_CONSTANT_BUFFER(camera_constants, Camera, 0);
LUMI_CONSTANT_BUFFER(particle_draw_constants, DrawConstants, 1);
LUMI_CONSTANT_BUFFER(particle_light_constants, Volume, 2);

// Vertex samplers: the particle light volume, for lit particles; the
// volumetric smoke's medium and light environment.
Texture2D<float4> VolumeR : register(t0, space0);
SamplerState VolumeSamplerR : register(s0, space0);
Texture2D<float4> VolumeG : register(t1, space0);
SamplerState VolumeSamplerG : register(s1, space0);
Texture2D<float4> VolumeB : register(t2, space0);
SamplerState VolumeSamplerB : register(s2, space0);
Texture3D<float4> SmokeMedium : register(t3, space0);
SamplerState SmokeMediumSampler : register(s3, space0);
Texture3D<float4> SmokeEnv : register(t4, space0);
SamplerState SmokeEnvSampler : register(s4, space0);
LUMI_STRUCTURED_BUFFER(gpu_particle_render, Render, 5);
LUMI_STRUCTURED_BUFFER(gpu_effect_params, Effects, 6);
LUMI_STRUCTURED_BUFFER(uint, DrawList, 7);
LUMI_STRUCTURED_BUFFER(uint2, SortKeys, 8);
LUMI_STRUCTURED_BUFFER(gpu_light, Lights, 9);

// The particle atlas twice, filtered and nearest-neighbour (for
// pixel-snapped effects), then the G-buffer depth for soft particles.
LUMI_FRAGMENT_CONSTANT_BUFFER(particle_draw_constants, FragmentConstants, 0);
Texture2D<float4> Atlas : register(t0, space2);
SamplerState AtlasSampler : register(s0, space2);
Texture2D<float4> AtlasPoint : register(t1, space2);
SamplerState AtlasPointSampler : register(s1, space2);
Texture2D<float> SceneDepth : register(t2, space2);
SamplerState SceneDepthSampler : register(s2, space2);

// Every fragment stage reads every member: SDL_GPU's D3D12 path links the
// stages by their interpolant layout, so an output one stage drops makes the
// pipeline fail to build.
struct VertexOutput
{
    // xy = 0..1 over the quad, v down. z = view depth of the particle, for
    // soft particles. w: unused.
    float4 UV : TEXCOORD0;
    // Linear rgb and alpha.
    nointerpolation float4 Color : TEXCOORD1;
    // rgb = light reaching a lit particle (1 when unlit), w = emission.
    nointerpolation float4 Light : TEXCOORD2;
    nointerpolation float4 AtlasRect : TEXCOORD3;
    // x sprite shape, y flipbook columns, z rows, w frames.
    nointerpolation uint4 Sprite : TEXCOORD4;
    // x flipbook frame, y soft fade distance, zw art pixels across the quad
    // (0 when not pixel-snapped).
    nointerpolation float4 Info : TEXCOORD5;
    // x effect flags, y blend.
    nointerpolation uint2 Flags : TEXCOORD6;
    float4 Position : SV_Position;
};

// Light arriving at a particle at p: like a sprite, by distance alone.
float3 particle_lighting(float3 p)
{
    surface s;
    s.position      = p;
    s.normal        = float3(0.0f, 0.0f, 1.0f);
    s.ignore_normal = true;

    float4 smoke = smoke_volume_environment(DrawConstants.smoke_origin, DrawConstants.smoke_inv_extent,
                                            SmokeEnv, SmokeEnvSampler, p);
    float3 light = lerp(DrawConstants.ambient_ground.rgb * smoke.z, DrawConstants.ambient_sky.rgb * smoke.y, 0.75f) +
                   DrawConstants.sun_color.rgb * smoke.x;
    for (uint i = 0u; i < DrawConstants.list.y; ++i)
        light += evaluate_light(Lights[i], s);

    float4 r, g, b;
    particle_volume_sample(Volume, VolumeR, VolumeSamplerR, VolumeG, VolumeSamplerG,
                           VolumeB, VolumeSamplerB, p, r, g, b);
    return light + particle_volume_light(r, g, b, s.normal, true);
}

VertexOutput vertex_main(uint vertex_id : SV_VertexID,
                         uint instance_id : SV_InstanceID)
{
    uint slot = DrawConstants.list.x == 1u ? SortKeys[instance_id].y
                                           : DrawList[DrawConstants.list.z + instance_id];
    gpu_particle_render r = Render[slot];
    gpu_effect_params   e = Effects[uint(r.velocity_effect.w + 0.5f)];

    float3 position = r.position_rotation.xyz;
    float2 size     = r.size_frame.xy;
    float2 grid     = float2(0.0f, 0.0f);
    if ((e.kind.w & PARTICLE_EFFECT_PIXEL_SNAP) != 0u) {
        particle_pixel_snap(position, size, DrawConstants.pixel_cell.xyz);
        grid = size / DrawConstants.pixel_cell.x;
    }

    float2 corner = PARTICLE_CORNERS[vertex_id];

    VertexOutput output;
    output.Position  = particle_corner_clip(r, e, position, size, corner, Camera);
    output.UV        = float4(particle_corner_uv(corner),
                              -mul(Camera.view, float4(position, 1.0f)).z, 0.0f);
    output.Color     = r.color;
    output.Light     = float4(1.0f, 1.0f, 1.0f, r.size_frame.w);
    output.AtlasRect = e.atlas_rect;
    output.Sprite    = e.sprite;
    output.Info      = float4(r.size_frame.z, e.look.y, grid);
    output.Flags     = uint2(e.kind.w, e.kind.y);
    if ((e.kind.w & PARTICLE_EFFECT_LIT) != 0u && e.kind.y == PARTICLE_BLEND_ALPHA)
        output.Light.rgb = particle_lighting(position);

    // Seen through the smoke in front of it: the smoke is already in the
    // scene target, so fading the particle by it is what puts it inside.
    if (e.kind.y != PARTICLE_BLEND_SOLID && DrawConstants.smoke_origin.w > 0.0f) {
        float3 to_camera = DrawConstants.smoke_view.w > 0.5f
                               ? normalize(Camera.eye_position.xyz - position)
                               : DrawConstants.smoke_view.xyz;
        output.Color.a *= smoke_volume_view_transmittance(
            DrawConstants.smoke_origin, DrawConstants.smoke_inv_extent,
            DrawConstants.smoke_inv_extent.w, SmokeMedium, SmokeMediumSampler, position, to_camera);
    }
    return output;
}

// One flipbook frame of the particle's texture at uv.
float4 atlas_frame(VertexOutput input, float frame, float2 uv)
{
    float2 at = particle_atlas_uv(input.AtlasRect, input.Sprite, frame, uv);
    return input.Info.z > 0.0f ? AtlasPoint.Sample(AtlasPointSampler, at)
                               : Atlas.Sample(AtlasSampler, at);
}

// The particle's image at its (possibly pixel-quantised) uv: the flipbook
// frame from the atlas, or its procedural shape in white.
float4 particle_image(VertexOutput input)
{
    float2 uv = input.UV.xy;
    if (input.Info.z > 0.0f)
        uv = (floor(uv * input.Info.zw) + 0.5f) / input.Info.zw;

    if ((input.Flags.x & PARTICLE_EFFECT_TEXTURED) == 0u)
        return float4(1.0f, 1.0f, 1.0f, particle_sprite_alpha(input.Sprite.x, uv));

    float  frame = input.Info.x;
    float4 image = atlas_frame(input, frame, uv);
    if ((input.Flags.x & PARTICLE_EFFECT_FRAME_BLEND) != 0u)
        image = lerp(image, atlas_frame(input, frame + 1.0f, uv), frac(frame));
    return image;
}

// View-space distance of the scene surface behind this pixel.
float scene_view_depth(float4 position)
{
    // Sampled at the texel centre rather than Load()ed: Load of a depth
    // texture reads 0 through SDL_GPU's D3D12 path.
    float width, height;
    SceneDepth.GetDimensions(width, height);
    float  depth  = SceneDepth.SampleLevel(SceneDepthSampler, position.xy / float2(width, height), 0.0f);
    float4 params = FragmentConstants.depth_params;
    if (params.z > 0.5f)
        return params.x + depth * (params.y - params.x);
    return params.x * params.y / max(params.y - depth * (params.y - params.x), 1e-4f);
}

float4 fragment_main(VertexOutput input) : SV_Target0
{
    // The overdraw view: every covering layer adds the same amount.
    if (FragmentConstants.list.w != 0u)
        return float4(0.06f, 0.025f, 0.01f, 0.0f);

    float4 image = particle_image(input);
    float  alpha = input.Color.a * image.a;
    if (input.Info.y > 0.0f)
        alpha *= saturate((scene_view_depth(input.Position) - input.UV.z) / input.Info.y);
    if (alpha <= 0.001f)
        discard;

    float3 color = input.Color.rgb * image.rgb * input.Light.rgb * input.Light.w;
    // Premultiplied: additive particles add their light and cover nothing.
    if (input.Flags.y == PARTICLE_BLEND_ADDITIVE)
        return float4(color * alpha, 0.0f);
    return float4(color * alpha, alpha);
}

GBufferOutput fragment_gbuffer(VertexOutput input)
{
    float4 image = particle_image(input);
    if (input.Color.a * image.a < 0.5f)
        discard;

    float3 albedo = input.Color.rgb * image.rgb;
    // Behind the camera's near plane: not drawn, as the HDR pass' soft fade
    // would not draw it either.
    if (input.UV.z < 0.0f)
        discard;

    GBufferOutput output;
    output.Albedo     = float4(albedo, 1.0f);
    // A solid particle's emission is light added on top of its lit colour.
    output.Emissive   = float4(albedo * input.Light.w, 0.0f);
    output.MaterialID = encode_material_id(MATERIAL_ID_PARTICLE);
    // Lit by distance alone (MATERIAL_ID_PARTICLE), so the normal only
    // needs to face roughly towards the camera.
    output.Normal     = encode_normal(float3(0.0f, 0.0f, 1.0f));
    return output;
}
