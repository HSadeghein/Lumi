#pragma once

#include <vector>

#include "core/handles.hpp"
#include "core/math.hpp"

namespace lumi {

// Where the camera should look this frame, in world units and in pure data.
// The renderer frames the scene from this without ever seeing the simulation:
// the extraction step fills it in from whatever is in the world, and the
// renderer just consumes it.
struct camera_focus {
    // Point the camera centres on, normally the player's centre.
    float3 target{};
    // Horizontal extent of the playfield. The camera keeps the view inside
    // this span instead of following the player off the edge of the level.
    float pan_min_x = 0.0f;
    float pan_max_x = 0.0f;
};

// One procedural box, in world units: `min` is the corner with the smallest
// coordinates and `size` is the full extent. Colour is per-draw so an entity
// can be tinted without a texture.
struct box_draw {
    float3 min{};
    float3 size{1.0f, 1.0f, 1.0f};
    float4 color{1.0f, 1.0f, 1.0f, 1.0f};
};

// One uploaded mesh, fitted into a world-space box the same way a box_draw is
// placed. The renderer scales the mesh by its own bounds, so art authored at
// any size lands exactly where the gameplay data says it is.
//
// `fallback_color` is what the renderer draws instead — a box_draw over the
// same min/size — whenever it cannot draw the mesh: the upload failed, or the
// frame has no room left for all of its primitives. An entity with a mesh
// therefore never silently vanishes.
struct mesh_draw {
    mesh_handle mesh = INVALID_HANDLE;
    float3      min{};
    float3      size{1.0f, 1.0f, 1.0f};
    float4      fallback_color{1.0f, 1.0f, 1.0f, 1.0f};
};

// One frame of a sprite sheet, drawn as a camera-facing quad standing on the
// bottom-centre of the min/size box. The box is the entity's gameplay extent;
// the quad is sized independently by `quad_size`, since art rarely fills its
// collision box exactly.
//
// `uv_rect` picks the frame out of the texture (xy = top-left, zw =
// bottom-right, in 0..1); a mirrored frame simply has its x and z swapped.
// `fallback_color` works as it does for mesh_draw: if the texture cannot be
// uploaded, or the frame has no room left for another sprite, the renderer
// draws a box over min/size in that colour instead.
struct sprite_draw {
    texture_handle texture = INVALID_HANDLE;
    float3         min{};
    float3         size{1.0f, 1.0f, 1.0f};
    float2         quad_size{1.0f, 1.0f};
    float4         uv_rect{0.0f, 0.0f, 1.0f, 1.0f};
    float4         tint{1.0f, 1.0f, 1.0f, 1.0f};
    float4         fallback_color{1.0f, 1.0f, 1.0f, 1.0f};
};

// Everything one frame needs to draw. Built from the world by
// extract_render_list and consumed by renderer_draw_game. This is the only
// type the two sides share — the renderer never includes the simulation, and
// the extraction step never touches a pipeline.
struct render_list {
    std::vector<box_draw>    boxes;
    std::vector<mesh_draw>   meshes;
    std::vector<sprite_draw> sprites;
    camera_focus             focus{};

    void clear()
    {
        boxes.clear();
        meshes.clear();
        sprites.clear();
        focus = {};
    }
};

}  // namespace lumi
