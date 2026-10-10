#pragma once

#include "sim/schedule.hpp"
#include "sim/world.hpp"

namespace lumi {

// Every system: a free function over the world, run once per fixed step in
// the order sim/schedule.cpp lists them. Each comment says what the system
// reads and writes, which is what decides where it goes in that order.

// Copies each transform's position into its previous_transform, so the
// render pass can interpolate between the last two steps when the display
// rate is not the simulation rate. Runs first, to capture pre-step state.
void snapshot_previous_system(world& w, const step_context& step);

// Turns held/pressed input into velocity for the player. Reads `kinematic`
// (grounded) and writes `velocity`.
void player_control_system(world& w, const step_context& step);

// Applies gravity to every entity that can move.
void gravity_system(world& w, const step_context& step);

// Advances positions by velocity.
void integrate_system(world& w, const step_context& step);

// Keeps moving entities inside the playfield and resolves them against static
// solid colliders (solid, no velocity), updating `kinematic::grounded` along
// the way. Gathers the obstacles into world::solid_scratch, which is reused
// across steps so this does not allocate every step.
void collision_system(world& w, const step_context& step);

// Chooses each animated player's clip from its movement - idle or running on
// the ground, rising/apex/falling in the air - and faces its sprite the way it
// is moving. Runs after collision, which is what settles `grounded`.
void player_animation_system(world& w, const step_context& step);

// Advances every sprite_animation and writes the frame it lands on into the
// entity's sprite.
void sprite_animation_system(world& w, const step_context& step);

// Ages the open shot tunnels through the volumetric smoke
// (world::smoke_carves) and closes the ones whose lifetime is up, keeping
// the rest in the order they opened.
void smoke_carve_system(world& w, const step_context& step);

// Advances every enabled particle_emitter through its effect's emission
// (world::particle_emissions) and queues the step's spawns into
// world::particle_spawns, from the emitter's position at the step's start
// (previous_transform) to its end. Also advances the particle clock. Runs
// after collision, once positions are final for the step.
void particle_emitter_system(world& w, const step_context& step);

}  // namespace lumi
