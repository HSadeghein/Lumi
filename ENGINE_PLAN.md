# Engine Reorganization Plan

A data-oriented, ECS-based 2D engine for a depth-lane side-scroller.

**Status of current code:** `src/game/game.cpp` and the box-rendering path are a
*throwaway test bed* — they exist to prove the SDL3 GPU backend works. Nothing in
this plan requires changing that gameplay logic. The work here is restructuring
the engine around it; the test game keeps running (or gets deleted) on its own
schedule.

---

## Guiding principles

These are the rules that keep the design from rotting. Everything below is
downstream of them.

### 1. Data drives *content*. Code drives *behavior*.

The single most common way an indie engine dies is "data-driven" being read as
"put the logic in JSON" — six months later you've written a bad scripting
language with no debugger and worse iteration time than C++.

| Belongs in data files | Belongs in C++ |
| --- | --- |
| Prefabs (which components an entity has, initial values) | Systems, all of them |
| Tunables (gravity, jumpSpeed, laneSwapTime) | Collision resolution, state machines |
| Level layout, tilemaps, spawn tables | Anything with branching logic |
| Animation clips, frame timings | |
| Sprite atlases, palettes | |

Behavior variation comes from **component composition**, not scripts. An entity
that hurts you has `Hazard`. An entity that moves on a path has `PathFollow`. A
new enemy is a new combination of existing components plus tunables — no new
code. When genuinely new behavior is needed, write a system, and keep the
compiler and debugger on your side.

### 2. Sparse-set ECS, hand-rolled. Not archetypes.

Archetype ECS (Unity DOTS / flecs style) pays off at 100k+ entities. A 2D
depth-lane platformer peaks around 2,000 and is GPU/design-bound, not
iteration-bound. Archetypes cost complex chunk migration, painful debugging, and
strict structural-change rules.

Sparse set is ~300 lines, components stay contiguous, and the whole
implementation fits in your head. (EnTT is the alternative only if shipping
gameplay next week matters more than owning the code.)

### 3. Systems are free functions. No `ISystem`, no virtuals.

The frame schedule is a literal ordered list of calls in one file, readable top
to bottom. When something happens in the wrong order, you find it by reading 30
lines. This is the main guard against sliding back into OOP.

*Not* banned: RAII wrappers for GPU handles, a `Backend` interface called once
per frame, `std::unique_ptr` for lifetime. OOP in cold setup code is fine. The
rule applies to the entity model and the hot path.

### 4. No structural changes during iteration.

Creating/destroying entities or adding components goes into a `CommandBuffer`,
flushed at exactly one point in the frame. Kills an entire category of
iterator-invalidation bugs before it can exist.

### 5. Dependencies point down only.

`render` never includes `sim`. `sim` never includes `render`. They meet at
`RenderList`, which is pure data. Enforce it with separate CMake targets so a
violation is a link error, not a code review.

---

## Target layout

```
src/
  core/        arena allocators, Handle<T>, Span, IDs, Time, Log
  platform/    sdl_backend, window, events, filesystem     [exists]
  input/       raw -> InputState -> Intent (rebindable)   [mostly exists]
  assets/      handle-based registry, hot-reload watcher  [exists, string-keyed]
  ecs/         Entity, SparseSet, World, CommandBuffer, Query      NEW
  sim/         components + systems (all gameplay)                 NEW
  render/      RenderList, sprite batcher, camera, GPU    [exists, coupled]
  data/        prefab/level/anim parsers -> spawn calls            NEW
  debug/       imgui inspector, entity browser, replay             LATER
game/          content files + game-specific systems
assets/        .png .prefab .level .anim
```

CMake targets: `Core` (core + platform + assets), `Engine` (ecs + render + input),
`Game`. Current `CMakeLists.txt` has one `Engine` lib that bundles render +
assets + input — split it as the directories land.

---

## Phase 0 — Engine loop correctness

Not gameplay logic; this is the engine's frame pump in `src/app/app.cpp`.
Do it early because every tunable set from here on is tuned against whatever
timestep behavior exists at the time.

