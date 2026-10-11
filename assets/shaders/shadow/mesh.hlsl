// Shadow pass, meshes and boxes: depth only, into one tile of the sun's
// shadow atlas.
//
// Vertex stage: the same vertex and draw-id buffers as the mesh pipeline, but
// only the position is read. Slot 0 holds this cascade's light view-projection,
// pushed once per cascade; the object constants are the frame's, indexed by
// DrawID exactly as geometry/mesh.hlsl does, so the shadow pass re-issues the frame's
// own draw commands rather than building anything of its own.
//
// Fragment stage: nothing. Depth is all the pass writes, and with no outputs
// and no discard the hardware tests and writes it before shading anything.
#include "object_constants.h"
#include "shadow_constants.h"

LUMI_CONSTANT_BUFFER(shadow_pass_constants, Pass, 0);
LUMI_STRUCTURED_BUFFER(object_constants, Objects, 0);

struct VertexInput
{
    float3 Position : TEXCOORD0;
    uint DrawID : TEXCOORD1;
};

float4 vertex_main(VertexInput input) : SV_Position
{
    float4 world = mul(Objects[input.DrawID].model, float4(input.Position, 1.0f));
    return mul(Pass.view_projection, world);
}

void fragment_main()
{
}
