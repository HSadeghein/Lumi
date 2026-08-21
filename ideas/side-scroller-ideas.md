# Side-Scroller Game Ideas

Context: the engine renders a real 3D world (boxes with depth, an orthographic
camera tilted at a fixed angle, following the player horizontally) but plays
like a classic 2D side-scroller. The best ideas are ones that put that fake-3D
depth to actual gameplay use, not just decoration.

## Mechanics that use the depth (the engine's unique angle)

- **Depth-swap platforming**: player can shift between 2-3 fixed z-lanes
  (foreground/mid/background), like *Fez*'s rotation or *Klonoa*. Enemies and
  hazards only exist on certain lanes, so lane-switching is the core puzzle,
  not just movement.
- **Silhouette parallax puzzles**: background-layer platforms are only
  "real" (collidable) when a light source or switch reveals them — since the
  camera is tilted, you can actually show a platform's top face lighting up
  distinctly from its side faces.
- **Throw/shoot into depth**: projectiles or grapple points that travel along
  z instead of x, letting the player pull background objects into the
  foreground lane to use as platforms.
- **Camera-tilt reveal**: rare set-pieces where the fixed pitch angle
  temporarily increases (more top-down) or flattens (more side-on) to reveal
  hidden paths — a controlled break of the "fixed angle" rule for a wow
  moment, not a mechanic you use constantly.
- **Depth-based stealth**: enemies' vision cones are literal 3D cones in
  z-space; standing in the background lane in shadow hides you even while
  still visible left-right on screen.

## Genre / theme directions

- **Diorama adventure**: each level is a literal miniature diorama/shoebox
  scene (toybox, dollhouse, model train set) — justifies chunky flat-shaded
  boxes and the tilted "looking into a box" camera perfectly.
- **Cardboard/paper-craft world** (Paper Mario / Tearaway style): thin flat
  sprites for characters, thick extruded cardboard boxes for the world —
  strong art-direction fit for a "3D but looks 2D" engine.
- **Puzzle-platformer in a museum/dollhouse**: player shrinks into miniature
  scenes; depth lanes represent literal front-row/back-row exhibits.
- **Roguelite runner with depth lanes**: procedurally generated obstacle
  course where lane-switching (front/mid/back) is the dodge mechanic, run
  auto-scrolls (removes need for complex level design early on).
- **Cozy exploration platformer**: low stakes, no combat, focus on
  environmental storytelling using depth layers (background town visible
  behind foreground platforming path).

## Scope-friendly starting points (good "first playable")

1. **Single mechanic prototype**: 3-lane depth-swap platformer, one level,
   one hazard type, one collectible. Proves the core hook fast.
2. **Vertical slice diorama**: one small diorama level (start/mid/goal) with
   the toybox art style, no enemies yet — validates the visual identity.
3. **Camera-follow side-scroller only** (no depth mechanic yet, what the
   current prototype already does): just polish movement/jump feel and
   add one screen-width level to test camera following.

## Recommendation

Start with option 3 (polish the existing movement + single scrolling level)
to get a good "game feel" baseline, then layer in **depth-swap platforming**
as the signature mechanic — it's the cheapest depth-based idea to prototype
(3 fixed z positions, one input to cycle) and it directly showcases why this
engine isn't just a flat 2D renderer.
