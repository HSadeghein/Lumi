#pragma once

#include <vector>

#include <entt/entity/registry.hpp>

#include "input/input.hpp"
#include "sim/world.hpp"

namespace lumi {

// Turns held/pressed input into velocity for the player. Reads `kinematic`
// (grounded) and writes `velocity`.
void player_control_system(entt::registry& registry, const input_state& input);

// Applies gravity to every entity that can move.
void gravity_system(entt::registry& registry, float delta_seconds);

// Advances positions by velocity.
void integrate_system(entt::registry& registry, float delta_seconds);

// Keeps moving entities inside the playfield and resolves them against static
// solid colliders (solid, no velocity), updating `kinematic::grounded` along
// the way. `solids` is scratch space owned by the caller and reused across
// steps so gathering the obstacles does not allocate every step.
void collision_system(entt::registry& registry, const world_bounds& bounds,
                      std::vector<transform>& solids);

// Chooses each animated player's clip from its movement - idle or running on
// the ground, rising/apex/falling in the air - and faces its sprite the way it
// is moving. Runs after collision, which is what settles `grounded`.
void player_animation_system(entt::registry& registry);

// Advances every sprite_animation and writes the frame it lands on into the
// entity's sprite.
void sprite_animation_system(entt::registry& registry, float delta_seconds);

}  // namespace lumi