- [ ] Clamp `get_frame_delta_seconds` (`app.cpp:6`) to a max (~0.25s). Currently
      unbounded — a breakpoint or window drag produces a multi-second `dt`.
- [ ] Add a fixed-timestep accumulator loop (`kFixedDt = 1/60`, `kMaxSteps = 5`
      to prevent the spiral of death). Simulation only ever sees `1/60`.
- [ ] Keep a previous-state copy for interpolation (`GameState` is ~60 bytes of
      POD; whole-struct copy is free at this scale).
- [ ] Render with `alpha = accumulator / kFixedDt`, lerping between previous and
      current transforms.

**Why both halves are mandatory:** fixed timestep alone, on a display that isn't
60Hz, produces an uneven `0,1,0,1,1,0` update pattern — visible judder that looks
*worse* than variable timestep. Interpolation is what makes it smooth. Cost is
one frame (~16ms) of latency, which every engine accepts.

**Why it matters:** with `jumpSpeed 520` / `gravity 1400`, apex height is
`96.6 − 260·dt`, so 87.9 units at 30fps vs 94.8 at 144fps. That is ~11% of the
player's 64-unit height — the exact margin that decides whether a tuned gap is
clearable. Also bounds per-step collision distance, so platforms can't be
tunneled through.

---

## Phase 1 — Decouple the renderer

`renderer_draw_game(backend, state, const game_state&)` (`src/render/renderer.hpp:34`)
is the coupling that would make the ECS migration miserable. **Do this before
writing any ECS code.** The renderer must never see the world.

- [ ] Define `RenderList` / `DrawCmd` in `render/`. POD, no pointers into the
      world, sortable:

```cpp
struct DrawCmd {          // 32 bytes, self-contained
    uint64_t sortKey;     // [layer:8][lane:8][textureId:16][depth:32]
    Vec3     pos;
    Vec2     size;
    uint16_t textureId;
    uint16_t frameId;     // atlas sub-rect
    uint32_t tint;        // RGBA8
};
struct RenderList { std::vector<DrawCmd> cmds; CameraParams camera; };
```

- [ ] Change the signature to `RendererDrawGame(backend, gpuState, const RenderList&)`.
- [ ] Build the list by hand from `GameState` for now — no ECS yet. This proves
      the decoupling in isolation.
- [ ] Move the Phase 0 interpolation lerp into the extraction step, where it
      belongs.
- [ ] Sort `cmds` by `sortKey` (radix sort on a `uint64` is trivial and fast).

Payoff: renderer becomes testable standalone, interpolation has a natural home,
and lane/layer sorting is a sort key rather than special-case logic.

---

## Phase 2 — ECS core

Build it standalone with a small test harness *before* wiring it into the game.

- [ ] `Entity`: 32-bit index + 32-bit generation. Generation catches
      use-after-destroy.

```cpp
struct Entity { uint32_t index; uint32_t generation; };

template <typename T>
struct ComponentStore {
    std::vector<T>        dense;      // packed, iterate this
    std::vector<Entity>   owners;     // dense[i] belongs to owners[i]
    std::vector<uint32_t> sparse;     // entityIndex -> dense index
};
```

- [ ] `World`: entity allocator with a free list, component store registry.
- [ ] `CommandBuffer`: deferred create / destroy / add / remove, single flush point.
- [ ] Query iterator over N component types (intersect on the smallest dense set).
- [ ] Tests: create/destroy churn, generation invalidation, query correctness,
      structural changes queued mid-iteration.

---

## Phase 3 — Port to entities

- [ ] Component set for the depth-lane platformer:

```
Transform   { Vec3 pos; Vec2 size; }         Velocity  { Vec2 vel; }
Lane        { u8 current, target; float t; } Collider  { AABB box; u32 flags; }
Kinematic   { bool grounded; float coyote, jumpBuffer; }
PlayerTag   {}                               Sprite    { texId, frame, tint, layer }
Animator    { clipId; frame; timer; }        Hazard    { damage; }
Health      { current, max; }                Lifetime  { seconds; }
```

