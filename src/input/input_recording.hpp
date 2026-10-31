#pragma once

#include <span>
#include <string>
#include <vector>

#include "input/action_frame.hpp"

namespace lumi::input {

// A recording is the action_frame the simulation saw on each fixed step, in
// order. Because the simulation is deterministic given its input, replaying
// one reproduces the run exactly (TestSDL --record / --replay).
//
// File layout, little-endian, no padding:
//   "LUMIACTN"            8-byte tag
//   uint32 version
//   uint32 action_count, axis_count
//   names                 action_count + axis_count NUL-terminated strings
//   uint32 step_count
//   frames                step_count x (uint32 held, pressed, released,
//                                       int16 axes[axis_count])
// The loader maps the file's bits and axes to the current enums by name:
// unknown names are dropped with a warning, missing ones stay zero. So adding
// an action needs no version bump and breaks no recording.
// scripts/make_input_recording.py writes the same layout.

[[nodiscard]] bool save_input_recording(const std::string&            path,
                                        std::span<const action_frame> steps);

// Replaces `steps` with the file's contents. Returns false, leaving `steps`
// empty, if the file is missing, truncated or not a recording.
[[nodiscard]] bool load_input_recording(const std::string&         path,
                                        std::vector<action_frame>& steps);

// The same, from bytes already in memory (what the loader and tests use).
[[nodiscard]] bool parse_input_recording(std::span<const char>      bytes,
                                         std::vector<action_frame>& steps);

}  // namespace lumi::input
