// Vertex stage for sprites. There is no vertex buffer: each instance is one
// quad, expanded here from SV_VertexID, with its placement and frame read from
// the sprite storage buffer. Slot 0 is the per-frame camera shared with the
// mesh pipeline; slot 1 says where this draw's instances start.
#include "camera_constants.h"
#include "sprite_constants.h"

LUMI_CONSTANT_BUFFER(camera_constants, Camera, 0);
LUMI_CONSTANT_BUFFER(sprite_batch_constants, Batch, 1);
LUMI_STRUCTURED_BUFFER(sprite_instance, Sprites, 0);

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

struct Output
{
    float2 UV : TEXCOORD0;
    float4 Tint : TEXCOORD1;
    float4 Position : SV_Position;
};

Output main(uint vertex_id : SV_VertexID, uint instance_id : SV_InstanceID)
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

    Output output;
    output.Position = mul(Camera.projection, view_position);
    output.UV = float2(lerp(sprite.uv_rect.x, sprite.uv_rect.z, corner.x + 0.5f),
                       lerp(sprite.uv_rect.w, sprite.uv_rect.y, corner.y));
    output.Tint = sprite.tint;
    return output;
}
