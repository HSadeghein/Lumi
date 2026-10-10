# Lumi engine

C++20 engine for a 2.5D depth-lane side-scroller: SDL3 GPU (deferred G-buffer
renderer, HLSL compiled at runtime through SDL_shadercross), EnTT for entities,
Dear ImGui for tools. Two goals rule every change: **fast to run** (nothing
allocates per frame, no virtual calls on the hot path) and **fast to edit**
(one obvious place for each kind of change, a check that proves it works).

Roadmap: `ENGINE_PLAN.md`. Step-by-step "how do I add X": `docs/recipes.md`.

## Commands

```
pwsh scripts/check.ps1           # build, tests, layer check, lint, format, smoke run
pwsh scripts/check.ps1 -Fast     # build + tests + layer check only
pwsh scripts/check.ps1 -Fix      # clang-format everything, then check
```
`check.ps1` sets up the MSVC environment itself. Building by hand needs a VS
developer shell: `cmake --build build`, `ctest --test-dir build`,
`build/lumi_tests.exe -tc="*jump*"` for one test. First-time setup of the
prebuilt SDL deps: `pwsh scripts/build_deps.ps1` (see `good-to-know.txt`).

### Running the game unattended

`build/TestSDL.exe` takes flags so a change can be verified without a person:

| Flag | Effect |
|---|---|
| `--frames N` | exit after N frames, exit code 0 on success |
| `--fixed-frame` | one simulation step per frame: identical output every run |
| `--hidden` | no visible window |
| `--screenshot F.png` | write the last frame (scene only, no ImGui) - needs `--frames` |
| `--replay F` / `--record F` | drive the sim from / save per-step input |
| `--bench` | print one JSON line of average ms per frame, pass and system |
| `--tonemap none\|agx`, `--look base\|golden\|punchy`, `--exposure EV` | tonemap choices |
| `--palette NAME` | snap to `art/palettes/NAME.hex` |
| `--cascades N` | sun shadow cascades, 0 (off) to 4 |
| `--view N` | start in G-buffer debug view N (7 particle light, 8 particle overdraw, 9-12 smoke density / light / obstacles / velocity) |
| `--no-smoke` | volumetric smoke off, to compare `--bench` with and without |

Scripted input: `python scripts/make_input_recording.py jump.lumiinput
"right:60 jump right:30"`, then `--replay jump.lumiinput`. Typical visual
check: `TestSDL --frames 120 --fixed-frame --hidden --screenshot out.png`,
then open the PNG. Exit codes: 1 init/replay failure, 2 screenshot failed,
3 recording not written, 64 bad command line.

## Layout and layers

Each directory is a CMake library and may only use the layers listed for it.
`scripts/check_layers.py` (a ctest) enforces this at the `#include` level.

| Dir | Target | May use | Holds |
|---|---|---|---|
| `core/` `shared/` `input/` | lumi_core | - | math, handles, enums, CPU/GPU shared structs, `input_state` |
| `assets/` | lumi_assets | core | CPU-side asset pools (textures, meshes, ...) |
| `sim/` | lumi_sim | core, EnTT, `render/render_list.hpp` | components, systems, schedule, render-list extraction. **No SDL.** |
| `render/` `platform/` | lumi_render | core, assets, SDL | GPU owners, renderer, ImGui overlay, SDL input/paths |
| `editor/` | lumi_editor | sim, render, assets, ImGui | in-game tools |
| `app/` | TestSDL | everything | `app` class (frame loop), `demo_level.cpp` (content), options |
| `tests/` | lumi_tests | core, assets, sim | doctest; headless, < 1 s |

The renderer never sees the world. `sim/extract_render_list.cpp` turns the
world into a `render_list` (pure data) and that is all `render/` receives.

In-game tools: **F1** toggles one tabbed Tools window (View, Look, Scene,
Prefabs, Particles; hidden by default). New panels are a tab in
`app::draw_tools`.

Frame (`app::run`): `pump_events` -> `simulate()` x N fixed 60 Hz steps ->
`extract_render_list` -> `renderer::begin_frame` -> editor UI ->
`extract_lighting` -> `extract_particles` -> `extract_smoke` ->
`renderer::draw`. Step order
lives in one table: `SIM_SCHEDULE` in `sim/schedule.cpp`.

