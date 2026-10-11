// Particle kernel: kickoff. One thread at the start of each frame turns last
// frame's counts into this frame's work: how many particles the spawn batches
// and last frame's sub-emitter events may still get from the dead list, how
// many particles simulate runs over, and the indirect dispatch sizes.
//
// Read-write: the counters and the indirect arguments.
#include "particle_constants.h"

LUMI_COMPUTE_CONSTANT_BUFFER(particle_frame_constants, Frame, 0);
LUMI_COMPUTE_RW_BUFFER(uint, Counters, 0);
LUMI_COMPUTE_RW_BUFFER(uint, Args, 1);

uint groups(uint count)
{
    return (count + PARTICLE_THREADS - 1u) / PARTICLE_THREADS;
}

[numthreads(1, 1, 1)]
void main()
{
    uint alive    = Counters[PARTICLE_LANE_ALIVE];
    uint dead     = Counters[PARTICLE_COUNTER_DEAD];
    uint events   = Counters[PARTICLE_LANE_EVENTS];
    uint children = Counters[PARTICLE_LANE_CHILDREN];

    // Spawn batches first, then sub-emitter children, in the dead list's
    // order; whatever does not fit in the pool is simply not born.
    uint cpu_spawned   = min(Frame.counts.y, dead);
    uint child_spawned = min(children, dead - cpu_spawned);

    Counters[PARTICLE_COUNTER_CPU_SPAWNED] = cpu_spawned;
    Counters[PARTICLE_COUNTER_SIMULATE]    = alive + cpu_spawned + child_spawned;

    Args[PARTICLE_ARGS_SIMULATE + 0u] = groups(alive + cpu_spawned + child_spawned);
    Args[PARTICLE_ARGS_SIMULATE + 1u] = 1u;
    Args[PARTICLE_ARGS_SIMULATE + 2u] = 1u;
    Args[PARTICLE_ARGS_EMIT_EVENTS + 0u] = child_spawned > 0u ? groups(events) : 0u;
    Args[PARTICLE_ARGS_EMIT_EVENTS + 1u] = 1u;
    Args[PARTICLE_ARGS_EMIT_EVENTS + 2u] = 1u;
}
