// Shadow pass, particles: every particle whose effect casts shadows, as an
// alpha-tested cut-out in the sun's shadow atlas, like shadow_sprite.hlsl.
//
// Vertex stage: slot 0 is this cascade's shadow_pass_constants, slot 1 the
// particle draw constants (where the shadow list starts). The quad faces the
// sun whatever its effect's orientation, so it casts its full shape.
//
// Fragment stage: discards what the particle's image does not cover.
#include "particle_constants.h"
#include "particle_quad.h"
#include "shadow_constants.h"

LUMI_CONSTANT_BUFFER(shadow_pass_constants, Pass, 0);
LUMI_CONSTANT_BUFFER(particle_draw_constants, DrawConstants, 1);
LUMI_STRUCTURED_BUFFER(gpu_particle_render, Render, 0);
LUMI_STRUCTURED_BUFFER(gpu_effect_params, Effects, 1);
LUMI_STRUCTURED_BUFFER(uint, DrawList, 2);

Texture2D<float4> Atlas : register(t0, space2);
SamplerState AtlasSampler : register(s0, space2);

struct VertexOutput
{
    float2 UV : TEXCOORD0;
    nointerpolation float Alpha : TEXCOORD1;
    nointerpolation float4 AtlasRect : TEXCOORD2;
    nointerpolation uint4 Sprite : TEXCOORD3;
    nointerpolation float Frame : TEXCOORD4;
    // Integers travel as integers: a small one bit-cast to a float is a
    // denormal, which the GPU may flush to zero.
    nointerpolation uint Flags : TEXCOORD5;
    float4 Position : SV_Position;
};

VertexOutput vertex_main(uint vertex_id : SV_VertexID,
                         uint instance_id : SV_InstanceID)
{
    uint slot = DrawList[DrawConstants.list.z + instance_id];
    gpu_particle_render r = Render[slot];
    gpu_effect_params   e = Effects[uint(r.velocity_effect.w + 0.5f)];

    float2 corner = PARTICLE_CORNERS[vertex_id];
    float2 local  = particle_rotate(corner * r.size_frame.xy, r.position_rotation.w);
    float3 n      = normalize(-Pass.light_direction.xyz);
    float3 up     = abs(n.y) < 0.99f ? float3(0.0f, 1.0f, 0.0f) : float3(1.0f, 0.0f, 0.0f);
    float3 t      = normalize(cross(up, n));
    float3 b      = cross(n, t);
    float3 world  = r.position_rotation.xyz + t * local.x + b * local.y;

    VertexOutput output;
    output.Position    = mul(Pass.view_projection, float4(world, 1.0f));
    output.UV          = particle_corner_uv(corner);
    output.Alpha       = r.color.a;
    output.AtlasRect   = e.atlas_rect;
    output.Sprite      = e.sprite;
    output.Frame       = r.size_frame.z;
    output.Flags       = e.kind.w;
    return output;
}

void fragment_main(VertexOutput input)
{
    float coverage;
    if ((input.Flags & PARTICLE_EFFECT_TEXTURED) != 0u)
        coverage = Atlas.Sample(AtlasSampler, particle_atlas_uv(input.AtlasRect, input.Sprite,
                                                                input.Frame, input.UV)).a;
    else
        coverage = particle_sprite_alpha(input.Sprite.x, input.UV);
    if (coverage * input.Alpha < 0.5f)
        discard;
}
