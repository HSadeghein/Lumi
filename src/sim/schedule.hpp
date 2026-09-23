#pragma once

#include "input/input.hpp"
#include "sim/world.hpp"

namespace lumi {

// Runs exactly one fixed simulation step. The schedule is a literal ordered
// list of system calls, readable top to bottom — when something happens in the
// wrong order, this is 20 lines to read instead of a call graph to chase.
//
// Structural changes (creating or destroying entities) belong in a step, not
// in the middle of rendering; EnTT's views stay valid for the duration of each
// system because nothing here adds or removes components mid-iteration.
void simulate(world& w, const input_state& input, float delta_seconds);

}  // namespace lumi
