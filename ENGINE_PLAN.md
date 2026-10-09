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
`--frames`, `--fixed-frame`, `--screenshot`, `--replay` and `--bench`, and is
deterministic frame for frame. `scripts/check.ps1` runs it all.

---

## Status

| Area | State |
| --- | --- |
| Fixed 60 Hz timestep, clamped frame time, interpolation | **Done** - `app::run`, `previous_transform` |
| Renderer decoupled from the simulation | **Done** - `render_list`, `extract_render_list` |
| ECS | **Done, using EnTT** (replaces the hand-rolled sparse set first planned). Deferred destruction via `queue_destroy` |
| Renderer | **Done**: deferred G-buffer, indirect mesh draws, instanced sprites, point lights, pixel-art material, shader hot reload |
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
- [ ] Lane input in `input_state` (+ recording format version bump).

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
- [ ] Levels as files: a list of `{prefab, position, overrides}`, saved from
      what was placed in the editor.
- [ ] Level format. Cheap path: Tiled `.tmj` importer. Expensive path:
      in-engine editor - decide before committing.
- [ ] Tunables file, hot-reloaded like shaders.
- [ ] Handle generations so hot-reloaded assets invalidate safely.

### Phase 5 - Tooling

- [ ] Generic entity inspector driven by `LUMI_COMPONENT_LIST`.
- [ ] Collider and lane overlay.
- [ ] Frame-time and per-system graphs from the `--bench` timings.
- [ ] In-game record/replay controls (the file format already exists).

---

## Open decisions

1. **Level tooling**: Tiled importer vs in-engine editor. *Affects Phase 4.*
2. **Networking or rollback later?** If yes, tighten determinism now (strict
   float discipline, input-only state). Replays are already deterministic on
   one machine and build; cross-machine is not guaranteed. *Affects 1-3.*
3. **Art direction**: cardboard/diorama boxes vs sprite-heavy. Decides how
   much goes into the mesh path vs the sprite path.
