// Particle kernel: scan, step 1 of 3. One group per block of
// PARTICLE_SCAN_BLOCK slots sums each lane over its block.
//
// Read: slot flags. Read-write: block sums (two uint4 per block).
#include "particle_scan.h"

LUMI_COMPUTE_CONSTANT_BUFFER(particle_frame_constants, Frame, 0);
LUMI_COMPUTE_BUFFER(uint, Flags, 0);
LUMI_COMPUTE_RW_BUFFER(uint4, BlockSums, 0);

[numthreads(256, 1, 1)]
void main(uint3 group : SV_GroupID, uint3 local : SV_GroupThreadID)
{
    uint  first = group.x * PARTICLE_SCAN_BLOCK + local.x * 4u;
    uint4 sum_a = uint4(0u, 0u, 0u, 0u);
    uint4 sum_b = uint4(0u, 0u, 0u, 0u);
    for (uint k = 0u; k < 4u; ++k) {
        uint4 a, b;
        particle_lanes(first + k < Frame.pool.x ? Flags[first + k] : 0u, a, b);
        sum_a += a;
        sum_b += b;
    }

    uint4 before_a, before_b, total_a, total_b;
    particle_group_scan(local.x, sum_a, sum_b, before_a, before_b, total_a, total_b);
    if (local.x == 0u) {
        BlockSums[group.x * 2u + 0u] = total_a;
        BlockSums[group.x * 2u + 1u] = total_b;
    }
}
