// Particle kernel: emit events. One thread per sub-emitter event the last
// frame's scan recorded; each spawns its event's children. They take the dead
// list's free slots after this frame's spawn batches, at the offsets the scan
// summed, so the result does not depend on thread timing.
//
// Read: events, effects, the dead list, counters.
// Read-write: particles, the alive list.
#include "particle_constants.h"
#include "particle_sim.h"

LUMI_COMPUTE_CONSTANT_BUFFER(particle_frame_constants, Frame, 0);
LUMI_COMPUTE_BUFFER(gpu_particle_event, Events, 0);
LUMI_COMPUTE_BUFFER(gpu_effect_params, Effects, 1);
LUMI_COMPUTE_BUFFER(uint, DeadList, 2);
LUMI_COMPUTE_BUFFER(uint, Counters, 3);
LUMI_COMPUTE_RW_BUFFER(gpu_particle, Particles, 0);
LUMI_COMPUTE_RW_BUFFER(uint, AliveList, 1);

[numthreads(64, 1, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= Counters[PARTICLE_LANE_EVENTS])
        return;

    gpu_particle_event event = Events[id.x];
    uint effect_index = event.info.x;
    uint dead         = Counters[PARTICLE_COUNTER_DEAD];
    uint alive        = Counters[PARTICLE_LANE_ALIVE];
    uint first        = Counters[PARTICLE_COUNTER_CPU_SPAWNED] + event.info.z;
    gpu_effect_params effect = Effects[effect_index];

    for (uint c = 0u; c < event.info.y; ++c) {
        uint k = first + c;
        if (k >= dead)
            break;
        uint slot = DeadList[k];
        // Born when the parent fired, at the end of last frame: a whole
        // frame old by the end of this one.
        Particles[slot] = particle_create(effect, effect_index,
                                          particle_seed(event.info.w, c),
                                          event.position.xyz,
                                          event.velocity.xyz, 0.0f);
        AliveList[alive + k] = slot;
    }
}
