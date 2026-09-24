#include "sim/schedule.hpp"

#include "sim/systems.hpp"

namespace lumi {

namespace {

// Records the position each entity had before this step, so the render pass
// can interpolate between the last two steps when the display rate is not the
// simulation rate. Runs first so it captures the pre-step state.
void snapshot_previous_transforms(entt::registry& registry)
{
    auto view = registry.view<transform, previous_transform>();
    for (auto [entity, t, previous] : view.each())
        previous.position = t.position;
}

}  // namespace

void simulate(world& w, const input_state& input, float delta_seconds)
{
    snapshot_previous_transforms(w.registry);

    player_control_system(w.registry, input);
    gravity_system(w.registry, delta_seconds);
    integrate_system(w.registry, delta_seconds);
    collision_system(w.registry, w.bounds, w.solid_scratch);
    player_animation_system(w.registry);
    sprite_animation_system(w.registry, delta_seconds);
}

}  // namespace lumi
