#pragma once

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

}  // namespace lumi
