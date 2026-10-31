#include "sim/schedule.hpp"

#include <chrono>

#include "sim/systems.hpp"

namespace lumi {

namespace {

// The frame's simulation, in order. snapshot_previous must stay first: it
// records the pre-step state the renderer interpolates from.
constexpr system_entry SIM_SCHEDULE[] = {
    {"snapshot_previous", snapshot_previous_system},
    {"player_control", player_control_system},
    {"gravity", gravity_system},
    {"integrate", integrate_system},
    {"collision", collision_system},
    {"player_animation", player_animation_system},
    {"sprite_animation", sprite_animation_system},
    {"particle_emitter", particle_emitter_system},
    {"smoke_carve", smoke_carve_system},
};

static_assert(std::size(SIM_SCHEDULE) <= MAX_SIM_SYSTEMS,
              "raise MAX_SIM_SYSTEMS in sim/schedule.hpp");

}  // namespace

std::span<const system_entry> sim_schedule()
{
    return SIM_SCHEDULE;
}

void simulate(world& w, const input::action_frame& actions, float delta_seconds,
              sim_timings* timings)
{
    const step_context step{actions, delta_seconds};

    if (!timings) {
        for (const system_entry& system : SIM_SCHEDULE)
            system.run(w, step);
    } else {
        using clock = std::chrono::steady_clock;
        for (size_t i = 0; i < std::size(SIM_SCHEDULE); ++i) {
            const auto start = clock::now();
            SIM_SCHEDULE[i].run(w, step);
            timings->seconds[i] +=
                std::chrono::duration<double>(clock::now() - start).count();
        }
        ++timings->steps;
    }

    flush_destroy_queue(w);
}

}  // namespace lumi
