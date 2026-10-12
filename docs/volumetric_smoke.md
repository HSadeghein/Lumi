# Volumetric smoke

Status: **implemented** (Phase 8a-8e in `ENGINE_PLAN.md`; 8f, the sparse
grid, waits for a measurement that asks for it). It builds on the GPU
particle system (`docs/particles.md`) and follows the engine rules in
`CLAUDE.md`. This is the reference for how it works and why;
`docs/recipes.md` has the step-by-step changes ("Add volumetric smoke to a
level", "Add a smoke compute kernel").

### Where the build differs from the first design

The design below was written first; building it changed these, and the
sections now describe what was built:

| Planned | Built | Why |
|---|---|---|
| Toroidal addressing with wrapping samplers | Each step's kernels read last step's fields through a **shift** (`smoke_step_constants::shift`) | Every field is rewritten each step anyway (ping-pong), so reading the old one at an offset costs nothing and needs no scroll pass, no wrap seams |
| Obstacles voxelised per obstacle with `InterlockedMax` | One thread per cell loops over the CPU-culled obstacle list | A gather: no atomics, no clear, the same on every run; the list is a handful of boxes |
| MacCormack advection of the medium | Semi-Lagrangian | Fewer textures; the detail noise restores the crispness. MacCormack stays an upgrade if the cloud looks soft |
| A blast pushes radially | A blast injects **expansion** (divergence) | A radial push has no curl, so the pressure solve removed it entirely; an explosion is an expansion |
| A shot carves a capsule | The capsule cuts through every depth **along the view** | Seen from the side, a tunnel across the line of sight hides behind the smoke in front of it |
| The player carves its box | Movers can also **reveal**: the cut reaches to the camera | A side-scroller's hero must stay visible in smoke; off by default, so hiding in smoke stays a mechanic |
| The sun's phase is a CPU constant | Evaluated once per ray | Same cost, one path for both cameras |
| Bounce shares by the receiving cell | By the **emitting** neighbour | The light a cell passes on is what that cell caught and scattered |

## 0. The look we're after

Smoke in Counter-Strike 2 and Unreal Engine 5 looks thick for four reasons,
and the design needs all four:

1. **It shadows itself.** The core is dark and the side facing the light is
   bright. Light is lost on its way into the cloud.
2. **Light scatters inside it.** The body looks milky and bright instead of
   grey. A light inside the cloud makes the whole cloud glow, fading with
   distance. Each bounce loses some energy, so light that goes deep enough
   is used up.
3. **Its edges are crisp and billowy.** A coarse simulated field is eroded
   by fine noise that moves with the flow, then sharpened. Without this the
   cloud looks like fog.
4. **It takes up space.** It fills a room, flows around walls and under
   ledges, gets pushed aside by whoever walks through, and an explosion or
   a shot opens holes that close again.

Camera-facing sprites, like today's `torch_smoke`, can do none of these
four. They cannot shadow each other or be cut, and where they overlap they
look like separate flat cards.

## 1. What shapes the design

| Requirement | Consequence |
|---|---|
| Looks thick (section 0) | Smoke is a **3D density field**, raymarched. It is not quads. The field is coarse and detail comes from noise at draw time. |
| Receives light; light bounces and dies | Per-voxel light caches: sun transmittance, sky visibility, and a **bounce grid** where light spreads cell to cell and loses `1 - albedo` of itself on every bounce. Only the phase function is evaluated per pixel. |
| Reacts to the environment and the player | A small **incompressible fluid** on the grid. Colliders are voxelised as solid cells, movers impose their velocity, and expansion sources make smoke fill the space it can reach. |
| Fast | Fixed 3D textures sized at startup. No passes run while no smoke exists. Half-resolution march that skips empty bricks. Cost does not depend on how many grenades are out. |
| Deterministic | Every grid kernel gathers: each thread writes only its own cell. Injection uses fixed-point integer atomics, as particle light does. Iteration counts are fixed. No temporal history. Two `--fixed-frame` runs stay byte-identical. |
| Engine rules | The simulation decides *where smoke starts* and *what is solid*, as pure data in `render_list`. The renderer owns everything after that. Nothing is read back. |

## 2. Decisions

| Decision | Chosen | Rejected, and why |
|---|---|---|
| What smoke *is* | A density grid (Eulerian). | Lit alpha sprites cannot shadow themselves, be carved or fill a room. Particle-only SPH costs too much at the density this look needs. |
| Where the grid lives | **One camera-anchored domain** that follows the camera in whole cells. Its cost is fixed and smokes merge naturally. | One volume per grenade (CS2's way): every ray would have to sort and march overlapping volumes, and cost grows with grenade count. The price we pay: smoke more than about half a screen off view is lost. In a side-scroller the camera only ever sees a band of the level, so that is fine. |
| How smoke is authored | **Particles stay the authoring tool.** A new blend mode, `volume`, makes particles invisible *brushes* that inject density, heat, soot, velocity and expansion, and the fluid carries them. | A separate emitter type would duplicate shapes, bursts, curves, sub-emitters, the file format and the editor. Reusing particles makes a smoke grenade simply a solid particle whose death sub-emitter is a volume burst. |
| How it fills space | Brushes inject **positive divergence** (expansion) and the pressure solve pushes the smoke outward. Obstacles bound it. | CS2's voxel flood fill: no motion, no reaction to movers, and it is a second system next to the fluid. |
| Where light is computed | Per voxel, once per frame: sun and sky transmittance at full grid resolution, local lights and bounce at half. The march only reads these and applies the sun's phase. | Shadow rays per march sample: samples × lights × steps, far over budget. |
| Order against particles | Smoke is drawn **after composite and before the particle pass**. Each particle is dimmed by the smoke in front of it. | Drawing particles first would put sparks *behind* smoke they are flying through. |

## 3. Where each piece lives

| Layer | File | Holds |
|---|---|---|
| core | `core/smoke_domain.hpp/.cpp` | Domain placement: snap to cells, the shift between two frames' domains, culling boxes against it, the fade time. Pure math, unit-tested, like `core/shadow_cascades.hpp`. |
| core | `core/particle_effect.hpp` | `particle_blend::volume`, the `volume.*` effect fields (section 10). |
| shared | `shared/smoke_constants.h` | Every GPU struct: `smoke_step_constants`, `smoke_light_constants`, `smoke_march_constants`, `smoke_volume_constants` (how composite and the particle draws see the smoke, its own uniform block in both), `gpu_smoke_obstacle`, `gpu_smoke_impulse`, `gpu_smoke_carve`. |
| shared | `shared/smoke_math.h` | Dual-lobe Henyey-Greenstein phase, multiple-scattering octaves, beer-powder, density remap, the bounce update. Compiled by C++ **and** HLSL and unit-tested, like `particle_math.h`. |
| shared | `shared/smoke_volume.h` | HLSL only: sampling the field with erosion and carving, the sun transmittance lookup used by composite and `particles/draw.hlsl`. |
| shared | `shared/particle_fields.h` | `apply_force_field`, moved out of `particles/simulate/simulate.hlsl` so the smoke forces kernel applies the same fields. |
| sim | `smoke_interaction` component, `world::smoke_impulses`, `world::smoke_carves`, `queue_smoke_impulse`, `smoke_carve_system`, `extract_smoke` | What is solid, what pushes, what blasts or shoots holes. All in fixed-size arrays. |
| render | `render/smoke_system.hpp/.cpp` | The owner: textures, buffers, kernels, `prepare` / `upload` / `simulate` / `light` / `march`. |
| render | `render/smoke_settings.hpp` | The quality knobs and medium look, edited in the Look tab. |
| render | `renderer.cpp` | Pass order, `draw_smoke` (the resolve draw), composite and particle-shader bindings. |
| editor | `particle_editor.cpp`, Look tab | Volume fields per effect, the Smoke settings section, **Blast here** / **Shoot here** buttons. |
| content | `assets/particles/smoke_grenade*.particle`, `demo_level.cpp` | The showcase: a smoke chamber (section 13). |
| shaders | `assets/shaders/smoke/` | One file per kernel: `simulate/` (the grid step), `light/` (sun, local and bounce light), `render/` (detail noise, march, resolve). |

## 4. The domain and its data

**Domain.** The default grid is 112 × 32 cells of 10 units along y and z
(1120 × 320 world units): a 1080p view's height and the lanes' depth.
Along x it follows the window: the view's width (one unit per pixel) plus
`smoke_margin_x` (256 units) past each side, rounded up to whole bricks
and capped at `max_smoke_cells_x` (384). A 1080p window gets 248 cells
(2480 units, 888,832 cells). `smoke_cells_across` in
`core/smoke_domain.hpp` does the arithmetic; `smoke_system::fit_view`
remakes the grid-sized fields when the count changes (a window resize or
a new cell size), which starts the smoke over. The cell size is a live
setting.

- **x and y follow where the game camera looks** (`game_camera_target`,
  from `camera_focus`), snapped to whole cells (`core/smoke_domain.hpp`).
  They never follow the free camera, so flying around does not throw smoke
  away and replays stay exact.
- **z is fixed**, centred on the lane range (a setting, 0 by default).
- **Panning moves no data.** The kernels that read last step's fields
  (`curl`, `forces`, the first pressure iteration, `advect_medium`) read
  local cell `i` at `i + shift`, where `shift` is how many cells the domain
  moved. Cells that come into view read past the old texture's edge and
  clamp to its border. The margin keeps smoke that has just scrolled off
  screen, so a short pan back finds it still there.
- **A one-cell border on every face** is always empty and still: the open
  boundary the smoke drains through, and the zero the samplers clamp to.
- **The x and y faces fade.** The march thins the smoke out over the
  `SMOKE_EDGE_FADE` (16) cells inside that border, so a cloud the domain
  cuts off never ends in a straight line. z does not fade: the domain
  spans the lanes' depth.

**Textures and buffers**, created at startup:

The grid-sized ones are remade by `fit_view` when the width changes.

| Name | Format, size | Holds |
|---|---|---|
| `velocity[2]` | RGBA16F, grid | xyz = velocity in units/s; w = target divergence from expansion this step |
| `medium[2]` | RGBA16F, grid | r density, g heat, b soot × density, a decay rate × density. The products are *density-weighted* so advecting them mixes smokes correctly. |
| `pressure[2]` | R32F, grid | Jacobi ping-pong, warm-started from last step |
| `divergence` | R16F, grid | the right-hand side of the pressure solve |
| `curl` | RGBA16F, grid | vorticity, for confinement |
| `obstacles` | uint buffer, grid | bit 0 solid, bits 8-15 which obstacle (+1), for its velocity |
| `light_env` | RGBA16F, grid | r smoke transmittance to the sun; g sky visibility; b ground visibility; a the scene's sun shadow at the cell |
| `bounce_source`, `bounce[2]` | RGBA16F, half grid (124 × 56 × 16 at 1080p) | local in-scatter and its bounces (section 7) |
| `brush_accum` | uint buffer, half grid × 9 × 2 halves | fixed-point sums of density, heat, soot, decay, expansion, weight·velocity xyz, weight |
| `occupancy` | R16F, one texel per 8³ brick (31 × 14 × 4 at 1080p) | the brick's maximum density, for skipping empty space |
| `noise` | RGBA8, 64³, tiling | r Perlin-Worley (billows), g Worley (fine wisps), b value noise. Baked once by `smoke/render/noise.hlsl` on the first frame with smoke. |
| `march`, `march_depth` | RGBA16F and R32F, half screen | rgb in-scattered light (premultiplied), a transmittance; the scene depth it marched to |

About 65 MB for a 1080p window, growing with its width up to the cap.
Halving the cell counts gives an eighth of that.

## 5. A frame

```
CPU  simulate() x N ─► particle_emitter_system: volume bursts like any effect
                       gameplay: queue_smoke_impulse (blast / shot)
                       smoke_carve_system: ages the shot holes
     extract_smoke ─► render_list.smoke_obstacles   (colliders: box, velocity, push)
                      render_list.smoke_impulses    (this frame's)
                      render_list.smoke_carves      (open shot holes, mover carve boxes)
     renderer::draw ─► smoke_system::prepare: place the domain (scroll slabs),
                       stage obstacles / impulses / carves, decide `active`

GPU  copy pass       obstacles, impulses, carves (a few KB)
     particle compute  ... simulate: volume brushes ride last step's smoke
                       velocity and splat into brush_accum ...
     smoke compute   [init when it starts] (before the particles, which
                     splat into it) ... after them: voxelize - curl - forces
                     - advect velocity - divergence - pressure x N - project
                     - advect medium - occupancy
     shadow pass
     smoke light     env (sun + sky march, reads the shadow atlas) -
                     local (lights + particle light volume) - bounce x M
     geometry pass
     composite       sun x smoke transmittance (smoke shadows on the world),
                     ambient x sky visibility
     smoke march     half-res compute into `march`
     smoke resolve   full-screen draw: depth-aware upsample, blend
                     dst = inscatter + T x dst
     particle pass   alpha and additive, each x smoke in front of it
     post
```

**Time.** One grid step per frame, with `dt = render_list::particle_seconds`,
the same clock particles use. Smoke therefore pauses in Edit mode, slows
with the game and replays exactly. When `dt` is 0 there is no simulation
step, but lighting and the march still run, so paused smoke stays visible
and reacts to a moving light.

**Idle.** `smoke_system` keeps `m_smoke_until` on the CPU: the last time a
volume brush can be alive, plus 10 half-lives of the slowest decay. That is
the point where density is below 1/1000 of what was injected. Past it, every
smoke pass is skipped and composite binds a 1 × 1 × 1 "no smoke" volume. The
first brush after that clears the domain first. Like particles'
`m_alive_until`, this time comes from simulated time only, so it is
deterministic.

## 6. Simulation

The fluid is classic stable fluids (Stam), adapted to obstacles and sources.
Every kernel below is one thread per cell and its own compute pass, because
SDL_GPU does not order dispatches inside a pass. No kernel reads a texture
it writes: they ping-pong through samplers.

| Kernel | Does |
|---|---|
| `smoke_init` | When the smoke starts (again): every field and both accumulator halves to zero. Recorded before the particle passes. |
| `smoke_voxelize` | Each cell loops over the obstacle list (culled to the domain on the CPU) and records the last box it is inside. Every cell is written, so nothing needs clearing. |
| `smoke_curl` | `ω = ∇ × u` |
| `smoke_forces` | `u += dt · f` with buoyancy, confinement, force fields, impulses and brush velocity (below). Writes the brush expansion into `velocity.w`. Mover cells take the mover's velocity. |
| `smoke_advect_velocity` | Semi-Lagrangian back-trace, trilinear. A back-trace that ends in a solid cell is clamped to the face. |
| `smoke_divergence` | `div = ∇·u − expansion`. A solid neighbour contributes its mover velocity (free slip). |
| `smoke_pressure` × N | Jacobi, N = 16 by default and even, so it ends in the same texture. A solid neighbour uses the cell's own pressure (Neumann). The domain border is p = 0 (open). |
| `smoke_project` | `u -= ∇p`. Final velocity for this step. |
| `smoke_advect_medium` | Semi-Lagrangian advection, then decay, cooling, kill-field sinks, blast clearing, brush injection, and zero in solid and border cells. Clears the other accumulator half for next frame. |
| `smoke_occupancy` | Max density per 8³ brick. |

**Forces** (all constants are `smoke_settings` unless marked):

```
buoyancy     f_b = (lift · heat − weight · density) · ŷ
confinement  N = ∇|ω| / |∇|ω||,   f_c = ε · cell · (N × ω)
fields       the particle_force_field components, through apply_force_field,
             for fields whose layer bit is in smoke_settings.field_mask;
             a kill field is a sink that removes density
brush        u += (v_brush − u) · saturate(transfer · w_brush)
             v_brush = Σ(d·v)/Σd from brush_accum, transfer per effect
impulse      blast: expansion += 3 · strength / radius · falloff(r)
             (the solve turns it into the outward rush; a radial push
             would be projected away); shot: u += along · strength / 4
lane damping u.z *= 1 / (1 + lane_damping · dt)
```

**Lane damping** is specific to this game. The camera hardly sees depth, so
smoke spreading in z only costs fill and hides the lanes. Damping z
velocity keeps a cloud roughly in the lane it was released in. The default
of 0.5 still lets it drift into the next lane. A lane-swap mechanic that
wants smoke to *hide* one lane can raise it.

**Expansion is how smoke fills a room.** A brush's `volume.expansion`
(1/s) is a target divergence at its cells. The solve can only satisfy it by
pushing smoke outward, and walls bound that. So a canister under a ledge
spills out of the open side and climbs around the lip, it does not leak
through. The total volume a burst fills is about ∫ expansion dV dt, which
an artist tunes like any track.

**Decay.** Each brush injects `density × decay_rate` into `medium.a`, so
every cell carries its own density-weighted rate. A grenade cloud with a
15 s half-life and a torch's 3 s wisps can share one grid. Per step:
`density *= exp2(−dt · rate)`, with `rate = a / max(r, ε)`, and the stored
products are rescaled the same way. Heat cools with `cooling` the same way.

## 7. Lighting: how light enters, bounces and dies

**The medium.**

```
σt(x)     = density(x) · extinction                    extinction per world unit
albedo(x) = lerp(albedo_clean, albedo_soot, soot/density) · scatter_color
σs = albedo · σt   (scattered)      σa = (1 − albedo) · σt   (absorbed: the light that dies)
emission  = σa · glow · blackbody(heat)                hot smoke and fireballs glow
```

`scatter_color` is authored sRGB and converted with `srgb_to_linear` before
upload (`color_space.h`). The defaults are albedo 0.9 for clean smoke, which
is bright and milky with most light surviving several bounces, and 0.15 for
soot, which is oily black and swallows light. These coefficients are
deliberately not physical units, for the same reason `range_falloff` is not:
the world is measured in screen pixels and the knobs are tuned by eye.

**Light caches**, rebuilt every frame after the shadow pass:

| Kernel | Grid | Computes |
|---|---|---|
| `smoke_light_env` | full | **Sun:** march toward the sun from the cell centre, one cell per step, up to `sun_steps` (32), giving `T_sun = exp(−Σσt·Δ)` in `.r`. **Sky:** a short march up (`.g`) and down (`.b`), the smoke's own ambient occlusion: tops bright, undersides dark. **Scene shadow:** `sun_shadow()` from the cascade atlas at the cell (`.a`). This gives god rays where sunlight falls through a gap between platforms into smoke. |
| `smoke_light_local` | half | Single scattering of local light, stored without a phase: each light in the frame's light buffer within range, `color · intensity · range_falloff(d)` (the same falloff surfaces get, from `lighting.h`), times `T` along a ≤ 8-step march to the light. Plus the particle light volume's `4 · L0` (sparks, flames and muzzle flashes light the smoke for free), plus heat emission. Result → `bounce_source` and `bounce[0]`. |
| `smoke_light_bounce` × M | half | Multiple scattering as diffusion (below). M = 4 by default. |

**The bounce, which is the "light bounces in it and dies" part.** Each
iteration is one more bounce:

```
E_{k+1}(x) = S(x) + Σ_{6 neighbours n} albedo(n) · τ(n) / 6 · E_k(n)
τ(n)       = 1 − exp(−σt(n) · h)         h = the half-grid cell (20 units)
```

`S` is `bounce_source`. Of the light passing through a neighbour n, n
catches a fraction τ. Of what it catches, a fraction `albedo` is scattered
on, a sixth towards each of its neighbours, and the rest is **absorbed**. Since `albedo · τ < 1`, every bounce
is weaker than the last, so the iteration converges and light can only
reach a few cells into thick, sooty smoke. Four bounces of 20 units carry a
torch's glow about 80 units through a cloud and fade it with depth. That is
the light-bleeding-from-inside look of both reference games.
`shared/smoke_math.h` holds this update as a per-cell function, so a test
can run it on a CPU grid and check that energy only decreases.

**Sun multiple scattering** uses Wrenninge's octaves instead. It is cheaper
and depends on the view, so the bounce grid does not carry it:

```
sun(x, θ) = sun_color · scene_shadow · Σ_{i<3} bⁱ · T_sun^(aⁱ) · phase(cos θ, gⁱ)    a = b = c = 0.5
phase     = lerp(HG(g_fwd = 0.6), HG(g_back = −0.3), back_mix = 0.2)
powder    = lerp(1, 1 − exp(−2 · optical_depth_to_sun), powder_strength)   (beer-powder)
```

The forward lobe gives the bright silver lining when you look through a
cloud's edge toward the sun. The octaves keep thick cores from going black.
Beer-powder darkens the sun-facing edges a little, which gives the
cauliflower definition. The phase is evaluated once per ray; under the game camera
every ray has the same direction, so it is the same for every pixel.

**At each march sample:**

```
σt, albedo   from the eroded density (section 8)
S_in = sun(x, θ) · powder
     + lerp(ambient_ground · vis_ground, ambient_sky · vis_sky, 0.5 + 0.5·up_bias)
     + bounce(x)                                          trilinear, half grid
L   += T · albedo · S_in · (1 − exp(−σt·Δs)) + T · emission · Δs
T   *= exp(−σt · Δs)
```

This is the energy-conserving step integration from Hillaire (2015). It
stays correct when one step crosses dense smoke.

**Smoke darkening the world.** In composite, `sun_light(s)` is multiplied
by `light_env.r` at the surface, so smoke casts soft, coloured shadows on
the floor, the player and sprites. `ambient_light(s)` is multiplied by the
visibility on the normal's side. Both are one trilinear sample, and both
are 1 outside the domain or while idle.

**Known limits.** Point lights reaching *surfaces* are not dimmed by smoke
between them. A wall behind a cloud is lit by a torch in front of it, but
it is also seen through the cloud, which hides most of the error. Lit smoke
does not light the world back: that could later be one injection into the
particle light volume.

## 8. Drawing

**`smoke_march`** (compute, half resolution, one thread per pixel):

1. The camera ray through the pixel is clipped to the domain minus its
   border, and ends at the nearest of the 2 × 2 full-resolution scene depths
   beneath it. Depth is *sampled*, never `Load()`ed (see the pitfalls in
   `docs/particles.md`). The march stops at walls and floor and does not
   leak over foreground edges.
2. **Empty-space skipping:** a 3D DDA over `occupancy` bricks jumps over
   any brick whose max density is 0.
3. Step `Δs = cell / 2`, with the start jittered by the 4 × 4 Bayer matrix
   the pixel-art path already uses (`pixel_art.h`). The pattern is fixed,
   with no temporal history: every frame stands alone and replays exactly.
4. **Density with detail:**

   ```
   d    = medium.r                                       trilinear
   n    = flow_noise(p)                                  two phases, see below
   d    = saturate(d − erosion · n · (1 − saturate(d)))   eats the thin edges, not the core
   d    = saturate((d − edge) / (1 − edge)) · density_scale   crisp boundary
   d   *= carve(p)                                       shot holes, movers (section 9)
   ```

   **Flow noise** samples `noise` at `p / noise_scale − u(p) · (φ + k/2)`
   for two phases `k` half a period apart, cross-fading as each resets
   (`φ = frac(time / flow_period)`). The detail visibly churns with the
   flow, never stretches without bound, and stays a function of simulated
   time only.
5. Lighting is as in section 7. The march exits once `T < 0.01`.
6. Writes rgb = L, a = T.

**`smoke_resolve`** (a full-screen draw onto the HDR scene target):
depth-aware upsampling (4 taps, weighted by how close each half-res
sample's depth is to this pixel's) with blend `src · ONE + dst · SRC_ALPHA`.
That composites `L + T · scene` in one fixed-function blend.

**The pixel-art look**, an option that suits the palette-snap post:
march at the art-pixel resolution (`pixel_art_constants`) instead of half
resolution, upsample nearest, and band `T` and the light's brightness with
the same `bayer4` thresholds as `pixel_art_light`, anchored to the art-pixel
grid. The cloud then reads as hand-dithered pixel smoke and the palette
snap does the rest.

**Particles in smoke.** For each particle, its vertex stage marches ≤ 16
coarse steps from its centre toward the camera to get `T_front`. Alpha
particles output colour × `T_front` and alpha × `T_front`. Additive ones
output colour × `T_front`. A spark deep in the cloud fades out instead of
floating on top of it. The blend then gives
`P·T + (1 − a·T)·dst` against the exact `T·(P + (1 − a)·behind) + front`,
so a particle slightly darkens the smoke in front of it. That error is
invisible at smoke densities. Lit alpha particles also multiply their sun
term by `light_env.r`, so particles inside a cloud sit in its shade.
Solid particles and sprites get all of this through composite.

`volume` particles draw nothing. The scan gives them no draw list.

## 9. Reacting to the world

| What | How it gets in | What the smoke does |
|---|---|---|
| **Solid colliders** (platforms, walls, crates) | `extract_smoke`: every `transform` + `collider{solid}` becomes a `smoke_obstacle_draw` box, voxelised every frame. That is a few hundred cells per box, and there is no cache to invalidate. | Flows around and over, pools against walls, fills under ledges. Never exists inside a solid. |
| **Movers** (the player, moving platforms, enemies: a collider plus `velocity`) | The same box, plus its velocity × `smoke_interaction::push` | Its cells *impose* its velocity. The pressure solve shoves smoke out ahead, pulls it into the wake behind, and confinement turns the wake into swirls. |
| **The player's silhouette** | A carve box per entity with `smoke_interaction::carve_padding > 0`; with `reveal`, the cut also reaches from it to the camera (softly) | A crisp channel the shape of the player at draw time, even though cells are 10 units, and the player stays visible inside the cloud. The sim's push makes the wake last after the player has passed. |
| **Force fields** | The existing `particle_force_field` component, if its layer is in `smoke_settings.field_mask` | Wind from a vent or doorway, a vortex from magic, an attractor. A kill field is a sink. |
| **Explosions** | `queue_smoke_impulse(w, {blast, centre, radius, strength, clear})` | An expansion at the centre and density × `(1 − clear)` over the inner half of the radius, fading out to the edge: the cloud is blown open (CS2's HE grenade). It refills as the cloud drifts back. |
| **Shots** | `queue_smoke_impulse(w, {shot, from, to, radius, lifetime})` | A capsule carve, cut through every depth along the view, that narrows over its lifetime, plus a small kick along the line: a slit through the cloud that closes. `smoke_carve_system` ages it on the sim side, so it replays. |
| **Emissive particles, point lights, the sun** | Already in the frame | Light the smoke from inside (section 7). Sunbeams through gaps. |

**`smoke_interaction`** is a component and plain data. It is optional: a
solid collider blocks smoke without it.

```cpp
// How the entity's box takes part in the smoke. Without this component a
// solid collider blocks smoke and anything else is invisible to it.
struct smoke_interaction {
    bool  blocks        = true;   // solid to the fluid
    float push          = 1.0f;   // x its velocity, imposed on the fluid
    float carve_padding = 0.0f;   // > 0: cut its box (grown by this) at draw time
    bool  reveal        = false;  // the cut also reaches the camera
};
```

The player prefab gets `carve_padding = 4` and `reveal = true`. A decorative pillar that has no
collider but should split a cloud gets the component with `blocks = true`.

**Gameplay never reads the smoke.** The GPU field is visual only, and a
readback would break both the no-readback rule and cross-machine
determinism. If a mechanic needs "is X hidden in smoke" (AI vision, lane
stealth), the simulation gets its own coarse model of the brushes it
spawned: a growing sphere per burst, decaying with the effect's half-life.
That is open decision 2.

## 10. Authoring

**Effect fields.** A new group, *Volume*, read only when `blend = volume`.
Each scalar is a track (range × curves × per-particle random) like every
other property:

| Field | Meaning |
|---|---|
| `volume.density` | density injected per second while alive (track) |
| `volume.heat` | heat injected per second; heat rises and glows (track) |
| `volume.soot` | 0 clean white smoke … 1 black soot |
| `volume.half_life` | seconds for this smoke's density to halve |
| `volume.expansion` | target divergence, 1/s: how hard it pushes outward to fill (track) |
| `volume.transfer` | 0..1, how much the brush's velocity is imposed on the fluid |
| `volume.follow` | 0..1, how much the brush is carried by the fluid's velocity instead of its own |

The particle's `size` is the splat radius. Shape, speed, spread, bursts,
sub-emitters and force-field masks all work as they do today. Adding the
fields and the blend follows the recipes "Add a particle effect field" and
"Add a particle … blend" in `docs/recipes.md`.

```
# smoke_grenade.particle - one canister: brushes thrown outward that fill
# whatever space they reach, then hang for a long time.

# Emission
emission.rate = 0
burst = 0 24 1 0

# Birth
lifetime = 1.5 2.5
speed = 80 160
shape = sphere
shape_size = 8 0 0
size = 24 34
drag = 2.5

# Look
blend = volume

# Volume
volume.density = 3
volume.density.curve = 0: 1, 1: 0
volume.expansion = 2
volume.expansion.curve = 0: 1, 0.6: 0.2, 1: 0
volume.heat = 0.15
volume.soot = 0
volume.half_life = 15
volume.transfer = 0.8
volume.follow = 0.7
```

`torch_smoke_volume.particle` is the torch's version: a slow rate, high
heat, soot 0.3, and a 3 s half-life. The sprite version stays for anyone
who wants cheap smoke.

**`smoke_settings`** (renderer-owned, a *Smoke* section in the Look tab):

| Group | Knobs (defaults) |
|---|---|
| Simulation | enabled, cell size 10, pressure iterations 16, vorticity ε 0.35, lift 40, weight 4, cooling 0.5, lane damping 0.5, field mask (layers 0 and 2: layer 2 is for draughts only the smoke feels) |
| Medium | extinction 0.06, albedo clean 0.9, albedo soot 0.15, scatter colour (sRGB), glow 0 |
| Lighting | phase g forward 0.6, back −0.3, back mix 0.2, octaves 3, powder 0.5, sun steps 32, local light steps 8, bounce iterations 4, ambient strength 0.7, scene occlusion 0.6 |
| Look | erosion 0.6, noise scale 48, flow period 2 s, edge 0.15, density scale 1, carve softness 4, pixel look on/off |
| Quality | march resolution (half / full / art pixel), step scale 0.5 |

Medium look lives here for now. If levels want their own smoke colour, it
moves into `world::environment` next to the sky (open decision 3).

**G-buffer views** (`--view N`, the same enum as today):

- 9: smoke optical depth, in grey.
- 10: smoke light only, with no scene behind it.
- 11: obstacles and movers, a slice at the focus z coloured by mover
  velocity.
- 12: fluid velocity, the same slice with direction as hue.

## 11. Determinism

- Every grid kernel is a gather: each thread writes only its own cell, so
  thread order cannot matter.
- Brush splats are integer atomics in fixed point
  (`SMOKE_BRUSH_FIXED_SCALE`), as particle light is. Obstacle voxelisation
  is `InterlockedMax` on uints. Both results are order-independent.
- Fixed iteration counts. A fixed Bayer jitter. No temporal reprojection,
  no history buffers.
- Time comes only from `particle_seconds` / `particle_time`. The domain
  origin comes only from `camera_focus` (sim-derived), never from the free
  camera.
- Carves and impulses are queued and aged in the simulation, in step order.

The check: two `--fixed-frame` screenshots with smoke on screen are
byte-identical (section 13).

## 12. Capacities and costs

`frame_config` additions: `smoke_margin_x` 256 units and
`max_smoke_cells_x` 384 (x follows the window, section 4),
`smoke_cells_y/z` 112 / 32 (each count rounded up to a multiple of 8 for
bricks), `max_smoke_obstacles` 256,
`max_smoke_impulses` 32, `max_smoke_carves` 64. `world` holds fixed arrays
of the last two, and the zero-allocation test covers queueing and
extraction.

**Measured** (`--bench --frames 600 --fixed-frame --hidden`, development
machine, D3D12, 2048 x 1440, the demo level's canister and torch smoke):
6.97-7.01 ms per frame with smoke, 6.96-6.99 ms with `--no-smoke`, over
three alternating runs each. The frame is paced at that rate either way
(the particle doc measured the same 6.96 ms), so the smoke fits in the
headroom; SDL_GPU has no timestamp queries, so its own GPU time cannot be
read off directly. The estimates below are what to compare against when a
heavier scene does push the frame:

| Part | Work | Estimate |
|---|---|---|
| Simulation | ~26 passes over 688k cells, a few 8-byte fetches each | 0.4–0.6 ms |
| Light env | 688k cells × ≤ 32 sun steps + 2 short marches | 0.2–0.3 ms |
| Local + bounce | 86k cells × lights × 8 steps; 4 × 7 fetches | < 0.1 ms |
| March | 518k rays × 20–40 steps after brick skipping | 0.4–0.6 ms |
| Resolve, particle `T_front` | full screen, 4 taps; ≤ 16k particles × 4 vertices × 16 steps | < 0.1 ms |
| **Total** | | **~1.5 ms target** |
| No smoke anywhere | every pass skipped | 0 |

If the measurement is over budget, these are the knobs, in order: cell
size (cost ∝ 1/size³), pressure iterations, march resolution, sun steps.
Then the planned optimisations (phase 8f).

## 13. Verification

**Unit tests** (headless, `tests/test_smoke.cpp`):

- `core/smoke_domain`: snapping, the shift between two placements lands
  on the same world cell, culling, the fade time.
- `shared/smoke_math.h`:
  - Each HG lobe and the dual lobe integrate to 1 over the sphere.
  - The octave sum never exceeds the single-scatter energy times
    Σ bⁱ.
  - Beer-powder stays in [0, 1].
  - Over a CPU grid the bounce update converges, total energy only
    decreases, and with albedo 0 nothing scatters.
- Brush fixed point: round trip, and the sum does not depend on order.
- Effect file: `volume.*` round trip, every shipped volume effect loads.
- `extract_smoke`:
  - Solid colliders become obstacles, and backdrop scenery without a
    collider does not.
  - Movers carry velocity × push.
  - Carves age and expire on the sim side.
- `tests/test_shared_layout.cpp`: every new GPU struct.
- `tests/test_allocations.cpp`: impulses queued every step, extraction.

**Showcase** (`demo_level.cpp`): a *smoke chamber* past the torches.

- A low ledge with a canister under it, to show filling and spilling.
- A torch inside the cloud, to show bounce glow.
- A gap in an overhang, to show sun shafts.
- A wind vent, to show the force field.

**Visual checks:**

```
python scripts/make_input_recording.py smoke.lumiinput "right:240 jump right:60"
TestSDL --replay smoke.lumiinput --frames 400 --fixed-frame --hidden --screenshot smoke.png
TestSDL ... --view 9 / 10 / 11 / 12
```

Run twice and compare: the screenshots must be byte-identical (they are,
with the smoke simulating, lit and marched). `--bench --frames 600
--fixed-frame --hidden` with and without `--no-smoke`.

## 14. Risks to check first

| Risk | Spike | Fallback |
|---|---|---|
| 3D storage textures and 3D sampling in compute through SDL_GPU's D3D12 path. | **Resolved:** SDL's D3D12 backend makes a whole-depth 3D UAV; RGBA16F, R32F, R16F and RGBA8 3D textures write and sample fine. | - |
| Typed UAV *loads* of RGBA16F are not guaranteed | — | The design never loads from a RW texture: everything is ping-ponged and read through samplers. |
| 16 pressure passes, plus ~10 more, all as separate compute passes | Measure pass overhead with N = 0 / 16 / 32. | Tile-local Jacobi: 4 iterations per pass in groupshared memory over 8³ tiles with a halo. That is 4× fewer passes, slightly less accurate at tile seams. |
| HLSL reserved words as names | **Hit:** `point`, `sampler_state`, and the intrinsics `step` and `length` fail to compile as variable names | Renamed; noted in `CLAUDE.md` |
| Every fragment stage must read every vertex output (resolve) | — | As documented for particles. |

## 15. Delivery phases

Each phase leaves `check.ps1` green and the game running.

Phases 8a to 8e are done; 8f waits on a measurement.

- **8a. Domain and look.** The spike, `smoke_system`, `blend = volume`
  brushes, advection by brush velocity and buoyancy only (no pressure yet),
  decay, the sun and sky light env, the half-res march and resolve, views 9
  and 10. *Done when* a grenade burst renders as a self-shadowed volume
  that drifts and fades.
- **8b. It takes up space.** Obstacles, the pressure solve, expansion,
  confinement, movers, force fields, views 11 and 12. *Done when* the
  canister fills under the ledge and the player wades through leaving a
  wake.
- **8c. Light that bounces and dies.** Local lights and particle light,
  the bounce grid, phase, octaves and powder, smoke shadows in composite,
  `T_front` for particles. *Done when* the torch in the cloud makes it
  glow, fading with depth, and the floor under the cloud is shaded.
- **8d. Thick edges.** Noise bake, erosion, flow noise, edge remap, carve
  boxes, the pixel-art look.
- **8e. Gameplay hooks.** Blast and shot impulses, the editor buttons, the
  shot carves.
- **8f. Only if the bench says so.** Brick-sparse simulation (dispatch
  only bricks next to occupied ones, using the existing scan to build the
  list) and tile-local Jacobi.

## 16. Open decisions

These are still open:

1. **Domain extent vs persistence.** Smoke more than about half a screen
   off view is lost. If levels need smoke waiting off-screen, for example
   a pre-placed smoke-filled room, either make the domain wider in x
   (cost ∝ cells) or seed such rooms when they scroll in.
2. **Gameplay concealment** (section 9). Do mechanics need to know where
   smoke is? If so, add a sim-side approximation. Never read the GPU back.
3. **Medium look: global or per level?** It starts in `smoke_settings`.
   Move it to `world::environment` if levels need their own smoke colour.
4. **Temporal accumulation.** Reprojecting history would allow
   quarter-resolution marching and fewer steps, roughly halving the march.
   The costs are ghosting on fast smoke and frames that no longer stand
   alone. Left out until the bench says the march is the problem.
