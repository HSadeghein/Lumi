#ifndef LUMI_CAMERA_CONSTANTS_H
#define LUMI_CAMERA_CONSTANTS_H

#include "shader_shared.h"

// Everything a shader needs to know about the camera for one frame. Filled on
// the CPU by camera_gpu_constants() and pushed to vertex uniform slot 0 once
// per frame, so every pipeline reads the same view from the same binding.
struct camera_constants {
    float4x4 view;
    float4x4 projection;
    float4x4 view_projection;
    // World-space eye position; w is padding.
    float4   eye_position;
    // World-space point the camera is aimed at; w is padding.
    float4   target_position;
    // xy = viewport size in pixels, zw = 1 / size.
    float4   viewport;
    // x = near plane, y = far plane, z = far - near, w = padding.
    float4   depth_range;
};

#endif  // LUMI_CAMERA_CONSTANTS_H
