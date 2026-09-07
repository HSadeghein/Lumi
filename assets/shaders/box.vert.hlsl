// Vertex stage for the procedural floor/player boxes: position and a flat
// per-face color straight through to the fragment stage.
//
// The #include resolves against sdl_backend::get_shader_include_dir(), which is
// the staged copy of src/shared - the same headers the C++ side compiles, so
// camera_constants can never drift between CPU and GPU.
#include "camera_constants.h"

LUMI_CONSTANT_BUFFER(camera_constants, Camera, 0);

struct Input
{
    float3 Position : TEXCOORD0;
    float4 Color : TEXCOORD1;
};

struct Output
{
    float4 Color : TEXCOORD0;
    float4 Position : SV_Position;
};

Output main(Input input)
{
    Output output;
    output.Color = input.Color;
    output.Position = mul(Camera.view_projection, float4(input.Position, 1.0f));
    return output;
}
