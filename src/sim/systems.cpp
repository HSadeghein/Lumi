#include "sim/systems.hpp"

#include <algorithm>
#include <cmath>

namespace lumi {

namespace {

// Pushes `t` out of `solid` along the axis of least penetration and cancels
// the velocity component pointing into the surface, so a mover slides along a
// wall instead of sticking to it. Landing on top sets `grounded`.
void resolve_against(transform& t, velocity& v, kinematic* k,
                     const transform& solid)
{
    const float3 a_min = t.position;
    const float3 a_max = t.position + t.size;
    const float3 b_min = solid.position;
    const float3 b_max = solid.position + solid.size;

    const bool overlap_x = a_min.x < b_max.x && a_max.x > b_min.x;
    const bool overlap_y = a_min.y < b_max.y && a_max.y > b_min.y;
    const bool overlap_z = a_min.z < b_max.z && a_max.z > b_min.z;
    if (!overlap_x || !overlap_y || !overlap_z)
        return;

    // How far the mover would have to travel along each axis to leave the
    // solid, in both directions. The smallest of them is the axis it actually
    // came in through.
    const float push_left  = a_max.x - b_min.x;
    const float push_right = b_max.x - a_min.x;
    const float push_down  = a_max.y - b_min.y;
    const float push_up    = b_max.y - a_min.y;
    const float push_front = a_max.z - b_min.z;
    const float push_back  = b_max.z - a_min.z;

    const float min_x = std::min(push_left, push_right);
    const float min_y = std::min(push_down, push_up);
    const float min_z = std::min(push_front, push_back);

    if (min_y <= min_x && min_y <= min_z) {
        if (push_up < push_down) {  // came from above: stands on the solid
            t.position.y += push_up;
            v.linear.y = std::max(v.linear.y, 0.0f);
            if (k)
                k->grounded = true;
        } else {  // hit its underside
            t.position.y -= push_down;
            v.linear.y = std::min(v.linear.y, 0.0f);
        }
    } else if (min_x <= min_z) {
        if (push_left < push_right) {
            t.position.x -= push_left;
            v.linear.x = std::min(v.linear.x, 0.0f);
        } else {
            t.position.x += push_right;
            v.linear.x = std::max(v.linear.x, 0.0f);
        }
    } else {
        if (push_front < push_back) {
            t.position.z -= push_front;
            v.linear.z = std::min(v.linear.z, 0.0f);
        } else {
            t.position.z += push_back;
            v.linear.z = std::max(v.linear.z, 0.0f);
        }
    }
}

// Horizontal speed, in units per second, below which the player counts as
// standing still. Collision leaves tiny residual speeds when it pushes the
// player out of a wall, which should not flicker the run animation on.
constexpr float MOVING_SPEED = 1.0f;

bool same_clip(const sprite_clip& a, const sprite_clip& b)
{
    return a.row == b.row && a.first_column == b.first_column &&
           a.frame_count == b.frame_count;
}

}  // namespace

void snapshot_previous_system(world& w, const step_context& /*step*/)
{
    auto view = w.registry.view<transform, previous_transform>();
    for (auto [entity, t, previous] : view.each())
        previous.position = t.position;
}

void player_control_system(world& w, const step_context& step)
{
    const input_state& input = step.input;

    float move_axis = 0.0f;
    if (input.move_left)
        move_axis -= 1.0f;
    if (input.move_right)
        move_axis += 1.0f;

    auto view = w.registry.view<player_movement, velocity, kinematic>();
    for (auto [entity, movement, vel, state] : view.each()) {
        // Horizontal speed is set outright rather than accelerated: the test
        // game has no friction model yet, and this matches how it moved before
        // the simulation had components.
        vel.linear.x = move_axis * movement.move_speed;

        if (input.jump_pressed && state.grounded) {
            vel.linear.y   = movement.jump_speed;
            state.grounded = false;
        }
    }
}

void gravity_system(world& w, const step_context& step)
{
    auto view = w.registry.view<player_movement, velocity>();
    for (auto [entity, movement, vel] : view.each())
        vel.linear.y -= movement.gravity * step.delta_seconds;
}

void integrate_system(world& w, const step_context& step)
{
    auto view = w.registry.view<transform, velocity>();
    for (auto [entity, t, vel] : view.each())
        t.position += vel.linear * step.delta_seconds;
}

void collision_system(world& w, const step_context& /*step*/)
{
    entt::registry&         registry = w.registry;
    const world_bounds&     bounds   = w.bounds;
    std::vector<transform>& solids   = w.solid_scratch;

    // Only static solids are obstacles: anything with a velocity is a mover
    // and is excluded, so movers never resolve against each other's
    // half-updated positions and the result does not depend on iteration
    // order. Copied by value into the caller's reused array rather than held
    // as pointers into component storage, which a structural change to the
    // registry would invalidate.
    solids.clear();
    auto solid_view =
        registry.view<collider, transform>(entt::exclude<velocity>);
    for (const auto& [entity, col, t] : solid_view.each())
        if (col.solid)
            solids.push_back(t);

    auto movers = registry.view<velocity, transform>();
    for (auto [entity, vel, t] : movers.each()) {
        // Keep the entity inside the playfield. Only x is clamped: vertical
        // position is the floor's job, so a fall past the edge still falls.
        const float min_x = bounds.min_x;
        const float max_x = bounds.max_x - t.size.x;
        if (t.position.x < min_x) {
            t.position.x = min_x;
            vel.linear.x = std::max(vel.linear.x, 0.0f);
        }
        if (t.position.x > max_x) {
            t.position.x = max_x;
            vel.linear.x = std::min(vel.linear.x, 0.0f);
        }

        // Re-derived from scratch each step, then set again by whichever solid
        // the mover ends up standing on.
        kinematic* state = registry.try_get<kinematic>(entity);
        if (state)
            state->grounded = false;

        for (size_t i = 0; i < solids.size(); ++i)
            resolve_against(t, vel, state, solids[i]);
    }
}

void player_animation_system(world& w, const step_context& /*step*/)
{
    auto view = w.registry.view<const player_animation_set, sprite_animation,
                                sprite, const velocity, const kinematic>();
    for (auto [entity, set, animation, sprite, vel, state] : view.each()) {
        const sprite_clip* clip = &set.idle;
        if (!state.grounded) {
            if (vel.linear.y > set.apex_speed)
                clip = &set.rise;
            else if (vel.linear.y < -set.apex_speed)
                clip = &set.fall;
            else
                clip = &set.apex;
        } else if (std::abs(vel.linear.x) > MOVING_SPEED) {
            clip = &set.run;
        }

        if (!same_clip(animation.clip, *clip))
            animation = sprite_animation{*clip};

        // Only a deliberate move turns the sprite around, so the player keeps
        // facing the way they last walked once they stop.
        if (vel.linear.x > MOVING_SPEED)
            sprite.flip_x = false;
        else if (vel.linear.x < -MOVING_SPEED)
            sprite.flip_x = true;
    }
}

void sprite_animation_system(world& w, const step_context& step)
{
    const float delta_seconds = step.delta_seconds;
    auto        view          = w.registry.view<sprite_animation, sprite>();
    for (auto [entity, animation, sprite] : view.each()) {
        const sprite_clip& clip   = animation.clip;
        const uint32_t     frames = std::max(clip.frame_count, 1u);

        animation.time += delta_seconds;
        // A looping clip's time is wrapped so it cannot grow until float
        // precision starts dropping frames.
        const float length = static_cast<float>(frames) / clip.fps;
        if (clip.loop && clip.fps > 0.0f && animation.time >= length)
            animation.time = std::fmod(animation.time, length);

        uint32_t frame = clip.fps > 0.0f
                             ? static_cast<uint32_t>(animation.time * clip.fps)
                             : 0;
        frame = clip.loop ? frame % frames : std::min(frame, frames - 1);

        sprite.row    = clip.row;
        sprite.column = clip.first_column + frame;
    }
}

void particle_emitter_system(world& w, const step_context& step)
{
    const float    dt         = step.delta_seconds;
    const uint32_t step_index = w.particle_steps++;
    w.particle_seconds += dt;
    // Wrapped at an hour: the noise it scrolls cannot tell, and float
    // seconds stay precise to well under a millisecond.
    w.particle_time = std::fmod(w.particle_time + dt, 3600.0f);

    auto view = w.registry.view<const transform, particle_emitter>();
    for (auto [entity, t, emitter] : view.each()) {
        if (!emitter.enabled || !emitter.effect.valid() ||
            emitter.effect.index >= MAX_PARTICLE_EFFECTS)
            continue;

        const uint32_t count = advance_particle_emission(
            w.particle_emissions[emitter.effect.index], emitter.rate_scale, dt,
            emitter.clock);
        if (count == 0)
            continue;
        if (w.particle_spawn_count >= MAX_PARTICLE_SPAWN_BATCHES) {
            ++w.particle_spawn_dropped;
            continue;
        }

        const float3 centre_offset = t.size * 0.5f + emitter.offset;
        const auto*  previous = w.registry.try_get<previous_transform>(entity);
        const float3 to       = t.position + centre_offset;
        const float3 from = previous ? previous->position + centre_offset : to;

        // The entity's id keeps two emitters of one effect apart; both are
        // the same on every run, as entity ids are.
        const uint32_t seed =
            emitter.seed ^
            (static_cast<uint32_t>(entt::to_integral(entity)) * 0x9E3779B9u);
        w.particle_spawns[w.particle_spawn_count++] = {
            emitter.effect,  from,       to, count, seed,
            emitter.spawned, step_index, dt};
        emitter.spawned += count;
    }
}

void smoke_carve_system(world& w, const step_context& step)
{
    uint32_t kept = 0;
    for (uint32_t i = 0; i < w.smoke_carve_count; ++i) {
        smoke_carve carve = w.smoke_carves[i];
        carve.age += step.delta_seconds;
        if (carve.age < carve.lifetime)
            w.smoke_carves[kept++] = carve;
    }
    w.smoke_carve_count = kept;
}

}  // namespace lumi
