#ifndef LUMI_OBJECT_CONSTANTS_H
#define LUMI_OBJECT_CONSTANTS_H

#include "shader_shared.h"

// Per-draw constants, one entry per indirect draw in the object storage buffer,
// read by the vertex shader at index DrawID. Kept separate from
// camera_constants so the camera can be pushed once per frame while this
// changes per primitive.
struct object_constants {
    float4x4 model;
    // xyz scales normals back after the model matrix' non-uniform scale (the
    // model only scales and translates, so the inverse transpose reduces to
    // dividing each axis by its scale). w: unused.
    float4 normal_scale;
    float4 base_color;
    // xyz = emitted radiance, linear and unbounded (the G-buffer stores it as
    // half floats). w: unused.
    float4 emissive;
    // World-space box the draw was fitted into (see fit_bounds_to_box). The
    // pixel-art material draws its edge rims along it. w: unused.
    float4 bounds_min;
    float4 bounds_max;
    // One of the MATERIAL_ID_* values in material_ids.h.
    uint material_id;
    uint pad0;
    uint pad1;
    uint pad2;
};

#endif  // LUMI_OBJECT_CONSTANTS_H
