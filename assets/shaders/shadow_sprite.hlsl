// Shadow pass, sprites: each sprite's frame as an alpha-tested cut-out in the
// sun's shadow atlas, so a character's shadow has the character's shape.
//
// Vertex stage: like sprite.hlsl, no vertex buffer - each instance is one quad
// expanded from SV_VertexID out of the frame's sprite buffer. Slot 0 is this
// cascade's shadow_pass_constants, slot 1 where the draw's instances start.
// The quad does not face the camera here but stands upright and turns about
// the vertical to face the sun, so its shadow keeps the sprite's width
// whichever way the sun stands; a camera-facing quad seen side-on by the sun
// would cast a sliver.
//
// Fragment stage: discards the transparent texels, as sprite.hlsl does.
#include "shadow_constants.h"
#include "sprite_constants.h"

LUMI_CONSTANT_BUFFER(shadow_pass_constants, Pass, 0);
LUMI_CONSTANT_BUFFER(sprite_batch_constants, Batch, 1);
LUMI_STRUCTURED_BUFFER(sprite_instance, Sprites, 0);

Texture2D<float4> SpriteTexture : register(t0, space2);
SamplerState SpriteSampler : register(s0, space2);

// Matches sprite.hlsl: x spans [-0.5, 0.5] around the anchor, y runs from 0
// (the feet) up to 1.
static const float2 CORNERS[6] = {
    float2(-0.5f, 0.0f), float2(0.5f, 0.0f), float2(0.5f, 1.0f),
    float2(-0.5f, 0.0f), float2(0.5f, 1.0f), float2(-0.5f, 1.0f),
};

struct VertexOutput
{
    float2 UV : TEXCOORD0;
    float Alpha : TEXCOORD1;
    float4 Position : SV_Position;
};

VertexOutput vertex_main(uint vertex_id : SV_VertexID,
                         uint instance_id : SV_InstanceID)
{
    sprite_instance sprite = Sprites[Batch.first_instance + instance_id];
    float2 corner = CORNERS[vertex_id];

    // Horizontal and square to the sunlight. Kept pointing along +x, the way
    // the sheet faces, so the cut-out is not mirrored; a sun straight
    // overhead has no horizontal direction and falls back to +x itself.
    float3 light = Pass.light_direction.xyz;
    float2 across = float2(-light.z, light.x);
    across = dot(across, across) > 1e-6f ? normalize(across) : float2(1.0f, 0.0f);
    across *= across.x < 0.0f ? -1.0f : 1.0f;

    float3 world = sprite.anchor.xyz +
                   float3(across.x, 0.0f, across.y) * (corner.x * sprite.size.x) +
                   float3(0.0f, corner.y * sprite.size.y, 0.0f);

    VertexOutput output;
    output.Position = mul(Pass.view_projection, float4(world, 1.0f));
    output.UV = float2(lerp(sprite.uv_rect.x, sprite.uv_rect.z, corner.x + 0.5f),
                       lerp(sprite.uv_rect.w, sprite.uv_rect.y, corner.y));
    output.Alpha = sprite.tint.a;
    return output;
}

void fragment_main(VertexOutput input)
{
    if (SpriteTexture.Sample(SpriteSampler, input.UV).a * input.Alpha < 0.5f)
        discard;
}
