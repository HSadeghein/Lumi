# Recipes

Each recipe lists every file a change touches, in the order to touch them.
If a recipe sends you somewhere it no longer matches, fix the recipe in the
same change. Finish every recipe with `pwsh scripts/check.ps1`.

---

## Add a component

1. `src/sim/components.hpp` - define the struct: plain data, default member
   initializers, a comment saying what it means and which systems use it.
2. Same file - add `X(your_component)` to `LUMI_COMPONENT_LIST`. The build
   then fails if the struct is not plain data.
3. `src/sim/component_fields.cpp` - a `fields_of` overload listing its
   authored fields with `LUMI_FIELD` (leave out runtime state). The build
   fails without one. Prefab and scene files, the Prefabs tab, the
   Inspector, the Hierarchy and undo then read, write, edit and track it
   with no other change. A field of a type `field_type` lacks
   needs a new value there (its header comment lists the files).
4. Attach it: `prefab_set<your_component>(p)` on the prefab that should
   have it (prefabs get a slot for every listed component automatically), a
   `set_*` helper in `src/sim/world.hpp/.cpp`, or
   `w.registry.emplace<your_component>(entity, ...)`. If it is runtime state
   rather than an authored value, reset it in `spawn_prefab`
   (`src/sim/prefab.cpp`) like `kinematic`.
5. If it affects drawing: read it in `src/sim/extract_render_list.cpp` and
   write the result into the `render_list`. The renderer never reads
   components.
6. `tests/` - a case that spawns an entity with it and checks the systems
   that use it.

## Add a system

1. `src/sim/systems.hpp` - declare `void name_system(world& w, const
   step_context& step);` with a comment saying what it reads and writes.
2. `src/sim/systems.cpp` - implement it. Iterate with
   `w.registry.view<...>()`. Never `registry.destroy()` inside a view: use
   `queue_destroy(w, entity)`. Need scratch memory? Add a reserved container
   to `world` (like `solid_scratch`) instead of a local.
3. `src/sim/schedule.cpp` - add `{"name", name_system}` to `SIM_SCHEDULE` at
   the point in the step where its inputs are ready.
4. `tests/test_systems.cpp` - simulate a few steps, check the result. The
   zero-allocation test covers it automatically.
5. `TestSDL --bench --frames 600 --fixed-frame --hidden` - its cost appears
   under `system_ms_per_step`.

## Add a game action

1. `src/input/action.hpp` - a value in `game_action` (or `game_axis`) and
   its name in `GAME_ACTION_NAMES` (`GAME_AXIS_NAMES`).
2. `assets/input/default.bindings` - a line under `[gameplay]`, e.g.
   `dash = key:LShift, pad:east`.
3. Read it in a system with `action_pressed` / `action_held` /
   `action_released` / `action_axis` on `step.actions`, and add a test
   (`test::jumping()` / `test::moving()` in `tests/test_world.hpp` build
   frames). Recordings map actions by name, so old ones still replay.

An app action (per frame, never recorded: camera, tools) is the same with
`app_action` / `APP_ACTION_NAMES`, a line under `[app]` or `[free_camera]`,
and `app_pressed` / `app_held` on `app::m_app_actions`. Design and rules:
`docs/input.md`.

## Add a prefab

In game, from the scene: build the entity (Create menu, Inspector), then drag
it from the **Hierarchy** onto the **Prefabs** window, or type a name in the
Inspector and **Save as prefab**. **Apply to prefab** writes an edited
instance back into its prefab's file; **Revert to prefab** undoes the edits.
In the **Prefabs** tab of the tools window (F1, or double-click a prefab in
the palette): type a name, then **New prefab** (in the picked folder), add
components and edit fields, then **Save**, which writes
`assets/prefabs/<folder>/<name>.prefab`. **Spawn** places the prefab as shown
beside the player, saved or not. Every prefab file is loaded at startup, so
it can be dragged from the Prefabs window into the scene. By hand: write the
text file (the format is at the top of `src/sim/prefab_io.hpp`).
`tests/test_prefab_io.cpp` loads every shipped `.prefab`, so a component
change that breaks one fails `check.ps1`.

## Build a level in the editor

Run `TestSDL` (it opens in Edit mode, F3 toggles the editor windows):

1. Drag prefabs from the **Prefabs** window into the scene: each lands
   against the surface under the mouse (on the floor, against a wall), or on
   the player's depth plane over empty space. **Create** adds boxes, lights,
   particle emitters and force fields at the middle of the view.
