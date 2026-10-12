#pragma once

#include <cstdint>

#include "core/math.hpp"

namespace lumi {

// How the volumetric smoke simulates, lights and looks
// (docs/volumetric_smoke.md, section 10): owned by the renderer and edited in
// the tools window's Look tab. What a source injects - how dense, how hot,
// how sooty, how long it lasts - is effect data (the `volume` fields of
// core/particle_effect.hpp), not this.
struct smoke_settings {
    // Off: no smoke passes at all, and smoke alive is dropped.
    bool enabled = true;

    // ---- Simulation
    // World units per grid cell. The cell counts along y and z are fixed at
    // startup (frame_config), along x they cover the view; a change starts
    // the smoke over.
    float cell_size = 10.0f;
    // Jacobi iterations of the pressure solve: more is stiffer, slower.
    uint32_t pressure_iterations = 16;
    // Vorticity confinement: how strongly small eddies are kept spinning.
    float vorticity = 0.35f;
    // Upward acceleration per unit of heat, and sinking per unit of density.
    float lift   = 40.0f;
    float weight = 4.0f;
    // How fast heat fades, per second.
    float cooling = 0.5f;
    // Damping of depth (z) motion per second: keeps a cloud near its lane.
    float lane_damping = 0.5f;
    // Force-field layers (bit n = layer n) that push the smoke: layer 0,
    // which every effect feels by default, and layer 2, which only the smoke
    // does - for draughts that should not blow sparks about.
    uint32_t field_mask = (1u << 0) | (1u << 2);
    // World z the domain is centred on: the lanes' middle.
    float z_centre = 0.0f;

    // ---- Medium
    // Extinction per world unit at density 1: how quickly smoke hides what
    // is behind it.
    float extinction = 0.06f;
    // Share of the light clean smoke and soot scatter on rather than absorb.
    float albedo_clean = 0.9f;
    float albedo_soot  = 0.15f;
    // Tints what the smoke scatters. sRGB as picked.
    float3 scatter_color{1.0f, 1.0f, 1.0f};
    // How brightly hot smoke glows.
    float glow = 0.0f;

    // ---- Lighting
    // Two-lobe phase function: forward lobe (silver lining towards the
    // sun), back lobe, and the back lobe's share.
    float g_forward = 0.6f;
    float g_back    = -0.3f;
    float back_mix  = 0.2f;
    // Multiple-scattering octaves for sunlight (1 = single scattering).
    uint32_t octaves = 3;
    // Darkening of sun-facing rims, 0..1.
    float powder = 0.5f;
    // Hemisphere ambient on the smoke, x the scene's ambient.
    float ambient_strength = 0.7f;
    // How much the smoke's sky occlusion darkens ambient on surfaces, 0..1.
    float scene_occlusion = 0.6f;
    // March steps towards the sun (one cell each) and towards each light.
    uint32_t sun_steps   = 32;
    uint32_t light_steps = 8;
    // Bounces of light inside the smoke (half-resolution diffusion).
    uint32_t bounces = 4;

    // ---- Look
    // How much detail noise eats the thin edges, 0..1.
    float erosion = 0.6f;
    // World units across one tile of detail noise.
    float noise_scale = 48.0f;
    // Seconds before the detail noise, scrolled by the flow, resets.
    float flow_period = 2.0f;
    // Density cut off at the edge, 0..1: higher is crisper.
    float edge = 0.15f;
    // Multiplies the density as drawn.
    float density_scale = 1.0f;
    // World units over which carves (shots, movers) fade in.
    float carve_softness = 4.0f;
    // March at the art-pixel size, nearest-upsampled and banded with the
    // Bayer dither: hand-dithered pixel smoke.
    bool pixel_look = false;

    // ---- Quality
    // Screen pixels per march texel across (1 full, 2 half, 4 quarter);
    // ignored by the pixel look, which uses the art pixel.
    uint32_t march_divisor = 2;
    // March step, in cells.
    float step_scale = 0.5f;
};

// What the last frame's smoke passes did, for the tools window.
struct smoke_stats {
    bool     active         = false;
    uint32_t obstacles      = 0;
    uint32_t impulses       = 0;
    uint32_t carves         = 0;
    uint32_t compute_passes = 0;
    // Seconds the smoke keeps running if nothing more is injected.
    float seconds_left = 0.0f;
};

}  // namespace lumi
