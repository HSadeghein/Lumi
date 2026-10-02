#pragma once

#include <cstdint>

namespace lumi {

// How a procedural box's surface is drawn and lit. Shared by the simulation
// (box_sprite), the render list and the renderer, which maps each value to a
// MATERIAL_ID_* the shaders switch on.
enum class surface_material : uint32_t {
    // Smooth colour, lit per screen pixel.
    lit = 0,
    // The pixel-art style: textured per art pixel, rimmed along its edges and
    // lit in banded, dithered blocks. Tuned live from the "Pixel art" window;
    // see shared/pixel_art.h.
    pixel_art = 1,
};

}  // namespace lumi
