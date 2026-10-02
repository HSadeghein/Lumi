// Sprite pipeline.
//
// Vertex stage: there is no vertex buffer. Each instance is one quad, expanded
// here from SV_VertexID, with its placement and frame read from the sprite
// storage buffer. Slot 0 is the per-frame camera shared with the mesh
// pipeline; slot 1 says where this draw's instances start.
//
// Fragment stage: writes into the G-buffer like the mesh pipeline does;
// sprites emit nothing for now. Pixel art has hard-edged alpha, so transparent
// texels are discarded rather than blended: the pipeline can then depth-test
// and depth-write like any opaque geometry, and sprites never need sorting.
#include "camera_constants.h"
#include "gbuffer_layout.h"
#include "material_ids.h"
#include "sprite_constants.h"

LUMI_CONSTANT_BUFFER(camera_constants, Camera, 0);
LUMI_CONSTANT_BUFFER(sprite_batch_constants, Batch, 1);
LUMI_STRUCTURED_BUFFER(sprite_instance, Sprites, 0);

// Fragment samplers live in space2 under SDL_GPU, texture and sampler sharing
// the slot index passed to bind_fragment_samplers.
Texture2D<float4> SpriteTexture : register(t0, space2);
SamplerState SpriteSampler : register(s0, space2);

// Pulls the quad toward the camera by this many view-space units. The quad
// stands exactly where the floor under its feet is, so without it the bottom
// row of pixels would z-fight with the ground.
static const float DEPTH_BIAS = 1.0f;

// Two triangles over the quad: x spans [-0.5, 0.5] around the anchor and y
// runs from 0 (the anchor, at the feet) up to 1.
static const float2 CORNERS[6] = {
    float2(-0.5f, 0.0f), float2(0.5f, 0.0f), float2(0.5f, 1.0f),
    float2(-0.5f, 0.0f), float2(0.5f, 1.0f), float2(-0.5f, 1.0f),
};

struct VertexOutput
{
    float2 UV : TEXCOORD0;
    float4 Tint : TEXCOORD1;
    // Towards the camera, as the quad itself faces. The same for every
    // vertex; kept as an interpolant since the fragment stage cannot read the
    // camera constants.
    float3 Normal : TEXCOORD2;
    float4 Position : SV_Position;
};

VertexOutput vertex_main(uint vertex_id : SV_VertexID,
                         uint instance_id : SV_InstanceID)
{
    sprite_instance sprite = Sprites[Batch.first_instance + instance_id];
    float2 corner = CORNERS[vertex_id];

    // Built in view space so the quad always faces the camera. The fixed
    // camera's projection does not map a view unit to the same number of
    // pixels on both axes (it stretches y to compensate for its tilt), so y is
    // rescaled to keep texels square on screen. Under the free camera's
    // perspective projection the ratio is 1 and this does nothing.
    float pixels_per_unit_x = abs(Camera.projection[0][0]) * Camera.viewport.x;
    float pixels_per_unit_y = abs(Camera.projection[1][1]) * Camera.viewport.y;
    float2 axis_scale = float2(1.0f, pixels_per_unit_x / pixels_per_unit_y);

    float4 view_position = mul(Camera.view, float4(sprite.anchor.xyz, 1.0f));
    view_position.xy += corner * sprite.size.xy * axis_scale;
    view_position.z += DEPTH_BIAS;

    VertexOutput output;
    output.Position = mul(Camera.projection, view_position);
    output.UV = float2(lerp(sprite.uv_rect.x, sprite.uv_rect.z, corner.x + 0.5f),
                       lerp(sprite.uv_rect.w, sprite.uv_rect.y, corner.y));
    output.Tint = sprite.tint;
    output.Normal = normalize(Camera.eye_position.xyz - Camera.target_position.xyz);
    return output;
}

GBufferOutput fragment_main(VertexOutput input)
{
    float4 color = SpriteTexture.Sample(SpriteSampler, input.UV) * input.Tint;
    if (color.a < 0.5f)
        discard;

    GBufferOutput output;
    output.Albedo = float4(color.rgb, 1.0f);
    output.Emissive = float4(0.0f, 0.0f, 0.0f, 0.0f);
    output.MaterialID = encode_material_id(MATERIAL_ID_SPRITE);
    output.Normal = encode_normal(input.Normal);
    return output;
}
