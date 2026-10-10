// Particle kernel: bitonic sort, in-block pass. One group sorts
// PARTICLE_SORT_BLOCK keys in shared memory. With Sort.k == 0 it is the first
// pass: it fills the slots past this frame's alpha count with sentinels and
// sorts each block completely. Otherwise it finishes stage Sort.k for every
// compare distance that fits in a block, after the global passes did the
// longer ones. Keys are (key, slot) pairs compared as one 64-bit number, so
// equal depths still sort the same way every run.
//
// Read: counters. Read-write: sort keys.
#include "particle_constants.h"

LUMI_COMPUTE_CONSTANT_BUFFER(particle_sort_constants, Sort, 0);
LUMI_COMPUTE_BUFFER(uint, Counters, 0);
LUMI_COMPUTE_RW_BUFFER(uint2, SortKeys, 0);

groupshared uint2 g_keys[PARTICLE_SORT_BLOCK];

bool greater(uint2 a, uint2 b)
{
    return a.x > b.x || (a.x == b.x && a.y > b.y);
}

// One compare-and-swap step of stage k at distance j, over the block.
void sort_step(uint thread, uint base, uint k, uint j)
{
    uint lo  = ((thread & ~(j - 1u)) << 1u) | (thread & (j - 1u));
    uint hi  = lo | j;
    bool up  = ((base + lo) & k) == 0u;
    uint2 a  = g_keys[lo];
    uint2 b  = g_keys[hi];
    if (greater(a, b) == up) {
        g_keys[lo] = b;
        g_keys[hi] = a;
    }
    GroupMemoryBarrierWithGroupSync();
}

[numthreads(512, 1, 1)]
void main(uint3 group : SV_GroupID, uint3 local : SV_GroupThreadID)
{
    uint base  = group.x * PARTICLE_SORT_BLOCK;
    uint count = min(Counters[PARTICLE_LANE_ALPHA], Sort.capacity);

    for (uint e = local.x; e < PARTICLE_SORT_BLOCK; e += PARTICLE_SORT_THREADS) {
        uint2 key = SortKeys[base + e];
        if (Sort.k == 0u && base + e >= count)
            key = uint2(0xFFFFFFFFu, 0xFFFFFFFFu);
        g_keys[e] = key;
    }
    GroupMemoryBarrierWithGroupSync();

    if (Sort.k == 0u) {
        for (uint k = 2u; k <= PARTICLE_SORT_BLOCK; k <<= 1u)
            for (uint j = k >> 1u; j > 0u; j >>= 1u)
                sort_step(local.x, base, k, j);
    } else {
        for (uint j = PARTICLE_SORT_BLOCK >> 1u; j > 0u; j >>= 1u)
            sort_step(local.x, base, Sort.k, j);
    }

    for (uint w = local.x; w < PARTICLE_SORT_BLOCK; w += PARTICLE_SORT_THREADS)
        SortKeys[base + w] = g_keys[w];
}
