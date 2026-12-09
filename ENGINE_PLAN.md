# Lumi engine plan

A data-oriented, ECS-based engine for a 2.5D depth-lane side-scroller (see
`ideas/side-scroller-ideas.md`). This file is the roadmap: why the engine is
shaped the way it is, what is done, and what comes next. How to work in the
code - commands, type rules, naming - is in `CLAUDE.md`; step-by-step changes
are in `docs/recipes.md`.

---

## Guiding principles

Everything below follows from these. They are also what keeps the engine
fast to run and safe for an AI agent (or a person new to it) to change.

### 1. Data drives *content*. Code drives *behavior*.

| Belongs in data | Belongs in C++ |
| --- | --- |
| Prefabs (which components, initial values) | Systems, all of them |
| Tunables (gravity, jump_speed, lane swap time) | Collision, state machines |
| Level layout, spawn tables | Anything with branching logic |
| Animation clips, sprite atlases, palettes | |

Behavior variation comes from **component composition**, not scripts: an
entity that hurts you has `hazard`, one that follows a path has
`path_follow`. When genuinely new behavior is needed, write a system and keep
the compiler and debugger on your side.

### 2. One way to do each thing, written down

Every type is one of a few kinds (component, data packet, GPU-shared block,
enum table, handle, system, owner) and each kind has one shape - see
"Type rules" in `CLAUDE.md`. Every list that must stay in sync with code has
exactly one home: components in `LUMI_COMPONENT_LIST`, step order in
`SIM_SCHEDULE`, pipelines as `pipeline_recipe`s, layers in
`scripts/check_layers.py`. An agent asked to "add X" follows a recipe instead
of searching the codebase.

### 3. Owners are RAII classes; everything else is plain data

GPU, window and library resources live in move-only classes built by
`create()` (returns `std::optional`, no exceptions) with RAII members and the
rule of zero. Components, render lists and shared GPU structs are aggregates.
Systems are free functions over the world, run from one table.

### 4. Nothing allocates per frame; nothing is virtual on the hot path

Capacities are fixed at startup and containers are reused. A test fails on
any heap allocation in a simulation step or render-list extraction.

### 5. Dependencies point down only

`render` never includes `sim`, `sim` never includes SDL. They meet at
`render_list`, which is pure data. Separate CMake libraries plus
`check_layers.py` turn a violation into a failed build.

### 6. Every change can be verified without a person

Unit tests run headless in under a second. The game runs unattended with
`--frames`, `--fixed-frame`, `--screenshot`, `--replay`, `--bench` and
`--validate`, and is deterministic frame for frame. `scripts/check.ps1` runs
it all, including a reference-image comparison (`scripts/golden.ps1`).

---

## Status

| Area | State |
| --- | --- |
| Fixed 60 Hz timestep, clamped frame time, interpolation | **Done** - `app::run`, `previous_transform` |
| Renderer decoupled from the simulation | **Done** - `render_list`, `extract_render_list` |
| ECS | **Done, using EnTT** (replaces the hand-rolled sparse set first planned). Deferred destruction via `queue_destroy` |
| GPU backend | **Done**: Vulkan 1.3 on vulkan-hpp RAII + VMA, replacing SDL_GPU (see `docs/vulkan_migration.md`): bindless binding model (one global descriptor set, 16 uniform blocks per stage), timeline-based deferred destruction, offscreen hidden runs, validation + sync validation in `check.ps1`, dependency-tracked SPIR-V cache. 6x faster frames than SDL_GPU on `--bench`. Shaders compile with Slang (the existing HLSL; same images and GPU time as DXC). Next: Slang modules (`docs/vulkan_migration.md` §4, S2) |
| Profiling | **Done**: GPU timestamp zones per pass, CPU zones per frame phase and system, profiler window (F2) with graphs, flame charts and Vulkan counters, `gpu_ms` in `--bench` |
| Renderer | **Done**: deferred G-buffer, indirect mesh draws, instanced sprites, point lights, sun with cascaded shadow maps, procedural sky, pixel-art material, shader hot reload |
| Particles | **Done**: GPU compute particles (emit, simulate, collision, sub-emitters, force fields, deterministic scan-built lists, bitonic alpha sort), particle light volume, solid/alpha/additive, `.particle` files and the Particles tab - see `docs/particles.md`. Next: bloom, a GPU stats readback |
| Volumetric smoke | **Done**: camera-anchored fluid grid (obstacles, movers, expansion, vorticity, force fields), per-cell sun/sky/local light with bounces, raymarched with detail noise, smoke shadows on the scene, blasts and shot tunnels, pixel-art look - see `docs/volumetric_smoke.md`. Next: sparse bricks if `--bench` asks, sim-side concealment if gameplay asks |
| Colour | **Done**: correct sRGB/linear pipeline, HDR scene target, post pass with exposure, AgX (base/golden/punchy), OKLab palette snap with world-anchored dither, banding dither. Next: colour-grading LUT, bloom, more curves (PBR Neutral) |
| Entities | Player, boxes, sprites with animation, lights. Missing: lanes, hazards, health, lifetime |
| Collision | AABB against static solids, bounds clamp, grounded. Missing: lane filter, triggers, one-way, swept |
| Assets | Fixed pools with strong handles. Missing: generations for safe hot reload |
| Tooling | ImGui overlay, light editor with gizmos, G-buffer views |
| Engine structure | **Done**: layered CMake targets, RAII owners, type rules, schedule table, component list |
| Verification | **Done**: doctest suite incl. zero-allocation test, layer check, clang-tidy naming, run mode with screenshots, replay and bench |

