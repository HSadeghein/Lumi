// Smoke kernel: init. One thread per cell. Empties every field the
// simulation carries from step to step - both velocity and medium textures
// and both pressure textures - and both halves of the brush accumulator, so
// smoke that starts (again) starts from still, empty air.
//
// Read-write: velocity x2, medium x2, pressure x2, the brush accumulator.
#include "smoke_constants.h"

LUMI_COMPUTE_CONSTANT_BUFFER(smoke_step_constants, Step, 0);
LUMI_COMPUTE_RW_TEXTURE3D(float4, "rgba16f", Velocity0, 0);
LUMI_COMPUTE_RW_TEXTURE3D(float4, "rgba16f", Velocity1, 1);
LUMI_COMPUTE_RW_TEXTURE3D(float4, "rgba16f", Medium0, 2);
LUMI_COMPUTE_RW_TEXTURE3D(float4, "rgba16f", Medium1, 3);
LUMI_COMPUTE_RW_TEXTURE3D(float, "r32f", Pressure0, 4);
LUMI_COMPUTE_RW_TEXTURE3D(float, "r32f", Pressure1, 5);
LUMI_COMPUTE_RW_BUFFER(uint, Brush, 0);

[numthreads(4, 4, 4)]
void main(uint3 id : SV_DispatchThreadID)
{
    if (any(id >= Step.dims.xyz))
        return;

    float4 zero = float4(0.0f, 0.0f, 0.0f, 0.0f);
    Velocity0[id] = zero;
    Velocity1[id] = zero;
    Medium0[id]   = zero;
    Medium1[id]   = zero;
    Pressure0[id] = 0.0f;
    Pressure1[id] = 0.0f;

    // One fine cell per half-grid cell clears it, in both halves.
    if (any((id % SMOKE_HALF) != 0u))
        return;
    uint index = smoke_cell_index(id / SMOKE_HALF, Step.half_dims.xyz);
    for (uint h = 0u; h < 2u; ++h) {
        uint base = (h * Step.half_dims.w + index) * SMOKE_BRUSH_UINTS;
        for (uint c = 0u; c < SMOKE_BRUSH_UINTS; ++c)
            Brush[base + c] = 0u;
    }
}
