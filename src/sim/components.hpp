#pragma once

#include <cstdint>

#include "core/handles.hpp"
#include "core/math.hpp"

namespace lumi {

// The simulation's vocabulary. Plain data, no behaviour: a system is a free
// function that reads and writes these, and an entity's behaviour is simply
// which of them it happens to have. A new kind of object is a new combination
// of components (plus, sometimes, one new component), not a new class.

// World-space placement. `position` is the min corner of the entity's box,
// matching how the renderer places a box_draw, and `size` is its full extent.
struct transform {
    float3 position{};
    float3 size{1.0f, 1.0f, 1.0f};
};

// Position one step ago. Written at the top of every simulation step so the
// extraction pass can interpolate between it and `transform` by the frame's
// leftover time. Never read by gameplay.
struct previous_transform {
    float3 position{};
};

// Units per second, in world space.
struct velocity {
    float3 linear{};
};

// Marks an entity as something that can be collided with. `solid` entities
// block movement; a non-solid one is a trigger waiting for a reaction system.
struct collider {
    bool solid = true;
};

// Vertical state maintained by the collision system and read by player
// control.
struct kinematic {
    bool grounded = false;
};

// Marks the player-controlled entity, and is what the camera focus and the
// extraction pass look for.
struct player_tag {};

// Tunables for the player-controlled entity. Kept per-entity so a second
// player — or an NPC reusing the same control system — is just another spawn
// with different numbers.
struct player_movement {
    float move_speed = 260.0f;
    float jump_speed = 520.0f;
    float gravity    = 1400.0f;
};

// Draws the entity as a procedural box in this colour.
struct box_sprite {
    float4 color{1.0f, 1.0f, 1.0f, 1.0f};
};

// Draws the entity as an uploaded mesh fitted into its transform box. Takes
// precedence over box_sprite when both are present; the box_sprite's colour is
// then what the renderer falls back to if it cannot draw the mesh.
struct mesh_sprite {
    mesh_handle mesh = INVALID_HANDLE;
};

// Draws the entity as one frame of a sprite sheet: a camera-facing quad
// standing on the bottom-centre of its transform box. Takes precedence over
// mesh_sprite and box_sprite; the box_sprite's colour is the fallback, as it
// is for a mesh. The sheet is a grid of equally sized frames, and
// `column`/`row` pick one - sprite_animation_system rewrites them every step
// when the entity is animated.
struct sprite {
    texture_handle texture = INVALID_HANDLE;
    // One frame's size as a fraction of the sheet: frame width / sheet width,
    // frame height / sheet height.
    float2 frame_uv_size{1.0f, 1.0f};
    // Quad size in world units, independent of the transform box.
    float2   size{1.0f, 1.0f};
    uint32_t column = 0;
    uint32_t row    = 0;
    // Mirrors the frame horizontally. Sheets are authored facing right.
    bool   flip_x = false;
    float4 tint{1.0f, 1.0f, 1.0f, 1.0f};
};

// One animation on a sprite sheet: `frame_count` frames laid out left to right
// in `row`, starting at `first_column`. A single-frame clip is a held pose.
struct sprite_clip {
    uint32_t row          = 0;
    uint32_t first_column = 0;
    uint32_t frame_count  = 1;
    float    fps          = 10.0f;
    // A clip that does not loop holds its last frame.
    bool loop = true;
};

// Plays `clip` on the entity's sprite. `time` is seconds since the clip
// started; changing the clip is the caller's job, and should reset it.
struct sprite_animation {
    sprite_clip clip{};
    float       time = 0.0f;
};

// The clips player_animation_system picks between from the entity's movement.
// The airborne poses are separate clips rather than one jump animation played
// over time, because a jump's length depends on where it lands: the pose
// follows vertical speed instead.
struct player_animation_set {
    sprite_clip idle{};
    sprite_clip run{};
    sprite_clip rise{};
    sprite_clip apex{};
    sprite_clip fall{};
    // Vertical speed, in units per second, below which an airborne player
    // shows the apex pose instead of rising or falling.
    float apex_speed = 150.0f;
};

}  // namespace lumi
