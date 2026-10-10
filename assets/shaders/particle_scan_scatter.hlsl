// Particle kernel: scan, step 3 of 3. One group per block again: each slot
// finds its place in every list from its block's offset plus the sum of the
// slots before it in the block, and writes itself there:
//   * the alive list (next frame's simulate), or the dead list (next frame's
//     emit) - the dead index of a slot is how many dead slots precede it;
//   * the additive, solid and shadow draw lists, and the alpha sort keys;
//   * a sub-emitter event, if its flags carry one.
// Dead slots' flags are cleared, so an event fires once.
//
// Read: block offsets, particles, effects.
// Read-write: flags, alive list, dead list, draw lists, sort keys, events.
#include "particle_scan.h"
#include "particle_math.h"

LUMI_COMPUTE_CONSTANT_BUFFER(particle_frame_constants, Frame, 0);
LUMI_COMPUTE_BUFFER(uint4, BlockSums, 0);
LUMI_COMPUTE_BUFFER(gpu_particle, Particles, 1);
LUMI_COMPUTE_BUFFER(gpu_effect_params, Effects, 2);
LUMI_COMPUTE_RW_BUFFER(uint, Flags, 0);
LUMI_COMPUTE_RW_BUFFER(uint, AliveList, 1);
LUMI_COMPUTE_RW_BUFFER(uint, DeadList, 2);
// Three lists of pool size each: additive, solid, shadow.
LUMI_COMPUTE_RW_BUFFER(uint, DrawLists, 3);
LUMI_COMPUTE_RW_BUFFER(uint2, SortKeys, 4);
LUMI_COMPUTE_RW_BUFFER(gpu_particle_event, Events, 5);

// The sub-emitter `event` (PARTICLE_EVENT_*) of effect e: its effect.
uint child_effect(gpu_effect_params e, uint event)
{
    return event == PARTICLE_EVENT_SPAWN   ? e.sub_effect.x
           : event == PARTICLE_EVENT_DEATH ? e.sub_effect.y
                                           : e.sub_effect.z;
}

[numthreads(256, 1, 1)]
void main(uint3 group : SV_GroupID, uint3 local : SV_GroupThreadID)
{
    uint pool  = Frame.pool.x;
    uint first = group.x * PARTICLE_SCAN_BLOCK + local.x * 4u;

    uint  flags[4];
    uint4 sum_a = uint4(0u, 0u, 0u, 0u);
    uint4 sum_b = uint4(0u, 0u, 0u, 0u);
    for (uint k = 0u; k < 4u; ++k) {
        flags[k] = first + k < pool ? Flags[first + k] : 0u;
        uint4 a, b;
        particle_lanes(flags[k], a, b);
        sum_a += a;
        sum_b += b;
    }

    uint4 at_a, at_b, total_a, total_b;
    particle_group_scan(local.x, sum_a, sum_b, at_a, at_b, total_a, total_b);
    at_a += BlockSums[group.x * 2u + 0u];
    at_b += BlockSums[group.x * 2u + 1u];

    for (uint s = 0u; s < 4u; ++s) {
        uint slot = first + s;
        if (slot >= pool)
            break;
        uint4 a, b;
        particle_lanes(flags[s], a, b);

        if (a.x != 0u) {
            AliveList[at_a.x] = slot;
        } else {
            DeadList[slot - at_a.x] = slot;
            Flags[slot] = 0u;
        }
        if (a.y != 0u)
            DrawLists[at_a.y] = slot;
        if (a.z != 0u && at_a.z < Frame.pool.y) {
            float3 p     = Particles[slot].position_age.xyz;
            float  depth = max(dot(p, Frame.view_depth.xyz) + Frame.view_depth.w, 0.0f);
            // Ascending order of ~depth is far to near: back to front.
            SortKeys[at_a.z] = uint2(~asuint(depth), slot);
        }
        if (a.w != 0u)
            DrawLists[pool + at_a.w] = slot;
        if (b.x != 0u)
            DrawLists[2u * pool + at_b.x] = slot;
        if (b.y != 0u) {
            gpu_particle p     = Particles[slot];
            uint         event = (flags[s] >> PARTICLE_SLOT_EVENT_SHIFT) & 3u;
            gpu_particle_event record;
            record.position = float4(p.position_age.xyz, 0.0f);
            record.velocity = float4(p.velocity_inv_life.xyz, 0.0f);
            record.info     = uint4(child_effect(Effects[p.misc.x & PARTICLE_EFFECT_MASK], event),
                                    b.z, at_b.z, particle_hash(p.misc.y ^ (event * 0x9E3779B9u)));
            Events[at_b.y] = record;
        }

        at_a += a;
        at_b += b;
    }
}