---

## Next

Each phase leaves the engine building, `check.ps1` green, and the game
running. There is never a "big rewrite" branch.

### Phase 1 - Gameplay feel

- [ ] Coyote time and jump buffering (`kinematic` gains timers; tests for both).
- [ ] Acceleration and friction instead of setting horizontal speed outright.
- [ ] Variable jump height from `jump_held`.
- [ ] Golden-image check: `tests/golden/*.png` plus a tolerance compare in
      `check.ps1`, recorded from scripted replays.

### Phase 2 - Depth lanes (the signature mechanic)

- [ ] `lane` component `{current, target, t}` and a `lane_switch_system` with
      a visual lerp between z positions.
- [ ] Lane filter in collision: entities only collide on the same lane.
- [x] Action-based input (`docs/input.md`): bindings file, contexts, named
      recordings, so lane actions need no format bump.
- [ ] Lane input: `lane_in` / `lane_out` are bound; a system reads them.

### Phase 3 - Collision

- [ ] Broadphase (sorted sweep on x or a uniform grid) once solids number in
      the hundreds - measure with `--bench` first.
- [ ] Collider flags: solid / trigger / one-way.
- [ ] Trigger events into a fixed-size event queue in `world`, read by
      reaction systems (`hazard`, `pickup`, `damage`).
- [ ] Swept resolution against the bounded per-step distance.

### Phase 4 - Data-driven content

Deliberately after the components settle; a format designed before knowing
the components is guaranteed rework.

- [x] Prefabs (`sim/prefab.hpp`): a slot per component plus a presence mask,
      generated from `LUMI_COMPONENT_LIST`; `prefab_library` in `world`;
      `spawn_prefab(world&, prefab_handle, float3 position)`. The demo level
      and the `spawn_*` helpers go through it.
- [x] Prefab files (`sim/prefab_io.hpp`): `assets/prefabs/**/*.prefab`, text,
      driven by per-component field tables (`sim/component_fields.hpp`);
      assets by name through `prefab_asset_names`. Editor: Prefabs tab
      (browse, create, edit, save, spawn, place with a gizmo).
- [ ] Prefab `base =` inheritance, flattened at load.
- [x] Levels as files (`sim/scene_io.hpp`, `assets/scenes/*.scene`): every
      entity's components in full plus a `prefab_link` naming its prefab,
      saved from the editor (Ctrl+S) and loaded with File > Open or
      `--scene`. Not overrides: a scene does not change when its prefabs do.
- [x] In-engine level editor (`editor/scene_editor.cpp`): hierarchy,
      inspector, drag-and-drop prefab placement against surfaces, move and
      resize gizmos with grid snap, duplicate/copy/paste/delete, undo/redo
      by world snapshots (`sim/edit_history.hpp`).
- [x] Level format: decided for the in-engine editor and `.scene` files
      (above); a Tiled importer would now be one more way to fill a scene.
- [ ] Tunables file, hot-reloaded like shaders.
- [ ] Handle generations so hot-reloaded assets invalidate safely.

### Phase 5 - Tooling

