#ifndef LUMI_OBJECT_CONSTANTS_H
#define LUMI_OBJECT_CONSTANTS_H

#include "shader_shared.h"

// Per-draw constants, pushed to vertex uniform slot 1. Kept separate from
// camera_constants so the camera can be pushed once per frame while this
// changes per primitive.
struct object_constants {
    float4x4 model;
    // xyz scales normals back after the model matrix' non-uniform scale (the
    // model only scales and translates, so the inverse transpose reduces to
    // dividing each axis by its scale); w is padding.
    float4   normal_scale;
    float4   base_color;
};

#endif  // LUMI_OBJECT_CONSTANTS_H
