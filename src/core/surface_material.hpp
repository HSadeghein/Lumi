#pragma once

#include <cstdint>

namespace lumi {

// How a procedural box's surface is drawn and lit. Shared by the simulation
// (box_sprite), the render list and the renderer, which maps each value to a
// MATERIAL_ID_* the shaders switch on.
//
// A new value also needs its name in SURFACE_MATERIAL_NAMES below (prefab
// files and the editor use it).
enum class surface_material : uint32_t {
    // Smooth colour, lit per screen pixel.
    lit = 0,
    // The pixel-art style: textured per art pixel, rimmed along its edges and
    // lit in banded, dithered blocks. Tuned live from the "Pixel art" window;
    // see shared/pixel_art.h.
    pixel_art = 1,
};

constexpr uint32_t SURFACE_MATERIAL_COUNT = 2;

// Names, indexed by surface_material: written to prefab files and shown in
// the editor.
constexpr const char* SURFACE_MATERIAL_NAMES[SURFACE_MATERIAL_COUNT] = {
    "lit",
    "pixel_art",
};

}  // namespace lumi
