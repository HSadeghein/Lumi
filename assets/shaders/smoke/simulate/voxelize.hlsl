// Smoke kernel: voxelize. One thread per cell. Marks the cells whose centre
// lies inside a blocking obstacle as solid, with which obstacle it is, so the
// fluid kernels can impose its velocity. Every cell is written every frame,
// so nothing needs clearing and a moved obstacle leaves no trace.
//
// The list is short (the colliders inside the domain, culled on the CPU) and
// read in order: when obstacles overlap, the later one wins, the same on
// every run.
//
// Read: the obstacle list. Read-write: the obstacle cells.
#include "smoke_sim.h"

LUMI_COMPUTE_CONSTANT_BUFFER(smoke_step_constants, Step, 0);
LUMI_COMPUTE_BUFFER(gpu_smoke_obstacle, Obstacles, 0);
LUMI_COMPUTE_RW_BUFFER(uint, ObstacleCells, 0);

[numthreads(4, 4, 4)]
void main(uint3 id : SV_DispatchThreadID)
{
    if (any(id >= Step.dims.xyz))
        return;

    float3 p      = smoke_cell_centre(Step, float3(id));
    uint   result = 0u;
    for (uint i = 0u; i < Step.counts.x; ++i) {
        gpu_smoke_obstacle o = Obstacles[i];
        if (all(p >= o.box_min.xyz) && all(p <= o.box_max.xyz))
            result = SMOKE_OBSTACLE_SOLID | ((i + 1u) << SMOKE_OBSTACLE_INDEX_SHIFT);
    }
    ObstacleCells[smoke_cell_index(id, Step.dims.xyz)] = result;
}
