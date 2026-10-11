// Particle kernel: init. Runs once when the particle system is created or
// cleared: every pool slot dead and free, no lists, an empty light volume.
//
// Read-write: the dead list, slot flags, counters and light accumulator.
#include "particle_constants.h"

LUMI_COMPUTE_CONSTANT_BUFFER(particle_frame_constants, Frame, 0);
LUMI_COMPUTE_RW_BUFFER(uint, DeadList, 0);
LUMI_COMPUTE_RW_BUFFER(uint, Flags, 1);
LUMI_COMPUTE_RW_BUFFER(uint, Counters, 2);
LUMI_COMPUTE_RW_BUFFER(uint, LightAccum, 3);

[numthreads(64, 1, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    uint i    = id.x;
    uint pool = Frame.pool.x;
    if (i < pool) {
        DeadList[i] = i;
        Flags[i]    = 0u;
    }

    // Both halves of the accumulator: see particles/simulate/light_resolve.hlsl.
    uint cells = Frame.light_dims.x * Frame.light_dims.y * Frame.light_dims.z;
    if (i < cells * PARTICLE_LIGHT_CELL_UINTS * 2u)
        LightAccum[i] = 0u;

    if (i < PARTICLE_COUNTER_COUNT)
        Counters[i] = i == PARTICLE_COUNTER_DEAD ? pool : 0u;
}
