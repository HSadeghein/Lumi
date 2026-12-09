# Lumi engine

C++23 engine for a 2.5D depth-lane side-scroller: a Vulkan 1.3 deferred
G-buffer renderer on vulkan-hpp RAII + VMA (HLSL compiled to SPIR-V at runtime
by the Vulkan SDK's Slang, cached on disk), SDL3 for the window, input and the
Vulkan surface, EnTT for entities, Dear ImGui for tools. Two goals rule every change: **fast to run** (nothing
allocates per frame, no virtual calls on the hot path) and **fast to edit**
(one obvious place for each kind of change, a check that proves it works).

Roadmap: `ENGINE_PLAN.md`. Step-by-step "how do I add X": `docs/recipes.md`.

## Commands

```
pwsh scripts/check.ps1           # build, tests, layer check, lint, format,
                                 # validated smoke run, reference images
pwsh scripts/golden.ps1 -Save    # save this machine's reference images (once)
pwsh scripts/golden.ps1          # compare a build against them
pwsh scripts/check.ps1 -Fast     # build + tests + layer check only
pwsh scripts/check.ps1 -Fix      # clang-format everything, then check
```
`check.ps1` sets up the MSVC environment itself. Building by hand needs a VS
developer shell: `cmake --build build`, `ctest --test-dir build`,
`build/lumi_tests.exe -tc="*jump*"` for one test. First-time setup of the
prebuilt SDL deps: `pwsh scripts/build_deps.ps1` (see `good-to-know.txt`).
Needs the Vulkan SDK (`VULKAN_SDK`; 1.4.363 or newer, for Slang 2026.17) for
the headers, VMA and Slang.

### Running the game unattended

`build/lumi.exe` takes flags so a change can be verified without a person:

| Flag | Effect |
|---|---|
| `--frames N` | exit after N frames, exit code 0 on success |
| `--fixed-frame` | one simulation step per frame: identical output every run |
| `--hidden` | no visible window and no swapchain: frames render offscreen |
| `--screenshot F.png` | write the last frame (scene only, no ImGui) - needs `--frames` |
| `--screenshot-ui` | include the ImGui overlay in that screenshot |
| `--validate` | Vulkan validation + synchronization validation; any error exits 4 |
| `--profiler` | open the profiler window (F2) from the first frame |
| `--present vsync\|mailbox\|immediate` | swapchain present mode |
| `--replay F` / `--record F` | drive the sim from / save per-step input |
| `--bench` | print one JSON line of average ms per frame, system and GPU pass (`gpu_ms`) |
| `--tonemap none\|agx`, `--look base\|golden\|punchy`, `--exposure EV` | tonemap choices |
| `--palette NAME` | snap to `art/palettes/NAME.hex` |
| `--cascades N` | sun shadow cascades, 0 (off) to 4 |
| `--view N` | start in G-buffer debug view N (7 particle light, 8 particle overdraw, 9-12 smoke density / light / obstacles / velocity) |
| `--no-smoke` | volumetric smoke off, to compare `--bench` with and without |
| `--scene NAME` | load `assets/scenes/NAME.scene` (or a `.scene` path) instead of the demo level |
| `--save-scene F` | write the level, once built or loaded, to scene file F |

Scripted input: `python scripts/make_input_recording.py jump.lumiinput
"right:60 jump right:30"`, then `--replay jump.lumiinput`. Typical visual
check: `lumi --frames 120 --fixed-frame --hidden --screenshot out.png`,
then open the PNG. Exit codes: 1 init/replay failure, 2 screenshot failed,
3 recording not written, 4 Vulkan validation error (`--validate`), 64 bad
command line.

## Layout and layers

Each directory is a CMake library and may only use the layers listed for it.
`scripts/check_layers.py` (a ctest) enforces this at the `#include` level.

| Dir | Target | May use | Holds |
|---|---|---|---|
| `core/` `shared/` `input/` | lumi_core | - | math, handles, enums, CPU/GPU shared structs, action-based input (`docs/input.md`) |
| `assets/` | lumi_assets | core | CPU-side asset pools (textures, meshes, ...) |
| `sim/` | lumi_sim | core, EnTT, `render/render_list.hpp` | components, systems, schedule, render-list extraction. **No SDL.** |
| `render/` `platform/` | lumi_render | core, assets, SDL, Vulkan | GPU owners, renderer, ImGui overlay, SDL input/paths; `vk_*.cpp` + `vk_internal.hpp` are the Vulkan backend |
| `editor/` | lumi_editor | sim, render, assets, ImGui | in-game tools |
| `app/` | lumi | everything | `app` class (frame loop), `demo_level.cpp` (content in code), options |
| `tests/` | lumi_tests | core, assets, sim | doctest; headless, < 1 s |

The renderer never sees the world. `sim/extract_render_list.cpp` turns the
world into a `render_list` (pure data) and that is all `render/` receives.

Level editor (`editor/scene_editor.cpp`, Edit mode): a menu bar (File, Edit,
Create, View), a **Hierarchy** of every entity grouped by prefab or kind
(`scene_hierarchy`), an **Inspector** for the selected one
(`entity_inspector`), and the **Prefabs** palette (`prefab_browser`): drag a
prefab into the scene to place it, an entity onto the palette to make a
prefab. **F3** shows or hides them. Keys: T move / R resize gizmo, G grid
snap, Del, Ctrl+D/C/V, Ctrl+Z/Y (held, they repeat ever faster:
`core/key_repeat.hpp`; undo is whole-world snapshots, noticed by
`hash_world` - nothing has to report its edits; `sim/edit_history.hpp`),
Ctrl+S saves a scene file (`sim/scene_io.hpp`, `assets/scenes/`), Esc
deselects before it quits, and quitting with unsaved edits asks first.
View > Keyboard shortcuts lists them all.

In-game tools: **F1** toggles one tabbed Tools window (View, Look, Scene,
Prefabs, Particles, Profiler; hidden by default). New panels are a tab in
`app::draw_tools`. **F2** toggles the profiler as its own window
(`editor/profiler_panel.cpp`): CPU/GPU frame graphs, a flame chart of each
pass, per-zone last/avg/max with history, and the Vulkan counters and memory.
A new GPU pass gets a zone with `gpu_zone zone(backend, cmd, "Name");`, a CPU
phase with `profiler_scope zone(prof, "Name");` (`core/profiler.hpp`).

Frame (`app::run`): `pump_events` -> `simulate()` x N fixed 60 Hz steps ->
`extract_render_list` -> `renderer::begin_frame` -> editor UI ->
`extract_lighting` -> `extract_particles` -> `extract_smoke` ->
`renderer::draw`. Step order
lives in one table: `SIM_SCHEDULE` in `sim/schedule.cpp`.

GPU passes (`renderer::draw`): particle compute (`particles/simulate/`, `particles/lists/`, owned by
`render/particle_system`: emit, simulate, light volume, the scan that builds
every particle list, alpha sort; design in `docs/particles.md`) -> smoke
simulation (`smoke/simulate/`, owned by `render/smoke_system`: obstacles,
forces, advection, pressure solve, medium; design in
`docs/volumetric_smoke.md`) -> shadow (`shadow/mesh.hlsl`, `shadow/sprite.hlsl`:
every caster into the sun's cascaded shadow atlas, culled per cascade) ->
smoke light (sun/sky transmittance, local light, bounces) ->
geometry (`geometry/mesh.hlsl`, `geometry/sprite.hlsl`, solid particles) into the G-buffer ->
composite (`lighting/composite.hlsl`: ambient, sun + shadow and smoke shadow, lights,
particle light volume, procedural sky in `sky.h`) into the linear HDR scene
target -> smoke march + resolve (`smoke/render/march.hlsl`, `smoke/render/resolve.hlsl`) ->
particles (`particles/draw.hlsl`: alpha sorted, then additive, dimmed by the smoke
in front) -> post (`post/post.hlsl`: exposure, AgX tonemap, palette snap or banding
dither, sRGB encode) into the swapchain, ImGui on top. Shaders sit in
`assets/shaders/`, one folder per pass (`assets/shaders/README.md`). The
colour pipeline - what is sRGB, what is linear, where each conversion happens - is written down
once, at the top of `src/shared/color_space.h`.

## Type rules

Every type is exactly one of these kinds. The kind decides how it is written.

| Kind | Form | Rules |
|---|---|---|
| Component | aggregate `struct` in `sim/components.hpp` | default member initializers, no methods, no pointers/strings/containers, listed in `LUMI_COMPONENT_LIST` (the build static_asserts it is trivially copyable) |
| Data packet | aggregate `struct` | values passed between layers, no ownership: `render_list`, `action_frame`, `frame_config`, `app_options` |
| GPU-shared block | `struct` in `src/shared/*.h` | compiled by C++ *and* HLSL; only float/uint vector members, 16-byte rows; add it to `tests/test_shared_layout.cpp` |
| Enum + table | `enum class x : uint32_t`, `X_COUNT`, `X_NAMES[]` | a header comment lists every file a new value touches (see `core/light_type.hpp`) |
| Handle | `handle<TAG>` from `core/handles.hpp` | strong type, `.index` into a fixed pool, `.valid()`; never a bare `uint32_t` |
| System | `void name_system(world&, const step_context&)` | free function, one line in `SIM_SCHEDULE`; scratch memory lives in `world` |
| Owner | `class` with RAII | anything owning a GPU/OS/library resource or keeping invariants |

### Owner classes

```cpp
// What it owns, who owns it, how long it lives.
class gbuffer {
   public:
    // Fallible construction without exceptions: logs why, returns empty.
    [[nodiscard]] static std::optional<gbuffer> create(vulkan_backend& backend,
                                                       uint32_t width, uint32_t height);
    [[nodiscard]] bool resize(vulkan_backend& backend, uint32_t width, uint32_t height);
    vk_texture*        albedo() const { return m_albedo.get(); }

   private:
    gbuffer() = default;
    gpu_texture m_albedo;  // RAII member: no destructor needed
};
```

- Construct through `static std::optional<T> create(...)`; the constructor is
  private, so a half-built object cannot exist. No exceptions.
- **Rule of zero.** Members are RAII types (`gpu_buffer`, `gpu_texture`, ...
  from `render/gpu_resource.hpp`, `std::vector`, other owners), so the class
  writes no destructor, copy or move. Copy is implicitly deleted, move works.
  Only classes wrapping process-wide state write their own destructor and
  moves: `gpu_resource`, `vulkan_backend`, `imgui_overlay`.
- **Owners never store a reference or pointer to another owner.** Pass
  `vulkan_backend&` (and the like) into each call that needs it. Raw handles
  of longer-lived objects (`gpu_device*`, the backend's heap-allocated device
  state) are fine to keep. This is what lets every owner be moved.
- Releasing a GPU object (a `gpu_resource` going out of scope) is safe with
  frames in flight: the backend keeps it until the GPU timeline passes the
  last frame that could use it (`retire_raw` in `render/vk_device.cpp`).
- Members are declared in dependency order: C++ destroys in reverse, so the
  device (`app::m_backend`, declared first) outlives everything made from it.
- No `virtual` unless two real implementations exist today.

## Performance rules (hot path = `simulate()`, extraction, `renderer::draw`)

- Nothing allocates after warm-up. Capacities are fixed at startup
  (`frame_config`, `assets::MAX_*`, `MAX_PENDING_DESTROYS`); containers are
  reserved and `clear()`ed, never rebuilt. `tests/test_allocations.cpp` fails
  on any heap allocation in a step + extraction - fix the code, not the test.
- Prefer one preallocated flat array indexed by integer over per-object
  allocation, maps, or pointer chasing.
- No `std::function`, `std::string`, `std::map`/`unordered_map`, `virtual`, or
  exceptions in per-frame code. Strings are for load time and logging.
- Systems never create or destroy entities a view is iterating: use
  `queue_destroy(world, e)`; the queue is flushed at the end of each step.
- Measure, don't guess: `lumi --bench --frames 600 --fixed-frame --hidden`.

## Naming (enforced by `.clang-tidy` and `.clang-format`)

- `snake_case` for types, functions, variables, members, files.
- `SCREAMING_SNAKE_CASE` for constants at namespace/class scope and macros.
  Never `kCamelCase`.
- `m_` prefix for private members of classes; public struct fields have none.
- `g_` prefix for the rare mutable global. Everything lives in `namespace lumi`
  except `app`, and input (`src/input/` plus `platform/sdl_input`), which is in
  `lumi::input` so `binding_set`, `action_frame` and friends cannot clash with
  the Vulkan backend's bindings. Code outside it writes `input::action_frame`.
- Comments explain *why* and what a reader can't see; match the existing
  density. Every type and public function gets one.

## Before you finish

1. `pwsh scripts/check.ps1` passes (all PASS).
2. New behavior has a test in `tests/` when it can run without a GPU.
3. A visual change was looked at: take a `--screenshot` and open it.
4. If you added a component, system, shared struct, pipeline or layer, the
   matching list was updated (see `docs/recipes.md`).

## Gotchas

- Shaders compile at runtime from `assets/shaders/` (Slang to SPIR-V,
  `render/vk_shader_compiler.cpp`); **Y** hot-reloads them, **F** toggles the
  free camera. A shader that fails at startup makes `renderer::create` fail
  (exit code 1, error in the log). Compiled SPIR-V is cached in
  `build/shader_cache/` (outside the repo), one file per entry point, keyed
  by the hash of the shader and every header it includes, so a start only
  compiles what changed; deleting the folder just costs one cold start. The
  Vulkan pipeline cache is saved there too.
- Binding model: bindless. Every texture, sampler and storage buffer is
  written into one global descriptor set when it is created; all pipelines
  share one layout. Shaders declare resources by slot with the `LUMI_*`
  macros (`LUMI_FRAGMENT_TEXTURE2D(float4, Albedo, AlbedoSampler, 0)`,
  `LUMI_COMPUTE_RW_BUFFER(uint, Counters, 0)`, ... in
  `src/shared/shader_shared.h`), never with `register()` - a stray one fails
  shader creation. Slots are what the `bind_*` / `push_*_uniform_data` calls
  take, from 0 per kind and per stage; up to `GPU_MAX_UNIFORM_SLOTS` (16)
  uniform blocks per stage. Binding records heap indices; a draw whose
  bindings changed writes a small table into the frame's uniform ring.
  Shaders that carry their own indices use `LUMI_TEXTURE2D_HEAP` and
  `vulkan_backend::texture_index`.
- Synchronization is per resource (`barrier_batch` in
  `render/vk_commands.cpp`): each texture and buffer remembers its last use,
  a pass's writes (targets, compute storage textures/buffers, copy
  destinations) get a barrier only when needed, and go back to rest at pass
  end - readable everywhere, sampleable textures in `READ_ONLY_OPTIMAL` - so
  reads need none. Dispatches inside one compute pass are NOT ordered: a
  kernel that reads what another wrote gets its own pass. `--validate` (in
  `check.ps1`) turns on synchronization validation and fails the run on any
  error.
- Vulkan's clip space is y-down; `set_viewport` flips it with a negative
  height, so the matrices and shaders keep the D3D/SDL_GPU y-up convention.
  The swapchain is UNORM: `post/post.hlsl` encodes sRGB itself.
- `src/shared/*.h` is also read by Slang: no C++-only syntax outside
  `#ifdef __cplusplus`.
- Colours authored in code or picked in the editor are sRGB; never feed them
  to a shader without the renderer's `srgb_to_linear` (see `color_space.h`).
- The sun (direction, colour, shadows on/off) and the sky colours are scene
  data in `world::environment`, edited in the Scene tab; shadow quality is
  `shadow_settings` in the renderer, edited in the Look tab. Cascade fitting
  is pure math in `core/shadow_cascades.hpp` and unit-tested; the **Shadow
  cascades** G-buffer view shows which cascade shades each pixel.
- GPU particles live only on the GPU and advance by simulated time; the
  simulation only queues spawns (`particle_emitter_system`). Effects are
  `assets/particles/*.particle`, edited in the Particles tab.
- Volumetric smoke is made by `blend = volume` particles (invisible brushes,
  `volume.*` fields) and lives only on the GPU, in one grid that follows the
  game camera. Solid colliders block it, movers push it
  (`smoke_interaction`), gameplay disturbs it with `queue_smoke_impulse`;
  quality and look are `smoke_settings`, edited in the Look tab. HLSL
  reserved words bit us here: `point`, `sampler_state`, and the intrinsics
  `step` / `length` cannot be variable names.
- Shader habits from the old SDL_GPU D3D12 path, still worth keeping: every
  fragment stage reads every vertex output, never bit-cast a small integer
  into a float (denormals may be flushed to zero), and sample depth textures
  rather than `Load()` them.
- Input is actions, not keys (`docs/input.md`): `assets/input/default.bindings`
  maps controls to actions per context (`[app]`, `[free_camera]`,
  `[gameplay]`), a player override goes in `input.bindings` in SDL's pref
  dir. The sim sees only one `action_frame` per step (`step.actions`), which
  is also what `--record` saves; app actions (`app::m_app_actions`) drive the
  camera and tools and are never recorded. A missing default bindings file
  fails startup (exit code 1).
- Logs go to stderr; `--bench` JSON goes to stdout. Log with `log_info` /
  `log_warn` / `log_error` from `core/log.hpp` and a `std::format` string
  (`log_error("{} failed: {}", what, why)`), never `SDL_Log` or `fprintf`.
  Coloured when stderr is a terminal (`NO_COLOR` off, `FORCE_COLOR` on); SDL's
  own messages are forwarded into it (`render/vk_device.cpp`). Text that may
  exceed `LOG_FORMAT_BUFFER_BYTES` goes through `log_write`.
- Toolchain and dependency notes: `good-to-know.txt`.
