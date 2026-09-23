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

}  // namespace lumi
