// Particle kernel: emit. One thread per particle this frame's spawn batches
// ask for. Thread i takes the i-th free slot of the dead list (built in slot
// order by last frame's scan) and the i-th place after the alive particles in
// the alive list, so which slot a particle gets - and everything after - is
// the same on every run.
//
// Read: spawn batches, effects, the dead list, counters.
// Read-write: particles, the alive list.
#include "particle_constants.h"
#include "particle_sim.h"

LUMI_COMPUTE_CONSTANT_BUFFER(particle_frame_constants, Frame, 0);
LUMI_COMPUTE_BUFFER(gpu_spawn_batch, Batches, 0);
LUMI_COMPUTE_BUFFER(gpu_effect_params, Effects, 1);
LUMI_COMPUTE_BUFFER(uint, DeadList, 2);
LUMI_COMPUTE_BUFFER(uint, Counters, 3);
LUMI_COMPUTE_RW_BUFFER(gpu_particle, Particles, 0);
LUMI_COMPUTE_RW_BUFFER(uint, AliveList, 1);

// The batch thread i belongs to: the last whose first particle is <= i.
uint find_batch(uint i)
{
    uint lo = 0u;
    uint hi = Frame.counts.x;
    while (hi - lo > 1u) {
        uint mid = (lo + hi) / 2u;
        if (Batches[mid].info.z <= i)
            lo = mid;
        else
            hi = mid;
    }
    return lo;
}

[numthreads(64, 1, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    uint i = id.x;
    if (i >= Frame.counts.y || i >= Counters[PARTICLE_COUNTER_DEAD])
        return;

    gpu_spawn_batch batch = Batches[find_batch(i)];
    uint  local = i - batch.info.z;
    uint  count = max(batch.info.y, 1u);
    // Spread over the step: particle `local` is born a fraction f through
    // it, at that point of the emitter's path, and has lived the rest of the
    // step plus the steps after it by the end of the frame.
    float f            = (float(local) + 0.5f) / float(count);
    float3 origin      = lerp(batch.position_from.xyz, batch.position_to.xyz, f);
    float age_at_end   = batch.position_to.w + (1.0f - f) * batch.position_from.w;
    uint  seed         = particle_seed(batch.info.w, batch.serial.x + local);
    uint  effect_index = batch.info.x;

    uint slot = DeadList[i];
    Particles[slot] = particle_create(Effects[effect_index], effect_index, seed,
                                      origin, batch.velocity.xyz,
                                      age_at_end - Frame.time.x);
    AliveList[Counters[PARTICLE_LANE_ALIVE] + i] = slot;
}
