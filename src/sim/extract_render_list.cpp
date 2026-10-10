#include "sim/extract_render_list.hpp"

#include <algorithm>
#include <cmath>

namespace lumi {

namespace {

// The position to draw an entity at this frame: between where it was before
// the last step and where it is now.
float3 interpolated_position(const transform& t, const previous_transform& p,
                             float alpha)
{
    return {std::lerp(p.position.x, t.position.x, alpha),
            std::lerp(p.position.y, t.position.y, alpha),
            std::lerp(p.position.z, t.position.z, alpha)};
}

// The frame `s` currently shows, cut out of its sheet and mirrored if it
// faces left, placed on the entity's box.
sprite_draw make_sprite_draw(const sprite& s, const float3& position,
                             const float3& size)
{
    const float u0 = static_cast<float>(s.column) * s.frame_uv_size.x;
    const float v0 = static_cast<float>(s.row) * s.frame_uv_size.y;
    const float u1 = u0 + s.frame_uv_size.x;
    const float v1 = v0 + s.frame_uv_size.y;

    sprite_draw draw;
    draw.texture   = s.texture;
    draw.min       = position;
    draw.size      = size;
    draw.quad_size = s.size;
    draw.uv_rect   = s.flip_x ? float4{u1, v0, u0, v1} : float4{u0, v0, u1, v1};
    draw.tint      = s.tint;
    return draw;
}

// Centre of a box whose min corner is `position`.
float3 box_centre(const float3& position, const float3& size)
{
    return position + size * 0.5f;
}

}  // namespace

float3 light_world_position(const transform& t, const light& l)
{
    return box_centre(t.position, t.size) + l.offset;
}

void extract_render_list(const entt::registry&    registry,
                         const world_bounds&      bounds,
                         const world_environment& environment, float alpha,
                         render_list& out)
{
    out.clear();
    extract_lighting(registry, environment, alpha, out);
    // A view on a const registry has no storage to point at for a component
    // type that was never emplaced, and iterating it is not safe, hence the
    // `if (view)` guards below.
    const auto drawables = registry.view<const transform>();
    if (drawables) {
        for (const auto& [entity, t] : drawables.each()) {
            const auto* previous = registry.try_get<previous_transform>(entity);
            const float3 position =
                previous ? interpolated_position(t, *previous, alpha)
                         : t.position;
            const auto* sprite = registry.try_get<box_sprite>(entity);

            if (const auto* image = registry.try_get<lumi::sprite>(entity);
                image && image->texture.valid()) {
                out.sprites.push_back(
                    make_sprite_draw(*image, position, t.size));
                if (sprite)
                    out.sprites.back().fallback_color = sprite->color;
                continue;
            }
            if (const auto* mesh = registry.try_get<mesh_sprite>(entity);
                mesh && mesh->mesh.valid()) {
                mesh_draw draw{mesh->mesh, position, t.size};
                if (sprite)
                    draw.fallback_color = sprite->color;
                out.meshes.push_back(draw);
                continue;
            }
            if (sprite)
                out.boxes.push_back(box_draw{position, t.size, sprite->color,
                                             sprite->material});
        }
    }

    out.focus.pan_min_x = bounds.min_x;
    out.focus.pan_max_x = bounds.max_x;

    // The camera follows the player; with none in the world it stays centred
    // on the playfield's horizontal span.
    out.focus.target = {(bounds.min_x + bounds.max_x) * 0.5f, 0.0f, 0.0f};

    // This must be the SAME interpolated position the player is drawn at, not
    // t.position. The camera's whole job is to cancel the player's world motion
    // so the sprite sits still on screen; if the camera reads the raw post-step
    // position while the sprite is drawn partway between the last two steps,
    // the two differ by (1 - alpha) of a step and that difference lands
    // directly on screen. The sprite then stops advancing smoothly and instead
    // swings by up to a whole step every frame, shaking by
    // move_speed * FIXED_DELTA_SECONDS (about 4 px at the current tuning). It
    // only appears once the camera clamp releases, because until then the
    // target is pinned and the sprite's screen position is simply the
    // interpolated x.
    const auto players = registry.view<const player_tag, const transform>();
    if (!players)
        return;
    for (const auto& [entity, t] : players.each()) {
        const auto*  previous = registry.try_get<previous_transform>(entity);
        const float3 position =
            previous ? interpolated_position(t, *previous, alpha) : t.position;
        out.focus.target = {position.x + t.size.x * 0.5f, 0.0f, 0.0f};
        break;
    }
}

void extract_particles(const world& w, float alpha, render_list& out)
{
    out.particle_seconds = w.particle_seconds;
    out.particle_time    = w.particle_time;

    // A batch spawned in step k of N has lived through the N - 1 - k steps
    // after it by the end of the frame.
    for (uint32_t i = 0; i < w.particle_spawn_count; ++i) {
        const particle_spawn_batch& batch = w.particle_spawns[i];
        particle_spawn_draw         draw;
        draw.effect        = batch.effect;
        draw.position_from = batch.from;
        draw.position_to   = batch.to;
        draw.velocity =
            batch.step_seconds > 0.0f
                ? (batch.to - batch.from) * (1.0f / batch.step_seconds)
                : float3{};
        draw.count        = batch.count;
        draw.seed         = batch.seed;
        draw.serial       = batch.serial;
        draw.step_seconds = batch.step_seconds;
        draw.seconds_to_frame_end =
            static_cast<float>(w.particle_steps - 1 - batch.step) *
            batch.step_seconds;
        out.particle_spawns.push_back(draw);
    }

    const entt::registry& registry = w.registry;
    const auto            fields =
        registry.view<const transform, const particle_force_field>();
    if (fields) {
        for (const auto& [entity, t, field] : fields.each()) {
            if (!field.enabled)
                continue;
            force_field_draw draw;
            draw.type      = field.type;
            draw.centre    = box_centre(t.position, t.size);
            draw.radius    = field.radius;
            draw.direction = field.direction.normalized();
            draw.strength  = field.strength;
            draw.box_min   = t.position;
            draw.box_max   = t.position + t.size;
            draw.layer     = field.layer;
            out.force_fields.push_back(draw);
        }
    }

    // An effect's emitter light is an ordinary light at the emitter,
    // wavering by a few incommensurate sines: smooth, never repeating
    // visibly, and the same on every run.
    const auto emitters =
        registry.view<const transform, const particle_emitter>();
    if (!emitters)
        return;
    for (const auto& [entity, t, emitter] : emitters.each()) {
        if (!emitter.enabled || !emitter.effect.valid() ||
            emitter.effect.index >= MAX_PARTICLE_EFFECTS)
            continue;
        const particle_emitter_light& l =
            w.particle_emissions[emitter.effect.index].light;
        if (!l.enabled)
            continue;

        const auto*  previous = registry.try_get<previous_transform>(entity);
        const float3 position =
            previous ? interpolated_position(t, *previous, alpha) : t.position;
        const float phase =
            static_cast<float>(entt::to_integral(entity)) * 1.7f;
        const float x     = w.particle_time * l.flicker_speed + phase;
        const float waver = (std::sin(x) * 0.5f + std::sin(x * 2.31f) * 0.3f +
                             std::sin(x * 4.73f) * 0.2f);

        light_draw draw;
        draw.type      = light_type::point;
        draw.position  = box_centre(position, t.size) + emitter.offset;
        draw.color     = l.color;
        draw.intensity = l.intensity * std::max(0.0f, 1.0f + l.flicker * waver);
        draw.range     = l.range;
        out.lights.push_back(draw);
    }
}

float3 sun_direction(const sun_light& sun)
{
    constexpr float DEGREES_TO_RADIANS = 3.14159265f / 180.0f;
    const float     azimuth   = sun.azimuth_degrees * DEGREES_TO_RADIANS;
    const float     elevation = sun.elevation_degrees * DEGREES_TO_RADIANS;
    // Towards the sun, then flipped: the light travels the other way.
    const float3 to_sun{std::cos(elevation) * std::sin(azimuth),
                        std::sin(elevation),
                        std::cos(elevation) * std::cos(azimuth)};
    return -to_sun.normalized();
}

void extract_lighting(const entt::registry&    registry,
                      const world_environment& environment, float alpha,
                      render_list& out)
{
    // Rebuilt from scratch on every call. The app calls this a second time
    // after the light editor has run, to pick up its edits in the same frame;
    // appending instead would draw every light twice.
    out.lights.clear();
    light_environment& env = out.environment;
    env.ambient_sky        = environment.ambient.sky;
    env.ambient_ground     = environment.ambient.ground;
    env.sun_direction      = sun_direction(environment.sun);
    env.sun_color          = environment.sun.color;
    env.sun_intensity      = environment.sun.intensity;
    env.sun_casts_shadow   = environment.sun.cast_shadows;
    env.sky_zenith         = environment.sky.zenith;
    env.sky_horizon        = environment.sky.horizon;
    env.sky_ground         = environment.sky.ground;

    // Any entity with a light is a light source, whatever else it is. Placed
    // at the same interpolated position the entity itself is drawn at, so a
    // light carried by the player moves with the sprite rather than a step
    // ahead of it.
    const auto lights = registry.view<const transform, const light>();
    if (lights) {
        for (const auto& [entity, t, l] : lights.each()) {
            const auto* previous = registry.try_get<previous_transform>(entity);
            const float3 position =
                previous ? interpolated_position(t, *previous, alpha)
                         : t.position;

            light_draw draw;
            draw.type      = l.type;
            draw.position  = box_centre(position, t.size) + l.offset;
            draw.color     = l.color;
            draw.intensity = l.intensity;
            draw.range     = l.range;
            out.lights.push_back(draw);
        }
    }
}

void extract_smoke(const world& w, float alpha, render_list& out)
{
    const entt::registry& registry = w.registry;
    // Both are bounded by the world's queues: sized once on the first call,
    // so a burst of shots later never grows them mid-game.
    out.smoke_impulses.reserve(MAX_SMOKE_IMPULSES);
    out.smoke_carves.reserve(MAX_SMOKE_CARVES);

    // Every box the smoke knows about: solid colliders block it unless told
    // otherwise, and anything with smoke_interaction takes part as it says.
    const auto boxes = registry.view<const transform>();
    for (const auto& [entity, t] : boxes.each()) {
        const auto* interaction = registry.try_get<smoke_interaction>(entity);
        const auto* blocker     = registry.try_get<collider>(entity);
        if (!interaction && !(blocker && blocker->solid))
            continue;
        const smoke_interaction rules =
            interaction ? *interaction : smoke_interaction{};
        if (!rules.blocks && rules.carve_padding <= 0.0f)
            continue;
        // A zero-size box (a light, an emitter) has nothing to block.
        if (t.size.x <= 0.0f || t.size.y <= 0.0f || t.size.z <= 0.0f)
            continue;

        const auto*  previous = registry.try_get<previous_transform>(entity);
        const auto*  moving   = registry.try_get<velocity>(entity);
        const float3 position =
            previous ? interpolated_position(t, *previous, alpha) : t.position;

        smoke_obstacle_draw draw;
        draw.min           = position;
        draw.max           = position + t.size;
        draw.velocity      = moving ? moving->linear * rules.push : float3{};
        draw.blocks        = rules.blocks;
        draw.carve_padding = std::max(rules.carve_padding, 0.0f);
        draw.reveal        = rules.reveal;
        out.smoke_obstacles.push_back(draw);
    }

    for (uint32_t i = 0; i < w.smoke_impulse_count; ++i) {
        const smoke_impulse& impulse = w.smoke_impulses[i];
        smoke_impulse_draw   draw;
        draw.type     = impulse.type;
        draw.from     = impulse.from;
        draw.to       = impulse.type == smoke_impulse_type::shot ? impulse.to
                                                                 : impulse.from;
        draw.radius   = impulse.radius;
        draw.strength = impulse.strength;
        draw.clear    = std::clamp(impulse.clear, 0.0f, 1.0f);
        out.smoke_impulses.push_back(draw);
    }

    // A tunnel narrows as it closes, fastest at the end.
    for (uint32_t i = 0; i < w.smoke_carve_count; ++i) {
        const smoke_carve& carve = w.smoke_carves[i];
        const float        open =
            carve.lifetime > 0.0f
                ? std::clamp(1.0f - carve.age / carve.lifetime, 0.0f, 1.0f)
                : 0.0f;
        if (open <= 0.0f)
            continue;
        out.smoke_carves.push_back(
            {carve.from, carve.to, carve.radius * std::sqrt(open)});
    }
}

}  // namespace lumi