- [x] Generic entity inspector driven by `LUMI_COMPONENT_LIST`
      (`editor/entity_inspector.cpp`, `editor/component_widgets.cpp`).
- [ ] Multi-selection and box select in the level editor.
- [ ] Collider and lane overlay.
- [ ] Frame-time and per-system graphs from the `--bench` timings.
- [ ] In-game record/replay controls (the file format already exists).

### Phase 6 - Rendering

- [ ] Cached level shadow map. The game camera is orthographic, so cascades
      buy it little: every view depth wants the same texel density. The whole
      level (~2400 units wide) fits one ~4096x2048 map at one texel per
      screen pixel. Render static casters into it once - at load, and again
      only when the sun or a static caster changes - then each frame draw
      just the dynamic casters (player, moving objects) into a small map
      around the camera and take the min of the two lookups. Near-zero
      per-frame shadow cost and no cascade seams. Keep the current cascades
      (`core/shadow_cascades.hpp`) for the free camera's perspective view.
      Needs: a static/dynamic flag on draws in `render_list` (extraction
      knows which entities have `velocity`), an invalidation rule for the
      cache, and a test that a static-only edit re-renders it. Measure with
      `--bench --cascades 0` vs `2` before and after.

### Phase 7 - GPU particles

Design: `docs/particles.md`. Particle state lives only on the GPU (compute
emit/simulate, indirect draws); the sim only decides spawn counts, so it stays
deterministic and testable headless. Every property is one track shape
(range x two curves x per-particle random). Emissive particles light the
scene through a camera-anchored light volume resolved to L1 SH, so each
pixel's cost does not depend on particle count.

- [x] Pool, dead/alive lists, emit, simulate, additive indirect draw;
      `particle_emitter` component + `particle_emitter_system`; indirect
      dispatch/draw wrappers in the GPU backend.
- [x] Tracks: baked curves, `assets/particles/*.particle`, Particles tab
      with live rebake.
- [x] Shapes, forces, curl noise, lane lock, pixel snap.
- [x] Light volume (fixed-point injection, SH resolve) in composite, plus the
      Particle light and overdraw G-buffer views.
- [x] Alpha blend with deterministic sort, lit particles, soft fade.
- [x] Depth-buffer collision, sub-emitters, solid G-buffer particles, shadow
      casting.
- [x] Two `--fixed-frame` screenshots byte-identical; cost measured with
      `--bench` (per-pass GPU times now in its `gpu_ms` and the profiler).
- [ ] Bloom (Colour), so HDR emission reads as glow.
- [ ] Alive-count readback for the Particles tab.

### Phase 8 - Volumetric smoke

Design: `docs/volumetric_smoke.md`. Thick, CS2-style smoke as a raymarched
3D density field in one camera-anchored, scrolling domain. A small
incompressible fluid makes it fill space, flow around colliders and part
around movers. Light is cached per voxel (sun and sky transmittance, plus a
bounce grid where each bounce loses `1 - albedo`). Particles stay the
authoring tool: `blend = volume` particles are invisible brushes that inject
into the field.

- [x] 8a. Spike (3D storage textures on D3D12), domain, volume brushes,
      advection + buoyancy, sun/sky light, half-res march and resolve.
- [x] 8b. Obstacles, pressure solve, expansion, confinement, movers, force
      fields.
- [x] 8c. Local lights, particle light, bounce grid, phase/octaves/powder,
      smoke shadows in composite, particles dimmed by smoke in front.
- [x] 8d. Detail noise, flow noise, edge remap, carve, pixel-art look.
- [x] 8e. Blast and shot impulses (editor buttons in the Particles tab).
- [ ] 8f. Brick-sparse simulation, tile-local Jacobi - only if `--bench`
      says so.

---

## Open decisions

1. **Level tooling**: decided - in-engine editor and `.scene` files (Phase 4).
2. **Networking or rollback later?** If yes, tighten determinism now (strict
   float discipline, input-only state). Replays are already deterministic on
   one machine and build; cross-machine is not guaranteed. *Affects 1-3.*
3. **Art direction**: cardboard/diorama boxes vs sprite-heavy. Decides how
   much goes into the mesh path vs the sprite path.
4. **Particles**: light volume Z slices are uniform (48 units) until Phase 2
   defines lanes; pixel snap is per effect, off by default. *Affects Phase 2.*
