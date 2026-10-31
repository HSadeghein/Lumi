#pragma once

#include <cmath>

#include "core/math.hpp"

namespace lumi {

// Grid snapping for the editor's gizmos, kept here so it is unit-tested.

// The nearest multiple of `step`.
[[nodiscard]] inline float snap_value(float value, float step)
{
    return std::round(value / step) * step;
}

[[nodiscard]] inline float3 snap_point(const float3& p, float step)
{
    return {snap_value(p.x, step), snap_value(p.y, step),
            snap_value(p.z, step)};
}

// A box: its min corner and its size.
struct snapped_box {
    float3 position;
    float3 size;
};

// A box resized to `size` about `centre`, with both edges of each axis
// snapped to the grid and at least one `step` between them. Snapping the
// edges, not the size and then the corner, keeps a centred box centred: the
// corner alone rounds one way, so the box crept toward one side every frame
// of a resize.
[[nodiscard]] inline snapped_box snap_box_about_centre(const float3& centre,
                                                       const float3& size,
                                                       float         step)
{
    const auto axis = [step](float c, float s, float& lo, float& hi) {
        lo = snap_value(c - s * 0.5f, step);
        hi = snap_value(c + s * 0.5f, step);
        if (hi - lo < step) {
            lo = snap_value(c - step * 0.5f, step);
            hi = lo + step;
        }
    };
    float3 lo;
    float3 hi;
    axis(centre.x, size.x, lo.x, hi.x);
    axis(centre.y, size.y, lo.y, hi.y);
    axis(centre.z, size.z, lo.z, hi.z);
    return {lo, {hi.x - lo.x, hi.y - lo.y, hi.z - lo.z}};
}

}  // namespace lumi
