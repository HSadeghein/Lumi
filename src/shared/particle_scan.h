#ifndef LUMI_PARTICLE_SCAN_H
#define LUMI_PARTICLE_SCAN_H

// HLSL only: the prefix sum the three scan kernels share. Every pool slot's
// flags (written by simulate) become one count per lane, and the prefix sums
// of those counts say where each slot goes in each list. Lists built this way
// are in slot order - the same order on every run, unlike lists appended to
// with atomics - which is what makes a frame of particles replay exactly.
#ifndef __cplusplus

#include "particle_constants.h"

// A slot's contribution to each lane: `a` = alive, additive, alpha, solid;
// `b` = shadow, event, children, unused.
void particle_lanes(uint flags, out uint4 a, out uint4 b)
{
    uint alive = flags & PARTICLE_SLOT_ALIVE;
    uint cls = (flags >> PARTICLE_SLOT_CLASS_SHIFT) & PARTICLE_SLOT_CLASS_MASK;
    uint event = (flags >> PARTICLE_SLOT_EVENT_SHIFT) & 3u;
    a          = uint4(alive, cls == 1u ? 1u : 0u, cls == 2u ? 1u : 0u,
                       cls == 3u ? 1u : 0u);
    b = uint4((flags & PARTICLE_SLOT_SHADOW) != 0u ? alive : 0u,
              event != 0u ? 1u : 0u,
              event != 0u ? flags >> PARTICLE_SLOT_CHILDREN_SHIFT : 0u, 0u);
}

groupshared uint4 g_scan_a[PARTICLE_SCAN_THREADS];
groupshared uint4 g_scan_b[PARTICLE_SCAN_THREADS];

// Exclusive prefix sum of (a, b) over the group's threads, in thread order,
// and the group's total. Every thread of the group must call it.
void particle_group_scan(uint thread, uint4 a, uint4 b, out uint4 before_a,
                         out uint4 before_b, out uint4 total_a,
                         out uint4 total_b)
{
    g_scan_a[thread] = a;
    g_scan_b[thread] = b;
    GroupMemoryBarrierWithGroupSync();

    // Hillis-Steele: after the step with `offset`, each entry sums the
    // 2 * offset entries ending at it.
    for (uint offset = 1u; offset < PARTICLE_SCAN_THREADS; offset <<= 1u) {
        uint4 add_a = thread >= offset ? g_scan_a[thread - offset]
                                       : uint4(0u, 0u, 0u, 0u);
        uint4 add_b = thread >= offset ? g_scan_b[thread - offset]
                                       : uint4(0u, 0u, 0u, 0u);
        GroupMemoryBarrierWithGroupSync();
        g_scan_a[thread] += add_a;
        g_scan_b[thread] += add_b;
        GroupMemoryBarrierWithGroupSync();
    }

    before_a = g_scan_a[thread] - a;
    before_b = g_scan_b[thread] - b;
    total_a  = g_scan_a[PARTICLE_SCAN_THREADS - 1u];
    total_b  = g_scan_b[PARTICLE_SCAN_THREADS - 1u];
}

#endif

#endif  // LUMI_PARTICLE_SCAN_H
