#include "core/shadow_cascades.hpp"

#include <algorithm>
#include <cmath>

namespace lumi {

namespace {

// View depth the fitted range is rounded out to. Coarse enough that the
// player jumping or walking does not nudge the splits every frame, which would
// resize every cascade and make its shadows crawl.
constexpr float DEPTH_QUANTUM = 64.0f;
// A cascade's light-space size is rounded up to this, so that the texel size
// stays put while the view only moves.
constexpr float EXTENT_QUANTUM = 16.0f;
// Slack on the light's depth range, so casters right at the scene's edge are
// not clipped away by rounding.
constexpr float LIGHT_DEPTH_MARGIN = 8.0f;

float3 transform_point(const float4x4& m, const float3& p)
{
    const float* a     = m.m;
    const float  x     = a[0] * p.x + a[4] * p.y + a[8] * p.z + a[12];
    const float  y     = a[1] * p.x + a[5] * p.y + a[9] * p.z + a[13];
    const float  z     = a[2] * p.x + a[6] * p.y + a[10] * p.z + a[14];
    const float  w     = a[3] * p.x + a[7] * p.y + a[11] * p.z + a[15];
    const float  inv_w = w != 0.0f ? 1.0f / w : 1.0f;
    return {x * inv_w, y * inv_w, z * inv_w};
}

float3 lerp(const float3& a, const float3& b, float t)
{
    return a + (b - a) * t;
}

std::array<float3, 8> box_corners(const bounds3& b)
{
    return {{{b.min.x, b.min.y, b.min.z},
             {b.max.x, b.min.y, b.min.z},
             {b.min.x, b.max.y, b.min.z},
             {b.max.x, b.max.y, b.min.z},
             {b.min.x, b.min.y, b.max.z},
             {b.max.x, b.min.y, b.max.z},
             {b.min.x, b.max.y, b.max.z},
             {b.max.x, b.max.y, b.max.z}}};
}

// Rounds `extent` up to whole quanta, leaving room for the corner to be
// snapped down by up to one texel without the far edge falling short.
float quantized_extent(float extent, uint32_t resolution)
{
    const float slack = std::max(
        EXTENT_QUANTUM, 2.0f * extent / static_cast<float>(resolution));
    return std::ceil((extent + slack) / EXTENT_QUANTUM) * EXTENT_QUANTUM;
}

}  // namespace

light_footprint light_space_footprint(const float4x4& light_view,
                                      const bounds3&  box)
{
    // A rotation maps a box's centre to the centre and its half-size through
    // the absolute matrix: eight corners' worth of work in two products.
    const float* m  = light_view.m;
    const float3 c  = (box.min + box.max) * 0.5f;
    const float3 e  = (box.max - box.min) * 0.5f;
    const float  cx = m[0] * c.x + m[4] * c.y + m[8] * c.z;
    const float  cy = m[1] * c.x + m[5] * c.y + m[9] * c.z;
    const float  ex =
        std::abs(m[0]) * e.x + std::abs(m[4]) * e.y + std::abs(m[8]) * e.z;
    const float ey =
        std::abs(m[1]) * e.x + std::abs(m[5]) * e.y + std::abs(m[9]) * e.z;
    return {cx - ex, cx + ex, cy - ey, cy + ey};
}

shadow_cascade_set fit_shadow_cascades(const shadow_fit_input& input)
{
    shadow_cascade_set set;
    const uint32_t count = std::min(input.cascade_count, MAX_SHADOW_CASCADES);
    const float3   direction = input.light_direction.normalized();
    if (count == 0 || input.resolution == 0 ||
        direction.length_squared() == 0.0f ||
        input.far_plane <= input.near_plane)
        return set;

    // Looking down the light from the origin: rotation only, so moving the
    // camera moves cascades by plain translation in this space.
    const float3 up = std::abs(direction.y) > 0.99f ? float3{0.0f, 0.0f, 1.0f}
                                                    : float3{0.0f, 1.0f, 0.0f};
    set.light_view  = float4x4::look_at({}, direction, up);

    // ---- The view depths there is something at -----------------------------
    const auto view_depth = [&](const float3& p) {
        const float* m = input.view.m;
        return -(m[2] * p.x + m[6] * p.y + m[10] * p.z + m[14]);
    };
    const std::array<float3, 8> scene_corners = box_corners(input.scene);
    float                       scene_near = INFINITY, scene_far = -INFINITY;
    // Distance along the light, which is light-space depth.
    float light_near = INFINITY, light_far = -INFINITY;
    for (const float3& corner : scene_corners) {
        scene_near        = std::min(scene_near, view_depth(corner));
        scene_far         = std::max(scene_far, view_depth(corner));
        const float along = corner.dot(direction);
        light_near        = std::min(light_near, along);
        light_far         = std::max(light_far, along);
    }
    const float fit_near =
        std::max(input.near_plane,
                 std::floor(scene_near / DEPTH_QUANTUM) * DEPTH_QUANTUM);
    const float fit_far =
        std::min({input.far_plane, input.max_distance,
                  std::ceil(scene_far / DEPTH_QUANTUM) * DEPTH_QUANTUM});
    if (fit_far <= fit_near)
        return set;
    light_near -= LIGHT_DEPTH_MARGIN;
    light_far += LIGHT_DEPTH_MARGIN;

    // ---- The view volume's corner edges ------------------------------------
    // Clip-space depth 0 is the near plane and 1 the far plane, for the
    // orthographic and the perspective camera alike; each edge is a straight
    // line along which view depth grows linearly, so a slice's corners are a
    // lerp along it.
    const float4x4 to_world = input.view_projection.inverse();
    float3         near_corners[4];
    float3         far_corners[4];
    for (int i = 0; i < 4; ++i) {
        const float x   = (i & 1) ? 1.0f : -1.0f;
        const float y   = (i & 2) ? 1.0f : -1.0f;
        near_corners[i] = transform_point(to_world, {x, y, 0.0f});
        far_corners[i]  = transform_point(to_world, {x, y, 1.0f});
    }
    const float depth_span = input.far_plane - input.near_plane;

    // ---- Splits: uniform blended towards logarithmic -----------------------
    float splits[MAX_SHADOW_CASCADES + 1];
    for (uint32_t i = 0; i <= count; ++i) {
        const float f       = static_cast<float>(i) / static_cast<float>(count);
        const float uniform = fit_near + (fit_far - fit_near) * f;
        const float log     = fit_near * std::pow(fit_far / fit_near, f);
        splits[i]           = uniform + (log - uniform) * input.split_lambda;
    }
    splits[0]     = fit_near;
    splits[count] = fit_far;

    const float resolution = static_cast<float>(input.resolution);
    for (uint32_t c = 0; c < count; ++c) {
        light_footprint box{INFINITY, -INFINITY, INFINITY, -INFINITY};
        for (const float split : {splits[c], splits[c + 1]}) {
            const float t = (split - input.near_plane) / depth_span;
            for (int i = 0; i < 4; ++i) {
                const float3 p = transform_point(
                    set.light_view, lerp(near_corners[i], far_corners[i], t));
                box.min_x = std::min(box.min_x, p.x);
                box.max_x = std::max(box.max_x, p.x);
                box.min_y = std::min(box.min_y, p.y);
                box.max_y = std::max(box.max_y, p.y);
            }
        }

        // Fixed size, corner on the texel grid: see the header.
        const float width =
            quantized_extent(box.max_x - box.min_x, input.resolution);
        const float height =
            quantized_extent(box.max_y - box.min_y, input.resolution);
        const float texel_x = width / resolution;
        const float texel_y = height / resolution;
        box.min_x           = std::floor(box.min_x / texel_x) * texel_x;
        box.min_y           = std::floor(box.min_y / texel_y) * texel_y;
        box.max_x           = box.min_x + width;
        box.max_y           = box.min_y + height;

        shadow_cascade& cascade = set.cascades[c];
        cascade.footprint       = box;
        cascade.view_projection =
            float4x4::orthographic(box.min_x, box.max_x, box.min_y, box.max_y,
                                   light_near, light_far) *
            set.light_view;
        cascade.texel_world_size = std::max(texel_x, texel_y);
        cascade.depth_range      = light_far - light_near;
        cascade.split_near       = splits[c];
        cascade.split_far        = splits[c + 1];
    }
    set.count = count;
    return set;
}

}  // namespace lumi
