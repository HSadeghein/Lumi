#ifndef LUMI_PARTICLE_FIELDS_H
#define LUMI_PARTICLE_FIELDS_H

// HLSL only: what a scene force field (the particle_force_field component)
// does at a point. Shared by the particle simulate kernel and the smoke
// forces kernel, so particles and smoke feel the same wind.
#ifndef __cplusplus

#include "particle_constants.h"

// Acceleration from one force field at p, units per second squared. Sets
// `killed` when p is inside a kill field.
float3 apply_force_field(gpu_force_field field, float3 p, inout bool killed)
{
    float3 centre   = field.position_radius.xyz;
    float  radius   = max(field.position_radius.w, 1e-3f);
    float3 dir      = field.direction_strength.xyz;
    float  strength = field.direction_strength.w;
    bool   in_box = all(p >= field.box_min.xyz) && all(p <= field.box_max.xyz);

    switch (field.info.x) {
        case FORCE_FIELD_ATTRACTOR: {
            float3 d    = centre - p;
            float  dist = length(d);
            if (dist < radius && dist > 1e-3f)
                return d / dist * strength * (1.0f - dist / radius);
            break;
        }
        case FORCE_FIELD_VORTEX: {
            float3 r    = p - centre;
            float3 perp = r - dir * dot(r, dir);
            float  dist = length(perp);
            if (dist < radius && dist > 1e-3f)
                return cross(dir, perp / dist) * strength *
                       (1.0f - dist / radius);
            break;
        }
        case FORCE_FIELD_WIND:
            if (in_box)
                return dir * strength;
            break;
        case FORCE_FIELD_KILL:
            if (in_box)
                killed = true;
            break;
    }
    return float3(0.0f, 0.0f, 0.0f);
}

#endif

#endif  // LUMI_PARTICLE_FIELDS_H
