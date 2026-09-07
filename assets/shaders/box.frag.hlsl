// Fragment stage for the procedural boxes: the per-face brightness is already
// baked into the vertex color, so there is nothing to light here.
struct Input
{
    float4 Color : TEXCOORD0;
};

float4 main(Input input) : SV_Target0
{
    return input.Color;
}
