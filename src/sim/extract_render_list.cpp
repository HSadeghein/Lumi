#include "sim/extract_render_list.hpp"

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

}  // namespace

void extract_render_list(const entt::registry& registry,
                         const world_bounds& bounds, float alpha,
                         render_list& out)
{
    out.clear();

    // A view on a const registry has no storage to point at for a component
    // type that was never emplaced, and iterating it is not safe, hence the
    // `if (view)` guards below.
    const auto drawables = registry.view<const transform>();
    if (drawables) {
        for (auto [entity, t] : drawables.each()) {
            const auto*  previous = registry.try_get<previous_transform>(entity);
            const float3 position =
                previous ? interpolated_position(t, *previous, alpha)
                         : t.position;
            const auto* sprite = registry.try_get<box_sprite>(entity);

            if (const auto* image = registry.try_get<lumi::sprite>(entity);
                image && image->texture != INVALID_HANDLE) {
                out.sprites.push_back(make_sprite_draw(*image, position, t.size));
                if (sprite)
                    out.sprites.back().fallback_color = sprite->color;
                continue;
            }
            if (const auto* mesh = registry.try_get<mesh_sprite>(entity);
                mesh && mesh->mesh != INVALID_HANDLE) {
                mesh_draw draw{mesh->mesh, position, t.size};
                if (sprite)
                    draw.fallback_color = sprite->color;
                out.meshes.push_back(draw);
                continue;
            }
            if (sprite)
                out.boxes.push_back(box_draw{position, t.size, sprite->color});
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
    for (auto [entity, t] : players.each()) {
        const auto*  previous = registry.try_get<previous_transform>(entity);
        const float3 position =
            previous ? interpolated_position(t, *previous, alpha) : t.position;
        out.focus.target = {position.x + t.size.x * 0.5f, 0.0f, 0.0f};
        break;
    }
}

}  // namespace lumi
