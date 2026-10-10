#pragma once

#include <entt/entity/registry.hpp>

#include "render/render_list.hpp"
#include "sim/world.hpp"

namespace lumi {

// Builds this frame's render_list from the world, with no GPU work. This is
// the only place the simulation and the renderer meet: it reads the world and
// writes pure draw data, never the other way round.
//
// `alpha` is the fraction of a simulation step the frame sits at (0..1). It is
// used to interpolate positions between the state before the last step and the
// state after it, which is what keeps motion smooth when the display rate is
// not a multiple of the fixed simulation rate.
void extract_render_list(const entt::registry&    registry,
                         const world_bounds&      bounds,
                         const world_environment& environment, float alpha,
                         render_list& out);

// Rewrites just the lights and the environment (ambient, sun, sky) in `out`
// (extract_render_list already does this; call it again to pick up light
// edits made after extraction).
void extract_lighting(const entt::registry&    registry,
                      const world_environment& environment, float alpha,
                      render_list& out);

// Appends this frame's particle work to `out`: the spawn batches queued in
// `w` (see particle_emitter_system), the force fields, the simulated time,
// and each emitter's own light where its effect has one. Call after
// extract_lighting, which clears the lights, and before clear_particle_spawns.
void extract_particles(const world& w, float alpha, render_list& out);

// Appends what the volumetric smoke reacts to this frame to `out`
// (docs/volumetric_smoke.md, section 9): every solid collider and every
// entity with smoke_interaction as an obstacle, moving ones with their
// velocity; this frame's impulses; the open shot tunnels, shrinking as they
// close. Call before clear_smoke_impulses.
void extract_smoke(const world& w, float alpha, render_list& out);

// The way `sun`'s light travels, normalised: from the sun down into the
// scene, so a sun at elevation 90 gives (0, -1, 0).
float3 sun_direction(const sun_light& sun);

// Where `l` shines from, given its entity's transform: the centre of the
// transform box plus the light's offset. Uses the transform as is, with no
// interpolation, which is what an editor placing the light wants.
float3 light_world_position(const transform& t, const light& l);

}  // namespace lumi
