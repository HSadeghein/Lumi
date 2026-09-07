// Vertex stage for loaded meshes. Slot 0 holds the per-frame camera, slot 1 the
// per-draw object constants; both headers are the ones the C++ side compiles,
// staged next to the executable as the shader include directory.
#include "camera_constants.h"
#include "object_constants.h"

LUMI_CONSTANT_BUFFER(camera_constants, Camera, 0);
LUMI_CONSTANT_BUFFER(object_constants, Object, 1);

struct Input
{
    float3 Position : TEXCOORD0;
    float3 Normal : TEXCOORD1;
    float2 UV : TEXCOORD2;
    float4 Color : TEXCOORD3;
};

struct Output
{
    float4 Color : TEXCOORD0;
    float3 Normal : TEXCOORD1;
    float4 Position : SV_Position;
};

Output main(Input input)
{
    Output output;
    float4 world = mul(Object.model, float4(input.Position, 1.0f));
    output.Position = mul(Camera.view_projection, world);
    // The model matrix only ever scales and translates here, so the inverse
    // transpose reduces to dividing each axis by its scale.
    output.Normal = normalize(input.Normal * Object.normal_scale.xyz);
    output.Color = input.Color * Object.base_color;
    return output;
}