- [ ] Port player and floor to entities. `GameState` dissolves into `World`.
- [ ] First systems: `PlayerControlSystem`, `IntegrateSystem`.
- [ ] `ExtractRenderList` walks the ECS instead of reading `GameState`.
- [ ] Frame schedule as an explicit ordered list in one file:

```
SampleInput                        (variable rate)
while (accumulator >= FIXED_DT):   (60Hz fixed)
    InputToIntent
    LaneSwitchSystem
    PlayerControlSystem            accel, friction, jump w/ coyote + buffer
    GravitySystem
    IntegrateSystem                pos += vel * dt
    CollisionSystem                per-lane broadphase, AABB resolve
    GroundedSystem
    TriggerSystem                  -> EventQueue
    ReactionSystems                hazard/pickup/damage, read EventQueue
    LifetimeSystem
    CommandBuffer.Flush()          <- the ONLY structural-change point
ExtractRenderList                  (interpolates prev/current by alpha)
SortDrawCmds
RendererSubmit(renderList)
```

---

## Phase 4 — Collision + the depth mechanic

- [ ] AABB broadphase (uniform grid or sorted sweep on X).
- [ ] Lane filtering in broadphase: entities only collide when `Lane.current`
      matches. Roughly free, and it turns the signature mechanic
      (`ideas/side-scroller-ideas.md` depth-swap) into a single component.
- [ ] Swept resolution against the bounded per-step distance Phase 0 guarantees.
- [ ] Collider flags: solid / trigger / one-way.
- [ ] `LaneSwitchSystem`: input-driven lane cycling with a lerp for the visual
      transition.

---

## Phase 5 — Handle-based assets

`src/assets/assets.hpp` is `std::string`-keyed. Fine for load time, bad per-frame.

- [ ] `TextureHandle{u32}` / `ShaderHandle{u32}`, resolved once at load.
- [ ] Components store handles, never strings.
- [ ] Keep the string map as a load-time name→handle lookup only.
- [ ] Generation counters on handles so hot-reload can invalidate safely.

---

## Phase 6 — Prefabs and levels

Deliberately last of the content work: building the data format before knowing
which components exist is guaranteed rework.

- [ ] Prefab format: a component blob per entity type. Start with whatever parses
      fastest (JSON is fine; consider a small custom text format later).
- [ ] `SpawnPrefab(World&, PrefabId, Vec3 pos) -> Entity`.
- [ ] Level format. Cheap path: Tiled `.tmj` importer. Expensive path: in-engine
      editor (a real project on its own — decide before committing).
- [ ] Tunables file, hot-reloadable.
- [ ] Animation clip definitions.

---

## Phase 7 — Debug tooling

Where "data-driven" starts paying you back.

- [ ] Dear ImGui integration.
- [ ] Entity browser: list entities, inspect and live-edit components.
- [ ] Hot-reload tunables without recompiling (tweak jump height in real time).
- [ ] Collider / lane visualization overlay.
- [ ] Frame timing graph, per-system timings.
- [ ] Input recording + replay (nearly free once the sim is fixed-timestep and
      reads only `Intent`).

---

## Open decisions

Resolve these before the phases they affect.

1. **Sprites or boxes?** The renderer currently draws colored boxes. If the plan
   is sprite/atlas work (the cardboard-craft direction in
   `ideas/side-scroller-ideas.md`), the batcher and `Sprite` component need
   designing up front — instancing + atlas layout is a different pipeline from
   what `src/render/renderer.cpp` does today. *Affects Phase 1 and 3.*

2. **How much tooling?** Tiled importer vs. in-engine editor. Determines whether
   `data/` is a thin import layer or a full round-trip system. *Affects Phase 6.*

3. **Networking or replay later?** If yes, tighten determinism rules now
   (fixed-point or strict float discipline, input-only recording). Retrofitting
   determinism is brutal. *Affects Phase 0 and 3.*

---

## Order of work

- **Phases 0–1** are pure win regardless of how the ECS design lands, and both
  are self-contained.
- **Phases 2–4** are the real engine work.
- **Phases 5–7** wait until there is a level worth loading.

Each phase leaves the engine building and running. There is never a "big rewrite"
branch.
