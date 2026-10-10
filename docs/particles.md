# GPU particle system

Status: **implemented** (Phase 7 in `ENGINE_PLAN.md`; bloom, which completes
the emissive look, is still on the Colour roadmap). This is the reference for
how it works and why; `docs/recipes.md` has the step-by-step changes.

## 1. What shapes the design

| Requirement | Consequence |
|---|---|
| Very fast | Particle state never leaves the GPU. The CPU uploads only spawn batches (a few KB per frame) and force fields. Fixed pools, no readback, indirect dispatches and draws. |
| Control over every detail | Every animatable property is one track shape (range x curves x per-particle random); every field of an effect is in one table that drives the file format and the editor. |
| Emissive particles light their surroundings | Lighting cost does not grow with particle count: particles add their light into a **light volume**, which composite samples once per pixel. |
| Deterministic | Lists are built by prefix sums in pool-slot order, never appended with atomics, and light is summed in fixed point. Two `--fixed-frame` runs give byte-identical screenshots. |
| Engine rules | The simulation decides *when and how many* (fixed step, testable headless). The renderer owns *everything after spawn*. They meet only at `render_list`. |

## 2. Where each piece lives

| Layer | File | Holds |
|---|---|---|
| core | `core/particle_effect.hpp/.cpp` | `particle_effect` (authored data), the enums + name tables, curve sampling, `advance_particle_emission` (spawn counts) |
| shared | `shared/particle_constants.h` | every GPU struct and constant (C++ and HLSL) |
| shared | `shared/particle_math.h` | hash, random streams, track formula, light fixed point - compiled by both sides and unit-tested |
| shared | `shared/particle_sim.h`, `particle_scan.h`, `particle_quad.h`, `particle_light.h` | HLSL-only helpers: spawn shapes, curl noise, the scan, quad expansion, volume sampling |
| assets | `assets/particle_effect_io.hpp/.cpp`, `assets::add/get/find_particle_effect` | the effect pool, the `.particle` format and its field table |
| sim | `particle_emitter`, `particle_force_field` (components), `particle_emitter_system`, `world::particle_emissions`, `world::particle_spawns`, `extract_particles` | spawning and handing work to the renderer |
| render | `render/particle_system.hpp/.cpp` | the owner: buffers, kernels, baking, the compute passes |
| render | `renderer.cpp` (`draw_particles`, `draw_solid_particles`, shadow pass), `particle_settings.hpp` | the draws and the quality knobs |
| editor | `editor/particle_editor.hpp/.cpp` | the **Particles** tab |
| content | `assets/particles/*.particle`, `app/demo_level.cpp` | the shipped effects and the showcase |

The editor layer may include `assets` (it edits effects in the asset store);
`scripts/check_layers.py` allows it.

## 3. A frame

```
CPU  simulate() x N ─► particle_emitter_system: per emitter per step, a batch
                       (effect, count, path from..to, seed, serial)
     extract_particles ─► render_list.particle_spawns / force_fields /
                          particle_seconds, emitter lights into lights
     renderer::draw ─► particle_system::prepare: re-bake effects if the asset
                       version changed, stage batches + fields, decide whether
                       any particle can be alive (else skip every pass)

GPU  copy pass       batches, fields (and baked effects + curves on change)
     compute         init (first frame) - kickoff - emit - emit events -
                     simulate - light resolve - scan reduce - scan blocks -
                     scan scatter - sort (alpha effects only)
     shadow pass     + particles that cast shadows (particle_shadow.hlsl)
     geometry pass   + solid particles into the G-buffer (fragment_gbuffer)
     composite       + the light volume, inside direct_light
     particle pass   alpha (sorted, back to front) then additive, into the
                     HDR scene target (particle.hlsl)
     post
```

Particles advance by the **simulated** seconds of the frame
(`render_list::particle_seconds`), so they pause in Edit mode, slow with the
game, and replay exactly. The Particles tab can keep emitters running in Edit
mode (`particle_editor::simulates_in_edit_mode`).