2. Select by clicking (or in the **Hierarchy**; double-click frames it), move
   with the gizmo (T), resize boxes (R), snap to the grid (G; Ctrl inverts
   while dragging), edit values in the **Inspector**. Ctrl+D duplicates next
   to the original, which tiles platforms; Ctrl+Z undoes anything.
3. **Ctrl+S** saves `assets/scenes/<name>.scene`; F5 plays it, Shift+F5
   resets. File > Open loads a scene, `TestSDL --scene <name>` starts in one.

The format is at the top of `src/sim/scene_io.hpp`: each entity's components
in full (prefab file syntax) plus its position, so editing a prefab later
does not change scenes made with it. `tests/test_scene_io.cpp` loads every
shipped `.scene`. `demo.scene` is the code-built demo level saved with
`--save-scene`; the game still starts in `demo_level.cpp` without `--scene`.

## Add level content (boxes, lights, the player)

`src/app/demo_level.cpp` - constants at the top. A new kind of entity is a
prefab: build it with `prefab_set<T>` (or start from `make_box_prefab` /
`make_player_prefab` / `make_light_prefab` in `sim/world.hpp`) and register it
in `register_demo_prefabs`. Placing one is `spawn_prefab(w, handle,
position)` in `spawn_demo_level`; per-instance differences are written onto
the spawned entity (see `spawn_scenery`). Positions are a box's min corner,
in world units (one unit = one screen pixel with the fixed camera). A solid
ledge taller than the jump apex (~97 units) blocks the player completely.

## Add a light type

The checklist lives with the enum, in `src/core/light_type.hpp`:

1. A value in `light_type` plus its name in `LIGHT_TYPE_NAMES`, bump
   `LIGHT_TYPE_COUNT`.
2. The matching `LIGHT_TYPE_*` constant in `src/shared/light_constants.h`, and
   a `static_assert` next to the existing one at the top of
   `src/render/renderer.cpp`.
3. An `evaluate_*_light` function and its case in `evaluate_light`, in
   `src/shared/lighting.h`.
4. If it needs fields `gpu_light` lacks: pack them in `make_gpu_light`
   (`renderer.cpp`) and edit them in `src/editor/light_editor.cpp`.

## Add a surface material

1. `src/core/surface_material.hpp` - a value, with a comment on how it
   looks, and its name in `SURFACE_MATERIAL_NAMES` (bump the count).
2. `src/shared/material_ids.h` - a `MATERIAL_ID_*` constant.
3. `src/render/renderer.cpp` - its case in `box_material_id`.
4. `assets/shaders/geometry/mesh.hlsl` (albedo) and `assets/shaders/lighting/composite.hlsl`
   (lighting) - the branches on the new id. Press **Y** in game to reload.

## Add a tonemap operator

The checklist lives with the enum, in `src/core/tonemap_operator.hpp`:

1. A value in `tonemap_operator` plus its name in `TONEMAP_OPERATOR_NAMES`
   (that name is also what `--tonemap` accepts), bump
   `TONEMAP_OPERATOR_COUNT`.
