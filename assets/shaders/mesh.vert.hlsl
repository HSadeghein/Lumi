// Vertex stage for loaded meshes. Slot 0 holds the per-frame camera; per-draw
// object constants live in a storage buffer instead of a second uniform
// buffer, one entry per indirect draw command, indexed by DrawID — an
// instance-rate attribute rather than SV_InstanceID, since SV_InstanceID's
// relationship to a draw's first_instance is not consistent across backends
// while instance-rate vertex fetch is. Both headers are the ones the C++ side
// compiles, staged next to the executable as the shader include directory.
#include "camera_constants.h"
#include "object_constants.h"

LUMI_CONSTANT_BUFFER(camera_constants, Camera, 0);
LUMI_STRUCTURED_BUFFER(object_constants, Objects, 0);

struct Input
{
    float3 Position : TEXCOORD0;
    float3 Normal : TEXCOORD1;
    float2 UV : TEXCOORD2;
    float4 Color : TEXCOORD3;
    uint DrawID : TEXCOORD4;
};

struct Output
{
    float4 Color : TEXCOORD0;
    float3 Normal : TEXCOORD1;
    float Lighting : TEXCOORD2;
    float4 Position : SV_Position;
};

Output main(Input input)
{
    object_constants object = Objects[input.DrawID];

    Output output;
    float4 world = mul(object.model, float4(input.Position, 1.0f));
    output.Position = mul(Camera.view_projection, world);
    // The model matrix only ever scales and translates here, so the inverse
    // transpose reduces to dividing each axis by its scale.
    output.Normal = normalize(input.Normal * object.normal_scale.xyz);
    output.Color = input.Color * object.base_color;
    output.Lighting = object.normal_scale.w;
    return output;
}
