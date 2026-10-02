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
void extract_render_list(const entt::registry& registry,
                         const world_bounds&   bounds,
                         const ambient_light& ambient, float alpha,
                         render_list& out);

// Rewrites just the lights and ambient in `out` (extract_render_list already
// does this; call it again to pick up light edits made after extraction).
void extract_lighting(const entt::registry& registry,
                      const ambient_light& ambient, float alpha,
                      render_list& out);

// Where `l` shines from, given its entity's transform: the centre of the
// transform box plus the light's offset. Uses the transform as is, with no
// interpolation, which is what an editor placing the light wants.
float3 light_world_position(const transform& t, const light& l);

}  // namespace lumi