Collision reads **last frame's** depth, normal and material targets through
last frame's camera (the simulation runs before this frame's geometry pass,
so solid particles can be in the G-buffer and particles can cast shadows).
It is off on the first frame and after a resize.

## 4. The kernels

One file per kernel (`assets/shaders/particle_*.hlsl`): SDL_GPU numbers a
compute kernel's resources per class with no gaps, and DXC drops unused
declarations, so kernels with different bindings cannot share a file. Every
dependent step is its own compute pass, because SDL_GPU does not order
dispatches inside one pass.

| Kernel | Threads | Does |
|---|---|---|
| `particle_init` | pool | every slot dead, dead list = all slots, counters, light accumulator cleared |
| `particle_kickoff` | 1 | from last frame's counts: how many spawns fit, simulate's and emit-events' dispatch sizes |
| `particle_emit` | spawns | thread i takes dead-list slot i, creates the particle, appends it after the alive ones |
| `particle_emit_events` | events | each sub-emitter event spawns its children at offsets the scan summed |
| `particle_simulate` | alive + newborn | age, forces, integrate, collide, write state + render data + slot flags, inject light |
| `particle_light_resolve` | cells | accumulated light -> virtual lights -> L1 SH per cell; clears the other accumulator half |
| `particle_scan_reduce/blocks/scatter` | pool | prefix sums of 7 lanes over the slot flags; writes alive, dead, draw (additive, solid, shadow) lists, alpha sort keys, events, counters, draw arguments |
| `particle_sort_local/global` | sort capacity | bitonic sort of (depth, slot) keys: blocks in shared memory, longer distances globally |

**Why a scan instead of atomic append.** Atomics hand out list positions in
whatever order threads arrive, so the slot a particle gets - and the draw
order of everything - would differ from run to run. Rebuilding the lists from
slot flags with prefix sums puts every list in slot order, and emit takes dead
slots in that same order, so a run is reproducible to the byte. The cost is
O(pool) per frame instead of O(alive): three light passes over 1 KB per
block, small next to simulate.

## 5. Tracks: one shape for every property

```
value(t) = lerp(min, max, r1) * lerp(curve(t), curve_b(t), r2)
```

`t` is normalised age; `r1`, `r2` are the particle's own random numbers for
that track (`particle_track_randoms`: stateless PCG, from its seed). A
constant is min == max without curves, a random range min != max, a curve
over life a scale times a curve, "random between two curves" sets curve_b.
Colour tracks are the same with rgba. Curves (up to 8 keys) are baked to 64
samples per row in one storage buffer (1024 rows, row 0 = constant 1) and read
with linear interpolation.

The emitter side - rate, bursts (time, count, cycles, interval), cycle
duration, looping, the emitter light - runs on the CPU in
`advance_particle_emission`, which counts exactly (rate x seconds, with the
fraction carried) and is unit-tested.

## 6. Emissive particles that light the scene

Particles whose effect has `light_intensity` add `colour x intensity x alpha`
into a camera-centred grid (64 x 48 x 8 cells by default, cell size in the
Look tab), with integer atomics in fixed point
(`PARTICLE_LIGHT_RADIANCE_SCALE`) so the sums do not depend on thread order.
Each cell also sums the light's radiance-weighted position and radius.

The resolve turns each cell into a virtual point light at that centroid,
gathers the neighbours within the Look tab's max light radius with
`range_falloff` (the same falloff as point lights), and stores an L1
spherical harmonic per channel - L0 = sum c/4, L1 = sum c l/2 - in three
RGBA16F 2D atlases (the z slices side by side). Composite samples them
trilinearly once per pixel (`particle_volume_sample`) and adds
`max(0, L0 + L1.n)` (or `4 L0` for sprites) inside `direct_light`, so the
pixel-art banding applies to particle light too. The accumulator has two
halves: the resolve reads this frame's and clears next frame's, so no pass is
spent clearing.

