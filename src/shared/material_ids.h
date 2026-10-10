#ifndef LUMI_MATERIAL_IDS_H
#define LUMI_MATERIAL_IDS_H

#include "shader_shared.h"

// What the G-buffer's material-id target holds per pixel: which shading model
// the lighting pass should apply there. Written by every geometry pipeline and
// read back by the passes that consume the G-buffer. Stored in an 8-bit
// target as id / 255, so ids must stay below 256.
//
// `static const uint` is valid at file scope in both C++ and HLSL, so the
// values are declared once here and can never drift between the two sides.

// Nothing was drawn here: the target's clear value, i.e. background.
static const uint MATERIAL_ID_NONE = 0;
// Colour is final as drawn; lighting leaves it alone. Nothing in the scene
// uses it today; it is for things that must read the same under any lights.
static const uint MATERIAL_ID_UNLIT = 1;
// Opaque surface lit by ambient and every light, facing by its normal. Meshes
// and boxes use this.
static const uint MATERIAL_ID_LIT = 2;
// Camera-facing sprite quad. Its normal says nothing about the character drawn
// on it, so lights reach it by distance alone (see shared/lighting.h).
static const uint MATERIAL_ID_SPRITE = 3;
// Lit like LIT, but drawn in the pixel-art style: textured per art pixel with
// rims along its box's edges, and lit in blocky, banded, dithered steps. See
// shared/pixel_art.h.
static const uint MATERIAL_ID_PIXEL_ART = 4;
// A solid particle (particle_blend::solid): lit like a sprite, by distance
// alone. Particle collision ignores these pixels, or particles would land on
// each other's last-frame positions.
static const uint MATERIAL_ID_PARTICLE = 5;

#endif  // LUMI_MATERIAL_IDS_H
