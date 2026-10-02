#pragma once

#include <span>
#include <string>
#include <vector>

#include "input/input.hpp"

namespace lumi {

// A recording is the input_state the simulation saw on each fixed step, in
// order. Because the simulation is deterministic given its input, replaying
// one reproduces the run exactly (TestSDL --record / --replay).
//
// File layout: the 8-byte tag "LUMIINPT", then version, sizeof(input_state)
// and step count as uint32, then the raw input_state array. A recording made
// before input_state changed shape is refused rather than misread.

[[nodiscard]] bool save_input_recording(const std::string&           path,
                                        std::span<const input_state> steps);

// Replaces `steps` with the file's contents. Returns false, leaving `steps`
// empty, if the file is missing, truncated or from another input_state.
[[nodiscard]] bool load_input_recording(const std::string&        path,
                                        std::vector<input_state>& steps);

}  // namespace lumi
