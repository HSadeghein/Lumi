// Particle kernel: bitonic sort, global pass. One compare-and-swap of stage
// Sort.k at distance Sort.j per thread, for the distances too long to do in a
// block's shared memory (see particles/lists/sort_local.hlsl).
//
// Read-write: sort keys.
#include "particle_constants.h"

LUMI_COMPUTE_CONSTANT_BUFFER(particle_sort_constants, Sort, 0);
LUMI_COMPUTE_RW_BUFFER(uint2, SortKeys, 0);

bool greater(uint2 a, uint2 b)
{
    return a.x > b.x || (a.x == b.x && a.y > b.y);
}

[numthreads(256, 1, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= Sort.capacity / 2u)
        return;
    uint j  = Sort.j;
    uint lo = ((id.x & ~(j - 1u)) << 1u) | (id.x & (j - 1u));
    uint hi = lo | j;
    bool up = (lo & Sort.k) == 0u;
    uint2 a = SortKeys[lo];
    uint2 b = SortKeys[hi];
    if (greater(a, b) == up) {
        SortKeys[lo] = b;
        SortKeys[hi] = a;
    }
}
