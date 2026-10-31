#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <string_view>

#include "input/action.hpp"
#include "input/input_source.hpp"

namespace lumi::input {

// Which control drives which action, in which context: data, loaded from
// assets/input/default.bindings plus an optional user override at startup
// (docs/input.md section 5). Fixed capacity and iterated linearly by
// input_resolve_frame, so the hot path never allocates.

enum class binding_kind : uint8_t { button, axis };

struct binding {
    input_source  source;
    input_context context = input_context::gameplay;
    binding_kind  kind    = binding_kind::button;
    // game_action / game_axis index in [gameplay], app_action / app_axis in
    // [app] and [free_camera].
    uint8_t target = 0;
    // Required Ctrl/Alt/Gui (MOD_* bits), matched exactly on keyboard
    // sources, so Ctrl+S saves without walking the player. Shift is ignored
    // unless asked for here, because Shift is itself a bindable control.
    uint8_t modifiers = 0;
    // Axis: what a held button adds (-1 for A, +1 for D), or the analog gain.
    // Its sign also picks the direction an analog source presses a button.
    float scale     = 1.0f;
    float dead_zone = 0.0f;
    // Analog source on a button action: pressed past press_at, released below
    // release_at, so a value hovering at the threshold does not chatter.
    float press_at   = 0.5f;
    float release_at = 0.35f;

    bool operator==(const binding&) const = default;
};

inline constexpr uint32_t MAX_BINDINGS = 128;

// Kept sorted by context (parse_bindings and apply_binding_overrides call
// sort_bindings_by_context), so the resolver walks each context's range once
// instead of scanning every binding per context.
struct binding_set {
    std::array<binding, MAX_BINDINGS> bindings{};
    uint32_t                          count = 0;
    // bindings[context_begin[c], context_begin[c + 1]) belong to context c.
    std::array<uint16_t, INPUT_CONTEXT_COUNT + 1> context_begin{};
};

// Stable-sorts `set` by context and fills context_begin. Load time only:
// the resolver's per-binding state (analog_latched) is indexed by position.
void sort_bindings_by_context(binding_set& set);

// Load time only. Appends the bindings `text` declares to `out`. Bad lines
// are logged to stderr and skipped; returns false if there were any.
//
//   [gameplay]
//   move_x = -key:A, +key:D, pad:leftx dead_zone=0.2
//   jump   = key:W, pad:south
//   save   = key:S ctrl          (options: ctrl alt shift gui, dead_zone=,
//                                 press_at=, release_at=; *0.5 scales)
[[nodiscard]] bool parse_bindings(std::string_view text, binding_set& out);

// The text parse_bindings reads back into the same set, grouped by context
// and action.
[[nodiscard]] std::string serialize_bindings(const binding_set& set);

// A user override: every action `overrides` binds in a context replaces all
// of that action's bindings in `base` for that context.
void apply_binding_overrides(binding_set& base, const binding_set& overrides);

// Reads and parses a bindings file into `out`. False if it cannot be read or
// has bad lines (the good ones are still added).
[[nodiscard]] bool load_bindings_file(const std::string& path,
                                      binding_set&       out);

}  // namespace lumi::input