GPU passes (`renderer::draw`): particle compute (`particle_*.hlsl`, owned by
`render/particle_system`: emit, simulate, light volume, the scan that builds
every particle list, alpha sort; design in `docs/particles.md`) -> smoke
simulation (`smoke_*.hlsl`, owned by `render/smoke_system`: obstacles,
forces, advection, pressure solve, medium; design in
`docs/volumetric_smoke.md`) -> shadow (`shadow.hlsl`, `shadow_sprite.hlsl`:
every caster into the sun's cascaded shadow atlas, culled per cascade) ->
smoke light (sun/sky transmittance, local light, bounces) ->
geometry (`mesh.hlsl`, `sprite.hlsl`, solid particles) into the G-buffer ->
composite (`composite.hlsl`: ambient, sun + shadow and smoke shadow, lights,
particle light volume, procedural sky in `sky.h`) into the linear HDR scene
target -> smoke march + resolve (`smoke_march.hlsl`, `smoke_resolve.hlsl`) ->
particles (`particle.hlsl`: alpha sorted, then additive, dimmed by the smoke
in front) -> post (`post.hlsl`: exposure, AgX tonemap, palette snap or banding
dither, sRGB encode) into the swapchain, ImGui on top. The colour pipeline -
what is sRGB, what is linear, where each conversion happens - is written down
once, at the top of `src/shared/color_space.h`.

## Type rules

Every type is exactly one of these kinds. The kind decides how it is written.

| Kind | Form | Rules |
|---|---|---|
| Component | aggregate `struct` in `sim/components.hpp` | default member initializers, no methods, no pointers/strings/containers, listed in `LUMI_COMPONENT_LIST` (the build static_asserts it is trivially copyable) |
| Data packet | aggregate `struct` | values passed between layers, no ownership: `render_list`, `input_state`, `frame_config`, `app_options` |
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
    [[nodiscard]] static std::optional<gbuffer> create(sdl_backend& backend,
                                                       Uint32 width, Uint32 height);
    [[nodiscard]] bool resize(sdl_backend& backend, Uint32 width, Uint32 height);
    SDL_GPUTexture*    albedo() const { return m_albedo.get(); }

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
  moves: `gpu_resource`, `sdl_backend`, `imgui_overlay`.
- **Owners never store a reference or pointer to another owner.** Pass
  `sdl_backend&` (and the like) into each call that needs it. Raw SDL handles
  of longer-lived objects (`SDL_GPUDevice*`) are fine to keep. This is what
  lets every owner be moved.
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
- Measure, don't guess: `TestSDL --bench --frames 600 --fixed-frame --hidden`.

## Naming (enforced by `.clang-tidy` and `.clang-format`)

- `snake_case` for types, functions, variables, members, files.
- `SCREAMING_SNAKE_CASE` for constants at namespace/class scope and macros.
  Never `kCamelCase`.
- `m_` prefix for private members of classes; public struct fields have none.
- `g_` prefix for the rare mutable global. Everything lives in `namespace lumi`
  except `app`.
- Comments explain *why* and what a reader can't see; match the existing
  density. Every type and public function gets one.

## Before you finish

1. `pwsh scripts/check.ps1` passes (all PASS).
2. New behavior has a test in `tests/` when it can run without a GPU.
3. A visual change was looked at: take a `--screenshot` and open it.
4. If you added a component, system, shared struct, pipeline or layer, the
   matching list was updated (see `docs/recipes.md`).

## Gotchas

- Shaders compile at runtime from `assets/shaders/*.hlsl`; **Y** hot-reloads
  them, **F** toggles the free camera. A shader that fails at startup makes
  `renderer::create` fail (exit code 1, error in the log).
- `src/shared/*.h` is also read by DXC: no C++-only syntax outside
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
- Shader pitfalls on the D3D12 path: every fragment stage must read every
  vertex output, never bit-cast a small integer into a float (denormals are
  flushed to zero), and sample depth textures rather than `Load()` them.
- Logs go to stderr; `--bench` JSON goes to stdout.
- Toolchain and dependency notes: `good-to-know.txt`.
