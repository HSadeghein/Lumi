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
                         const world_bounds& bounds, float alpha,
                         render_list& out);

}  // namespace lumi
