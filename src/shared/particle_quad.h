#ifndef LUMI_PARTICLE_QUAD_H
#define LUMI_PARTICLE_QUAD_H

// HLSL only: what the particle draw shaders share - expanding a particle into
// its quad for each orientation, and the image drawn on it (procedural shape
// or flipbook texture). Used by particles/draw.hlsl (both fragment stages) and
// shadow/particle.hlsl.
#ifndef __cplusplus

#include "camera_constants.h"
#include "particle_constants.h"

// Two triangles over the unit quad centred on the particle.
static const float2 PARTICLE_CORNERS[6] = {
    float2(-0.5f, -0.5f), float2(0.5f, -0.5f), float2(0.5f, 0.5f),
    float2(-0.5f, -0.5f), float2(0.5f, 0.5f),  float2(-0.5f, 0.5f),
};

float2 particle_rotate(float2 v, float angle)
{
    float s = sin(angle);
    float c = cos(angle);
    return float2(v.x * c - v.y * s, v.x * s + v.y * c);
}

// Texture coordinate of a corner: u right, v down, over the whole quad.
float2 particle_corner_uv(float2 corner)
{
    return float2(corner.x + 0.5f, 0.5f - corner.y);
}

// Snaps a particle to the art-pixel grid: its centre onto a cell, its size
// to whole cells, so it lands on the same grid as the scenery.
void particle_pixel_snap(inout float3 position, inout float2 size, float3 cell)
{
    position = (floor(position / cell) + 0.5f) * cell;
    size     = max(round(size / cell.x), 1.0f) * cell.x;
}

// The clip-space position of `corner` of particle r, oriented as its effect
// says, seen by the camera. `size` is the quad size (after any snapping).
float4 particle_corner_clip(gpu_particle_render r, gpu_effect_params e,
                            float3 position, float2 size, float2 corner,
                            camera_constants cam)
{
    float  rotation = r.position_rotation.w;
    float2 local    = particle_rotate(corner * size, rotation);

    switch (e.kind.z) {
        case PARTICLE_ORIENT_LANE_FLAT: {
            float3 world = position + float3(local, 0.0f);
            return mul(cam.view_projection, float4(world, 1.0f));
        }
        case PARTICLE_ORIENT_FIXED_AXIS: {
            float3 n     = normalize(e.orient_axis.xyz);
            float3 up    = abs(n.y) < 0.99f ? float3(0.0f, 1.0f, 0.0f)
                                            : float3(1.0f, 0.0f, 0.0f);
            float3 t     = normalize(cross(up, n));
            float3 b     = cross(n, t);
            float3 world = position + t * local.x + b * local.y;
            return mul(cam.view_projection, float4(world, 1.0f));
        }
        default:
            break;
    }

    // Camera-facing: built in view space, like geometry/sprite.hlsl, with y rescaled
    // so a world unit covers as many pixels up as across under the tilted
    // orthographic camera.
    float  pixels_x   = abs(cam.projection[0][0]) * cam.viewport.x;
    float  pixels_y   = abs(cam.projection[1][1]) * cam.viewport.y;
    float2 axis_scale = float2(1.0f, pixels_x / pixels_y);

    float4 view = mul(cam.view, float4(position, 1.0f));
    if (e.kind.z == PARTICLE_ORIENT_VELOCITY_STRETCH) {
        float2 v     = mul(cam.view, float4(r.velocity_effect.xyz, 0.0f)).xy;
        float  speed = length(v);
        if (speed > 1e-3f) {
            float2 along   = v / speed;
            float2 across  = float2(-along.y, along.x);
            float  length_ = size.y + speed * e.look.x;
            local = across * (corner.x * size.x) + along * (corner.y * length_);
        }
    }
    view.xy += local * axis_scale;
    return mul(cam.projection, view);
}

// Coverage of a procedural sprite shape at uv (0..1 over the quad).
float particle_sprite_alpha(uint shape, float2 uv)
{
    float2 p = uv * 2.0f - 1.0f;
    float  d = length(p);
    switch (shape) {
        case PARTICLE_SPRITE_CIRCLE:
            return d <= 1.0f ? 1.0f : 0.0f;
        case PARTICLE_SPRITE_SQUARE:
            return 1.0f;
        case PARTICLE_SPRITE_RING:
            return d <= 1.0f && d >= 0.7f ? 1.0f : 0.0f;
        case PARTICLE_SPRITE_SPARK: {
            // Long axis is v: full brightness along the centre line, fading
            // to the ends.
            float across = saturate(1.0f - abs(p.x));
            float along  = saturate(1.0f - abs(p.y));
            return across * across * along;
        }
        default: {  // PARTICLE_SPRITE_SOFT_CIRCLE
            float a = saturate(1.0f - d);
            return a * a;
        }
    }
}

// Where flipbook frame `frame` of an effect's texture puts uv, in the
// particle atlas.
float2 particle_atlas_uv(float4 rect, uint4 sprite, float frame, float2 uv)
{
    uint   columns = max(sprite.y, 1u);
    uint   rows    = max(sprite.z, 1u);
    uint   index   = uint(frame) % max(sprite.w, 1u);
    float2 cell    = float2(float(index % columns), float(index / columns));
    float2 local   = (cell + uv) / float2(float(columns), float(rows));
    return lerp(rect.xy, rect.zw, local);
}

#endif

#endif  // LUMI_PARTICLE_QUAD_H
