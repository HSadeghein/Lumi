// Particle kernel: scan, step 2 of 3. One group turns the per-block sums into
// each block's offset (an exclusive prefix sum, in place), and writes the
// totals: the counters, and the draw passes' indirect arguments.
//
// Read-write: block sums, counters, indirect arguments.
#include "particle_scan.h"

LUMI_COMPUTE_CONSTANT_BUFFER(particle_frame_constants, Frame, 0);
LUMI_COMPUTE_RW_BUFFER(uint4, BlockSums, 0);
LUMI_COMPUTE_RW_BUFFER(uint, Counters, 1);
LUMI_COMPUTE_RW_BUFFER(uint, Args, 2);

// Vertices per particle quad: two triangles, expanded in particle_quad.h.
static const uint QUAD_VERTICES = 6u;

void write_draw(uint at, uint instances)
{
    Args[at + 0u] = QUAD_VERTICES;
    Args[at + 1u] = instances;
    Args[at + 2u] = 0u;
    Args[at + 3u] = 0u;
}

[numthreads(256, 1, 1)]
void main(uint3 local : SV_GroupThreadID)
{
    uint blocks = Frame.pool.x / PARTICLE_SCAN_BLOCK;
    uint per    = (blocks + PARTICLE_SCAN_THREADS - 1u) / PARTICLE_SCAN_THREADS;
    uint first  = local.x * per;
    uint last   = min(first + per, blocks);

    uint4 sum_a = uint4(0u, 0u, 0u, 0u);
    uint4 sum_b = uint4(0u, 0u, 0u, 0u);
    for (uint i = first; i < last; ++i) {
        sum_a += BlockSums[i * 2u + 0u];
        sum_b += BlockSums[i * 2u + 1u];
    }

    uint4 before_a, before_b, total_a, total_b;
    particle_group_scan(local.x, sum_a, sum_b, before_a, before_b, total_a, total_b);

    for (uint j = first; j < last; ++j) {
        uint4 a = BlockSums[j * 2u + 0u];
        uint4 b = BlockSums[j * 2u + 1u];
        BlockSums[j * 2u + 0u] = before_a;
        BlockSums[j * 2u + 1u] = before_b;
        before_a += a;
        before_b += b;
    }

    if (local.x != 0u)
        return;

    Counters[PARTICLE_LANE_ALIVE]    = total_a.x;
    Counters[PARTICLE_LANE_ADDITIVE] = total_a.y;
    Counters[PARTICLE_LANE_ALPHA]    = total_a.z;
    Counters[PARTICLE_LANE_SOLID]    = total_a.w;
    Counters[PARTICLE_LANE_SHADOW]   = total_b.x;
    Counters[PARTICLE_LANE_EVENTS]   = total_b.y;
    Counters[PARTICLE_LANE_CHILDREN] = total_b.z;
    Counters[PARTICLE_COUNTER_DEAD]  = Frame.pool.x - total_a.x;

    write_draw(PARTICLE_ARGS_DRAW_ADDITIVE, total_a.y);
    write_draw(PARTICLE_ARGS_DRAW_ALPHA, min(total_a.z, Frame.pool.y));
    write_draw(PARTICLE_ARGS_DRAW_SOLID, total_a.w);
    write_draw(PARTICLE_ARGS_DRAW_SHADOW, total_b.x);
}