2. The matching `TONEMAP_*` constant in `src/shared/post_constants.h`, and a
   `static_assert` next to the existing ones at the top of
   `src/render/renderer.cpp` (update the count assert's number).
3. Its curve and its case in `apply_tonemap`, in `src/shared/tonemap.h`. It
   takes exposed linear HDR and returns linear 0..1; the post pass encodes
   to sRGB afterwards. Press **Y** in game to reload.
4. Compare: `TestSDL --frames 120 --fixed-frame --hidden --tonemap NAME
   --exposure 2 --screenshot out.png` against `--tonemap agx`.

## Add a snap palette

Drop `name.hex` into `art/palettes/` - Lospec's ".hex" export, one RRGGBB
per line, `;` comments allowed, at most 64 colours. It is loaded at startup,
listed in the tools window's Look tab, and selectable with
`--palette name`. No code changes.

## Add a GPU-shared constant block

1. `src/shared/your_constants.h` - include `shader_shared.h`; only
   float/uint vector members; pad to 16-byte rows. Use the
   `LUMI_*_BUFFER` macros from `shader_shared.h` to declare it in HLSL.
2. `tests/test_shared_layout.cpp` - include it and add a
   `static_assert(GPU_LAYOUT_OK<your_constants>)`.
3. The `.hlsl` that reads it: `#include "your_constants.h"` (no `shared/`
   prefix; the directory is the shader include path).
4. `src/render/renderer.cpp` - push it (`push_*_uniform_data`, the slot is
   the one its `LUMI_*_CONSTANT_BUFFER` declares; up to
   `GPU_MAX_UNIFORM_SLOTS` per stage) or upload it through `frame_state`.
   Nothing else to update: the binding model is bindless, every pipeline
   shares one layout.

## Add a render pipeline

1. `assets/shaders/name.hlsl` with `vertex_main` / `fragment_main`.
2. `src/render/renderer.cpp`:
   - a `create_name_pipeline(vulkan_backend&, const target_formats&,
     vk_shader*, vk_shader*)` filling a `gpu_graphics_pipeline_desc`
     (`target_gbuffer` for a geometry pass, `target_shadow_map` for a
     shadow caster, `create_fullscreen_pipeline` for a full-screen pass);
   - a `constexpr pipeline_recipe NAME_PIPELINE{"name",
     vertex_stage(FILE), fragment_stage(FILE), &create_name_pipeline}` -
     no resource counts: the shader declares its resources by slot with
     the `LUMI_*` macros and every pipeline shares the bindless layout;
   - one line for it in `renderer::for_each_pipeline`, which builds and
     hot-reloads every pipeline;
   - its binds and draw in `renderer::draw`, inside a
     `gpu_zone zone(backend, cmd_buf, "Name");` so the profiler shows it.
3. `src/render/renderer.hpp` - `gpu_graphics_pipeline m_name_pipeline;` and
   `pipeline_shaders m_name_shaders;`.
4. Check: `TestSDL --frames 30 --hidden --validate --screenshot out.png`
   (exit 0, no validation errors), then `pwsh scripts/golden.ps1`.

## Profile a new pass or phase

- GPU: wrap its commands in `gpu_zone zone(backend, cmd, "Name");`
  (`render/vulkan_backend.hpp`). Zones nest and may span passes; the name
  must be a string literal. It shows in the profiler (F2) and in `--bench`'s
  `gpu_ms`.
- CPU: `profiler_scope zone(prof, "Name");` (`core/profiler.hpp`) inside
  `app::run` or anything it passes the `profiler&` to.

## Add per-frame GPU data (a new stream like sprites or lights)

1. `src/render/frame_state.hpp` - a `*_list` packet struct (`upload_span` +
   count), a capacity in `frame_config`, and a `gpu_buffer` member.
2. `src/render/frame_state.cpp` - size it in `create`, add its bytes to the
   arena size, allocate it in `begin`, copy it in `upload`.
3. Write into it in `renderer::draw`. Respect the capacity and log when it
   overflows, as the existing lists do.

## Add an asset type

1. `src/assets/name_data.hpp/.cpp` - a class holding the decoded CPU data.
2. `src/core/handles.hpp` - `using name_handle = handle<struct name_tag>;`.
3. `src/assets/assets.hpp/.cpp` - `MAX_NAMES`, the pool arrays, and
   `load_name` / `get_name` / `unload_name` following the texture ones.
4. If the GPU needs it: an upload-on-first-use `get_or_upload_name` in
   `src/render/render_resources.hpp/.cpp` storing an RAII `gpu_*` member.

## Add an owner class (anything holding a resource)

Copy the shape from `src/render/gbuffer.hpp` (and CLAUDE.md, "Owner classes"):
private constructor, `static std::optional<T> create(...)`, RAII members,
no destructor. Pass `vulkan_backend&` into methods instead of storing it. Add
the `.cpp` to its layer's library in `CMakeLists.txt`. If the app owns it,
add a member to `app` in dependency order and build it in `app::create`.

## Add an editor panel

1. `src/editor/name_editor.hpp/.cpp` - a class with
   `void draw(world& w, const camera& cam);` that calls ImGui directly
   (model: `light_editor`). Keep UI state in members.
2. `CMakeLists.txt` - add the `.cpp` to `lumi_editor`.
3. `src/app/app.hpp` - a member; `src/app/app.cpp` - call `draw` next to
   `m_light_editor.draw` (between `begin_frame` and `draw`).

## Add a particle effect

In game: the **Particles** tab of the tools window (F1). Pick an effect,
type a name, **New from selected**, edit (every field has a tooltip; tracks
open into curve and gradient editors), **Place emitter** to try it where the
camera looks, then **Save**, which writes `assets/particles/<name>.particle`.
By hand: write the file (the format is at the top of
`src/assets/particle_effect_io.hpp`). Put it in the level with
`spawn_particle_emitter(w, position, asset_store.find_particle_effect(name))`
(see `DEMO_EMITTERS` in `src/app/demo_level.cpp`), or add a
`particle_emitter` component to a prefab. `tests/test_particles.cpp` loads
every shipped effect. How it all works: `docs/particles.md`.

## Add a particle shape, blend, orientation, sprite shape, collision mode or force field type

The checklist lives with the enums, in `src/core/particle_effect.hpp`:

1. The value, its name in the `*_NAMES` table, the count.
2. The matching constant in `src/shared/particle_constants.h`, and the
   `static_assert` at the top of `src/render/particle_system.cpp`.
3. Its case in the shader that switches on it (listed in the header comment).
4. The file format and the editor pick the name up from the table.

## Add a particle effect field

1. `src/core/particle_effect.hpp` - the field in `particle_effect`, with a
   default and a comment.
2. `src/assets/particle_effect_io.cpp` - a line in `FIELDS` (group and help
   text): the file format and the editor both read that table.
3. If the GPU needs it: a place in `gpu_effect_params`
   (`src/shared/particle_constants.h`), filled in `bake_effect`
   (`src/render/particle_system.cpp`), read in the kernel or draw shader.

## Add a particle compute kernel

1. `assets/shaders/particles/simulate/name.hlsl` (or `particles/lists/`
   for list building) with a `main` entry: one file per kernel, resources
   declared by slot with the `LUMI_COMPUTE_*` macros
   (`src/shared/shader_shared.h`).
2. `src/render/particle_system.cpp` - a `kernel_id` value and its file in
   `KERNEL_FILES` (bump `KERNEL_ID_COUNT` and `KERNEL_COUNT`), and its
   compute pass in `simulate`: a new pass whenever it reads what an earlier
   dispatch wrote (passes are where the barriers go). Press **Y** in game to
   reload. `--validate` reports a missing pass as a synchronization error.

## Add volumetric smoke to a level

1. An effect with `blend = volume` and its `volume.*` fields (density, heat,
   expansion, soot, half-life, transfer, follow) - start from
   `assets/particles/smoke_grenade.particle` (a burst that fills a space) or
   `torch_smoke_volume.particle` (a steady rising plume). The Particles tab
   edits them live; the Look tab's *Volumetric smoke* section tunes the
   medium, lighting and quality for every smoke at once.
2. Spawn an emitter of it like any effect, or make it a sub-emitter (a
   grenade is a solid particle whose `on_death` is the volume burst).
3. What the smoke flows around: every solid collider already blocks it. Give
   anything else `smoke_interaction` (`blocks`, `push`, `carve_padding`,
   `reveal`).
4. Draughts: a `particle_force_field` on layer 2 pushes only the smoke
   (`smoke_settings::field_mask`).
5. Gameplay: `queue_smoke_impulse(w, {blast or shot, ...})`.
6. Check: `--view 9` (density) and `--view 10` (light) show the smoke alone;
   two `--fixed-frame` screenshots must be byte-identical.

## Add a smoke compute kernel

As a particle kernel, in `src/render/smoke_system.cpp` (`kernel_id`,
`KERNEL_FILES`, `KERNEL_COUNT`), with its pass in `simulate`, `light` or
`march`. Never read a texture the same pass writes: ping-pong through a
sampler, as every field does. Shared helpers are in `src/shared/smoke_sim.h`.

## Add a command-line flag

`src/app/app_options.hpp` (field + comment), `src/app/app_options.cpp`
(parsing + `USAGE`), use it in `src/app/app.cpp`, and add it to the table in
`CLAUDE.md`.

## Add a test

Add cases to the matching `tests/test_*.cpp`; build a world with
`test::make_level` from `tests/test_world.hpp`. A new file must be added to
`lumi_tests` in `CMakeLists.txt`. Tests may only use the GPU-free layers.

## Add a source directory (a new layer)

1. `CMakeLists.txt` - a library target that links only the layers below it.
2. `scripts/check_layers.py` - its row in `ALLOWED` (and `FORBIDDEN_EXTERNAL`
   if it must stay free of SDL/EnTT/ImGui).
3. The layer table in `CLAUDE.md`.