Effects that need a sharp light at the emitter (a torch) set
`emission.light`: extraction adds an ordinary `light_draw` there, wavering by
`flicker`.

Known limits: particle light ignores occlusion (thin walls leak); it is as
soft as a cell; a cell's atomics contend past roughly 20k particles in it.

## 7. Drawing

| Blend | Pass | Notes |
|---|---|---|
| additive | particle pass, after alpha | unsorted; premultiplied output with alpha 0 |
| alpha | particle pass | sorted far to near; `lit` takes ambient, sun (no shadow), the frame's lights and the light volume, at the particle's centre |
| solid | geometry pass | alpha-tested into the G-buffer as `MATERIAL_ID_PARTICLE` (lit like a sprite; collision ignores it) |
| volume | none | invisible brushes: simulate splats what they inject into the volumetric smoke's brush accumulator and lets the smoke's flow carry them; see `docs/volumetric_smoke.md` |

One pipeline draws alpha and additive: premultiplied blending with alpha 0 is
additive. Colour is `colour x image x light x emission`; for solid particles,
emission is glow added on top of their lit colour. Quads come from
`SV_VertexID` (no vertex buffers): billboard, velocity-stretched, flat in the
lane plane, or facing a fixed axis. Images are procedural shapes or flipbook
frames from a texture atlas the particle system packs from the effects'
textures (rebuilt on change). `pixel_snap` puts particles and their pixels on
the art-pixel grid. Soft particles fade against G-buffer depth, read as a
texture since no depth target is bound.

## 8. Capacities and costs

`frame_config` (in `render/frame_state.hpp`): `max_particles` 262,144
(rounded to 1024s, at most 1M), `max_particle_spawns` 1024 batches,
`max_force_fields` 32, `particle_sort_capacity` 16,384 (alpha particles past
it are not drawn), light cells 64 x 48 x 8. Effects: `MAX_PARTICLE_EFFECTS`
128. Per frame on the CPU: `world::particle_spawns` holds 512 batches;
everything is fixed-size and the zero-allocation test covers spawning and
extraction.

Measured with `TestSDL --bench --frames 600 --fixed-frame --hidden` on the
development machine (D3D12): the demo level costs nothing measurable
(6.96 ms per frame with particles on or off). With the sparks at 100,000 per
second - the 262k pool full, collisions, sub-emitters, light injection and
heavy additive overdraw - the frame goes from 6.96 to 7.72 ms. SDL_GPU has no
timestamp queries, so per-pass GPU times are not reported; when the passes
are idle (`particle_stats::active`), nothing is recorded at all.

## 9. Verification

- `tests/test_particles.cpp`: curves, tracks (CPU and shared formula agree),
  random streams, fixed point, spawn counts (rate, bursts, cycles, looping),
  emitter batches and their timing, extraction of fields and emitter lights,
  the file format round trip, every shipped effect loads.
- `tests/test_shared_layout.cpp`: every particle GPU struct.
- `tests/test_allocations.cpp`: an emitter spawning every step.
- Visual: `TestSDL --frames 120 --fixed-frame --hidden --screenshot out.png`
  shows the showcase; `--view 7` shows only particle light, `--view 8`
  particle overdraw. Two runs' screenshots are byte-identical.

## 10. Pitfalls found on the way

- **Never bit-cast a small integer into a float** that travels through a
  float buffer field or interpolant: it is a denormal, and GPUs flush those
  to zero. The effect index rides in `gpu_particle_render` as a float *value*.
- **Every fragment stage must read every vertex output.** SDL_GPU's D3D12
  path links stages by interpolant layout; an output one fragment stage drops
  makes pipeline creation fail ("parameter is incorrect").
- **`Load()` of a depth texture reads 0** on that path; sample it instead.
- Pair texture N with sampler N, even when one sampler would do.

## Not done yet

- Bloom (Colour roadmap), which makes HDR emission read as glow.
- A GPU stats readback (alive count) for the Particles tab.
- Particle light occlusion.
