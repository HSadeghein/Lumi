#pragma once

#include <cstdint>

namespace lumi {

// How the GPU particles run and light the scene: quality and cost knobs,
// owned by the renderer and edited in the tools window's Look tab. What the
// particles are is effect data (core/particle_effect.hpp), not this.
struct particle_settings {
    // Off: no particle passes at all, and nothing alive is kept.
    bool enabled = true;
    // Particles collide with last frame's G-buffer depth.
    bool collision = true;
    // Particles with light intensity light their surroundings through the
    // light volume.
    bool light_volume = true;
    // Multiplies every particle's light.
    float light_scale = 1.0f;
    // World units per light-volume cell across (x, y) and in depth (z).
    // Smaller is sharper light over less of the screen; the cell count is
    // fixed at startup (frame_config).
    float light_cell_size  = 32.0f;
    float light_cell_depth = 48.0f;
    // Farthest a particle's light reaches, in world units. Sets how many
    // neighbouring cells the resolve gathers, so it is the light volume's
    // main cost knob.
    float max_light_radius = 96.0f;
    // Sort alpha particles back to front. Off draws them in pool order:
    // cheaper, and wrong where they overlap.
    bool sort = true;
};

// What the particle system did last frame, for the tools window.
struct particle_stats {
    // Spawn batches and particles the frame asked for.
    uint32_t batches   = 0;
    uint32_t requested = 0;
    // Whether the passes ran: false once every particle is known dead.
    bool active = false;
    // Compute passes recorded, including the sort's.
    uint32_t compute_passes = 0;
};

}  // namespace lumi
