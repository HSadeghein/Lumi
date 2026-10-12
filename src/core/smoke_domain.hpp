#pragma once

#include <cstdint>

#include "core/math.hpp"

namespace lumi {

// Where the volumetric smoke grid sits this frame (docs/volumetric_smoke.md,
// section 4). One domain follows the camera's target: x and y centred on it,
// z centred on the lanes, every edge on a whole cell of the world grid so a
// cell always covers the same piece of world while the camera pans.
//
// Each frame's kernels read last frame's fields through `smoke_domain_shift`,
// so a pan moves no data and needs no pass of its own; cells that come into
// view start empty because the textures clamp to their zero border.
struct smoke_domain {
    // World-space min corner of cell (0, 0, 0).
    float3 origin{};
    // The min corner as whole cells from the world origin.
    int32_t cell_x = 0;
    int32_t cell_y = 0;
    int32_t cell_z = 0;
    // World units per cell, on every axis.
    float cell_size = 10.0f;
    // Cells per axis.
    uint32_t dims[3]{1, 1, 1};
};

// Places a domain of `dims` cells of `cell_size` with x and y centred on
// `centre` and z centred on `z_centre`, snapped to whole cells.
[[nodiscard]] smoke_domain place_smoke_domain(const float3& centre,
                                              float z_centre, float cell_size,
                                              const uint32_t dims[3]);

// Cells across a grid of `cell_size` needs to cover a view `view_width`
// world units wide plus `margin` units past each side, so smoke just off
// screen survives a short pan: at least 1, at most `max_cells`.
[[nodiscard]] uint32_t smoke_cells_across(float view_width, float margin,
                                          float cell_size, uint32_t max_cells);

// How far `next` lies from `previous` in cells along each axis: the cell at
// local index i of `next` is at local index i + shift of `previous`. Only
// meaningful when both share a cell size and dims; see
// smoke_domains_compatible.
[[nodiscard]] float3 smoke_domain_shift(const smoke_domain& previous,
                                        const smoke_domain& next);

// Whether last frame's fields can be carried into `next`: same cell size and
// dims. When not (the cell size setting changed), the fields start over.
[[nodiscard]] bool smoke_domains_compatible(const smoke_domain& previous,
                                            const smoke_domain& next);

// The domain's world-space extent: dims times the cell size.
[[nodiscard]] float3 smoke_domain_extent(const smoke_domain& domain);

// Whether the box [box_min, box_max] reaches into the domain at all.
[[nodiscard]] bool smoke_domain_overlaps(const smoke_domain& domain,
                                         const float3&       box_min,
                                         const float3&       box_max);

// Seconds smoke with `half_life` takes to fall to `fraction` of its density:
// half_life * log2(1 / fraction). How long the smoke passes keep running
// after the last brush: section 5 uses 1/1000.
[[nodiscard]] float smoke_fade_seconds(float half_life, float fraction);

}  // namespace lumi
