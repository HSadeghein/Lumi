# Shaders

HLSL, compiled at runtime to SPIR-V by Slang (`render/vk_shader_compiler.cpp`)
and hot-reloaded with **Y**. One folder per part of the frame, in the order
`renderer::draw` runs them:

| Folder | What | Owner |
|---|---|---|
| `particles/simulate/` | particle compute: init, kickoff, emit, simulate, light volume resolve | `render/particle_system.cpp` |
| `particles/lists/` | the scan that builds every particle list, and the alpha sort | `render/particle_system.cpp` |
| `smoke/simulate/` | the smoke grid step: obstacles, forces, advection, pressure solve, medium | `render/smoke_system.cpp` |
| `smoke/light/` | smoke lighting: sun and sky (`env`), local lights, bounce | `render/smoke_system.cpp` |
| `shadow/` | casters into the sun's shadow atlas: meshes, sprites, particles | `render/renderer.cpp` |
| `geometry/` | meshes and sprites into the G-buffer | `render/renderer.cpp` |
| `lighting/` | the composite pass: G-buffer to lit HDR scene | `render/renderer.cpp` |
| `smoke/render/` | detail noise, the smoke march (compute) and its resolve onto the scene | `render/smoke_system.cpp`, `render/renderer.cpp` |
| `particles/draw.hlsl` | particles into the scene (and solid ones into the G-buffer) | `render/renderer.cpp` |
| `post/` | exposure, tonemap, palette snap, sRGB encode | `render/renderer.cpp` |

Conventions:

- A graphics file holds both stages, `vertex_main` and `fragment_main`; a
  compute file holds one kernel, `main`. File names drop the folder's name
  (`smoke/render/march.hlsl`, not `smoke_march.hlsl`).
- C++ names a shader by its path in this folder (`"smoke/render/march.hlsl"`).
- Resources are declared by slot with the `LUMI_*` macros, never
  `register()`; see `src/shared/shader_shared.h`.
- Slang compiles these files as HLSL. It is stricter than DXC was: a
  `static const` global needs a compile-time initializer and a global of
  resource type cannot be `static` at all (the `LUMI_*` macros use
  `[ForceInline]` properties instead).
- Vertex inputs and outputs get locations in declaration order, not from
  their `TEXCOORDn` numbers, and Slang drops vertex inputs nothing reads.
  Keep an unread input declared if later ones must keep their locations.
- Code and structs shared with C++ live in `src/shared/` and are included
  without a path (`#include "smoke_sim.h"`).
- Don't add a folder named `include`: the staged copy next to the executable
  keeps the shared headers in `shaders/include/`.
