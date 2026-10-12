#include "core/smoke_domain.hpp"

#include <algorithm>
#include <cmath>

namespace lumi {

smoke_domain place_smoke_domain(const float3& centre, float z_centre,
                                float cell_size, const uint32_t dims[3])
{
    smoke_domain domain;
    domain.cell_size = std::max(cell_size, 1.0f);
    for (int axis = 0; axis < 3; ++axis)
        domain.dims[axis] = std::max(dims[axis], 1u);

    const float  cell = domain.cell_size;
    const float3 half{static_cast<float>(domain.dims[0]) * cell * 0.5f,
                      static_cast<float>(domain.dims[1]) * cell * 0.5f,
                      static_cast<float>(domain.dims[2]) * cell * 0.5f};
    // Rounded to the nearest cell rather than floored, so a centre sitting
    // exactly on a cell edge does not flicker between two placements.
    domain.cell_x =
        static_cast<int32_t>(std::lround((centre.x - half.x) / cell));
    domain.cell_y =
        static_cast<int32_t>(std::lround((centre.y - half.y) / cell));
    domain.cell_z =
        static_cast<int32_t>(std::lround((z_centre - half.z) / cell));
    domain.origin = {static_cast<float>(domain.cell_x) * cell,
                     static_cast<float>(domain.cell_y) * cell,
                     static_cast<float>(domain.cell_z) * cell};
    return domain;
}

uint32_t smoke_cells_across(float view_width, float margin, float cell_size,
                            uint32_t max_cells)
{
    const float span =
        std::max(view_width, 0.0f) + 2.0f * std::max(margin, 0.0f);
    const float cells = std::ceil(span / std::max(cell_size, 1.0f));
    return std::clamp(static_cast<uint32_t>(std::min(cells, 1e6f)), 1u,
                      std::max(max_cells, 1u));
}

float3 smoke_domain_shift(const smoke_domain& previous,
                          const smoke_domain& next)
{
    return {static_cast<float>(next.cell_x - previous.cell_x),
            static_cast<float>(next.cell_y - previous.cell_y),
            static_cast<float>(next.cell_z - previous.cell_z)};
}

bool smoke_domains_compatible(const smoke_domain& previous,
                              const smoke_domain& next)
{
    return previous.cell_size == next.cell_size &&
           previous.dims[0] == next.dims[0] &&
           previous.dims[1] == next.dims[1] && previous.dims[2] == next.dims[2];
}

float3 smoke_domain_extent(const smoke_domain& domain)
{
    return {static_cast<float>(domain.dims[0]) * domain.cell_size,
            static_cast<float>(domain.dims[1]) * domain.cell_size,
            static_cast<float>(domain.dims[2]) * domain.cell_size};
}

bool smoke_domain_overlaps(const smoke_domain& domain, const float3& box_min,
                           const float3& box_max)
{
    const float3 max = domain.origin + smoke_domain_extent(domain);
    return box_max.x > domain.origin.x && box_min.x < max.x &&
           box_max.y > domain.origin.y && box_min.y < max.y &&
           box_max.z > domain.origin.z && box_min.z < max.z;
}

float smoke_fade_seconds(float half_life, float fraction)
{
    if (half_life <= 0.0f || fraction <= 0.0f || fraction >= 1.0f)
        return 0.0f;
    return half_life * std::log2(1.0f / fraction);
}

}  // namespace lumi
