#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

#include "input/action_frame.hpp"
#include "sim/world.hpp"

namespace lumi {

// What every system is given for one fixed step, besides the world.
struct step_context {
    const input::action_frame& actions;
    float                      delta_seconds;
};

// Every system has this signature, so the schedule can be a plain table and
// a new system is one line in it (see docs/recipes.md).
using system_fn = void (*)(world& w, const step_context& step);

struct system_entry {
    const char* name;
    system_fn   run;
};

// Upper bound on the schedule's length; raise it when the table outgrows it.
inline constexpr size_t MAX_SIM_SYSTEMS = 32;

// Wall-clock time spent in each system, accumulated across steps, indexed
// like sim_schedule(). Only filled when passed to simulate(), so a normal run
// pays nothing for it.
struct sim_timings {
    std::array<double, MAX_SIM_SYSTEMS> seconds{};
    uint64_t                            steps = 0;
};

// The systems one step runs, in order. The table itself lives in
// sim/schedule.cpp and reads top to bottom: when something happens in the
// wrong order, that file is the one place to look.
[[nodiscard]] std::span<const system_entry> sim_schedule();

// Runs exactly one fixed simulation step: every system in sim_schedule(), then
// the deferred entity destruction queued during it (see queue_destroy).
// Systems never create or destroy the entities a view is iterating; anything
// structural goes through the queue and happens here, once, at the end.
void simulate(world& w, const input::action_frame& actions, float delta_seconds,
              sim_timings* timings = nullptr);

}  // namespace lumi
