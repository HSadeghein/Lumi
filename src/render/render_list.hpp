#pragma once

#include <vector>

#include "core/handles.hpp"
#include "core/light_type.hpp"
#include "core/math.hpp"
#include "core/particle_effect.hpp"
#include "core/smoke_impulse.hpp"
#include "core/surface_material.hpp"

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
    float3           min{};
    float3           size{1.0f, 1.0f, 1.0f};
    float4           color{1.0f, 1.0f, 1.0f, 1.0f};
    surface_material material = surface_material::lit;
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
    mesh_handle mesh{};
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
    texture_handle texture{};
    float3         min{};
    float3         size{1.0f, 1.0f, 1.0f};
    float2         quad_size{1.0f, 1.0f};
    float4         uv_rect{0.0f, 0.0f, 1.0f, 1.0f};
    float4         tint{1.0f, 1.0f, 1.0f, 1.0f};
    float4         fallback_color{1.0f, 1.0f, 1.0f, 1.0f};
};

// One light, in world units. Every type shares this struct and reads only the
// fields it needs (see core/light_type.hpp); the renderer packs it into the
// GPU's light buffer as is.
struct light_draw {
    light_type type = light_type::point;
    float3     position{};
    // Direction the light travels, for types that have one. Unused by point
    // lights.
    float3 direction{0.0f, -1.0f, 0.0f};
    // sRGB colour as picked (see shared/color_space.h), scaled by intensity.
    float3 color{1.0f, 1.0f, 1.0f};
    float  intensity = 1.0f;
    // Distance at which the light has faded to zero.
    float range = 300.0f;
};

// A run of particles to spawn: `count` of `effect` from one emitter over one
// simulation step, during which the emitter moved from position_from to
// position_to. The GPU spreads the particles along that path and through the
// step's time, so a fast emitter leaves a trail rather than clumps.
struct particle_spawn_draw {
    particle_effect_handle effect{};
    float3                 position_from{};
    float3                 position_to{};
    // The emitter's own velocity, for effects that inherit it.
    float3   velocity{};
    uint32_t count = 0;
    // The emitter's seed and the spawn serial of the first particle: with
    // them every particle's random numbers repeat exactly on every run.
    uint32_t seed   = 0;
    uint32_t serial = 0;
    // Length of the step, and seconds from its end to the end of the frame.
    float step_seconds         = 0.0f;
    float seconds_to_frame_end = 0.0f;
};

// A force field acting on particles this frame (see the particle_force_field
// component). Attractors and vortices act around `centre` within `radius`;
// wind and kill fields fill the box.
struct force_field_draw {
    force_field_type type = force_field_type::attractor;
    float3           centre{};
    float            radius = 100.0f;
    // Wind direction or vortex axis, normalised.
    float3 direction{0.0f, 1.0f, 0.0f};
    float  strength = 100.0f;
    float3 box_min{};
    float3 box_max{};
    // 0..31: effects whose force_field_mask has this bit feel it.
    uint32_t layer = 0;
};

// A box the volumetric smoke cannot enter (docs/volumetric_smoke.md,
// section 9): a solid collider, or a mover, whose cells also push the fluid
// with `velocity`. `carve_padding` > 0 also cuts the box, grown by that
// much, out of the smoke as drawn, for a crisp silhouette; `reveal` extends
// that cut to the camera.
struct smoke_obstacle_draw {
    float3 min{};
    float3 max{};
    float3 velocity{};
    bool   blocks        = true;
    float  carve_padding = 0.0f;
    bool   reveal        = false;
};

// A one-off disturbance of the smoke this frame; see core/smoke_impulse.hpp.
struct smoke_impulse_draw {
    smoke_impulse_type type = smoke_impulse_type::blast;
    // The blast's centre, or the shot's start and end.
    float3 from{};
    float3 to{};
    float  radius = 60.0f;
    // Push, units per second at the centre.
    float strength = 600.0f;
    // Share of the density cleared at the centre, 0..1.
    float clear = 1.0f;
};

// A tunnel cut through the smoke as drawn: a capsule from `from` to `to`.
struct smoke_carve_draw {
    float3 from{};
    float3 to{};
    float  radius = 8.0f;
};

// Scene-wide lighting that belongs to no single light.
struct light_environment {
    // Hemisphere ambient: light from straight above and from straight below,
    // blended by each surface's normal. Keeps faces the lights miss readable.
    float3 ambient_sky{0.72f, 0.74f, 0.8f};
    float3 ambient_ground{0.26f, 0.24f, 0.22f};

    // The sun: a directional light, the only one that casts shadows.
    // `sun_direction` is normalised and points the way the light travels,
    // from the sun down into the scene. Intensity 0 turns it off.
    float3 sun_direction{0.0f, -1.0f, 0.0f};
    float3 sun_color{1.0f, 1.0f, 1.0f};
    float  sun_intensity    = 0.0f;
    bool   sun_casts_shadow = true;

    // The sky drawn behind everything: see sky_colors in sim/world.hpp.
    float3 sky_zenith{0.24f, 0.36f, 0.62f};
    float3 sky_horizon{0.86f, 0.70f, 0.56f};
    float3 sky_ground{0.16f, 0.15f, 0.16f};
};

// Every colour in a render list is sRGB as authored - what a colour picker
// shows. The renderer linearizes them when it packs GPU data; see
// shared/color_space.h for the whole colour pipeline.
//
// Everything one frame needs to draw. Built from the world by
// extract_render_list and consumed by renderer::draw. This is the only
// type the two sides share — the renderer never includes the simulation, and
// the extraction step never touches a pipeline.
struct render_list {
    std::vector<box_draw>    boxes;
    std::vector<mesh_draw>   meshes;
    std::vector<sprite_draw> sprites;
    std::vector<light_draw>  lights;
    light_environment        environment{};
    camera_focus             focus{};

    // Particles to spawn this frame and the fields that push them. Particles
    // live on the GPU; this is all the renderer is told about them.
    std::vector<particle_spawn_draw> particle_spawns;
    std::vector<force_field_draw>    force_fields;
    // Simulated seconds this frame - the GPU particles advance by exactly
    // this, so they pause with the game and replay exactly - and the
    // simulation clock, for scrolling noise.
    float particle_seconds = 0.0f;
    float particle_time    = 0.0f;

    // What the volumetric smoke reacts to this frame: solids and movers,
    // blasts and shots, and the open shot tunnels.
    std::vector<smoke_obstacle_draw> smoke_obstacles;
    std::vector<smoke_impulse_draw>  smoke_impulses;
    std::vector<smoke_carve_draw>    smoke_carves;

    void clear()
    {
        boxes.clear();
        meshes.clear();
        sprites.clear();
        lights.clear();
        environment = {};
        focus       = {};
        particle_spawns.clear();
        force_fields.clear();
        particle_seconds = 0.0f;
        particle_time    = 0.0f;
        smoke_obstacles.clear();
        smoke_impulses.clear();
        smoke_carves.clear();
    }
};

}  // namespace lumi
