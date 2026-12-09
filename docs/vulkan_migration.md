# Vulkan backend migration plan

Replace SDL_GPU (and SDL_shadercross) with a Vulkan 1.3 renderer written on
`vulkan_raii.hpp`. SDL3 stays for the window, the Vulkan surface, events,
input, paths, timing and logging. Shaders move from HLSL through
SDL_shadercross to HLSL through DXC, then to Slang.

Status: **phases 0-7 done** (on branch `vulkan`); Slang (section 4): S1,
the compiler swap, done; S2 and S3 not started. The plan below was written first; this section records what was
actually built and where it differs.

## Outcome

| | Plan | Built |
|---|---|---|
| Language | C++23 for `std::expected` | Done: `VULKAN_HPP_NO_EXCEPTIONS` + `VULKAN_HPP_USE_STD_EXPECTED`; every `vk::raii` factory result is checked (`vk_take`) |
| Structure | owners hold `vk::raii` members directly | A thin backend instead: `render/gpu.hpp` (opaque objects, plain-C enums), `render/vulkan_backend.hpp` (SDL_GPU-shaped calls), `render/vk_*.cpp` + `vk_internal.hpp` (vk::raii, VMA, DXC). Renderer, particles and smoke ported almost line for line, and nothing outside `vk_*` parses vulkan_raii.hpp |
| Binding model (2.4) | bindless set + push constants | **Done**, with the differences listed at the end of §2.4: one update-after-bind set, one pipeline layout, 16 bytes of push constants. The `bind_*` slot API stayed; it records heap indices, written as a per-stage table into the frame ring. Reference images unchanged |
| Sync (2.5) | `resource_use` tracking + `barrier_batch` per resource | Per resource, without callers declaring anything new: every `vk_texture` / `vk_buffer` keeps its last stages, access and layout; what a pass writes (targets, compute storage textures and buffers, copy destinations) gets a barrier only on a write or layout change, and returns to a rest state at pass end (every reading stage; sampleable textures in `READ_ONLY_OPTIMAL`), so reads bound mid-pass never need one. Clean under synchronization validation. (First built as one full barrier per pass) |
| Destruction (2.6) | `waitIdle` on rare events, retire queue otherwise | Retire queue for everything (timeline-tagged, fixed capacity), so hot reload and resize never stall |
| Uploads (2.7) | shaders read the ring directly | Kept the copy pass (per-frame-slot upload buffers + one barrier); the frame copies a few KB, it does not show in the profiler |
| Hidden / screenshots (2.8) | offscreen LDR target | `--hidden` creates no swapchain and every frame still renders (so GPU particles and smoke advance); screenshots render post into their own target, `--screenshot-ui` adds the overlay |
| Shaders (2.9) | DXC at runtime | DXC at runtime with the same flags shadercross used, plus an on-disk SPIR-V cache keyed by every file a compile read (`build/shader_cache/`), and the Vulkan pipeline cache next to it. Warm start: no compiles; cold: ~3 s for all 70 entry points (was ~16 s through shadercross) |
| Profiling | timestamps in `--bench` | Plus a full profiler: `core/profiler.hpp` (CPU + GPU zone history, headless-tested), `gpu_zone` / `profiler_scope`, and the F2 window / Profiler tab (`editor/profiler_panel.cpp`) |
| Checks | validation, reference images, allocation guard | `--validate` (exit code 4) and `scripts/golden.ps1` in `check.ps1`. The renderer allocation guard is not done |

Measured on an RX 9070 XT: every reference case within tolerance of the
SDL_GPU/D3D12 images (most within a few 8-bit steps on isolated pixels);
`--bench --frames 600 --fixed-frame --hidden` 1.18 ms/frame against 6.96 ms
on SDL_GPU; two `--fixed-frame` runs byte-identical.

---

## 1. Why, and what changes

SDL_GPU limits we hit or are about to hit:

| Limit | Where it bites today |
|---|---|
| 4 uniform buffers per stage | composite already uses 4 fragment UBOs (`composite`, `pixel_art`, `shadow`, `particle_light`); smoke adds more |
| Fixed register spaces per stage, bound slots must have no gaps | the `LUMI_*_BUFFER` macros in `shared/shader_shared.h`, slot counts typed by hand into every `pipeline_recipe` |
| No per-pass GPU timers | `--bench` can only report CPU ms; `docs/particles.md` says so |
| Hidden barriers and resource "cycling" | can't control or see the sync cost of 12 particle and 15 smoke kernels |
| No bindless, no push constants, no buffer device address | every pass binds resources slot by slot |

What Vulkan gives instead:

- **Bindless resources**: one global descriptor set with arrays of textures,
  storage images, buffers and samplers. A shader takes a 32-bit index for
  everything it reads.
- **Push constants**: 128 to 256 bytes per draw or dispatch, which carry those
  indices and the offsets of the per-frame constant blocks.
- Explicit barriers we can see, timestamp queries, debug labels, validation
  layers, and a pipeline cache.

The uniform-buffer limit doesn't get raised; it stops mattering. A pass can
read as many constant blocks as it likes, each one an offset into the
per-frame ring.

### What stays the same

- Everything above `render/`: `render_list`, extraction, sim, the app frame
  loop (`pump_events` -> `simulate` -> `extract_*` -> `renderer::draw`).
- The owner rules: `static create() -> std::optional`, rule of zero, members
  in dependency order, no owner storing a pointer to another owner.
- The pass structure in `renderer::draw` and the order of the passes.
- `src/shared/*.h` shared between C++ and shaders, with the same 16-byte row
  rule and `tests/test_shared_layout.cpp`.
- Runtime shader compilation and **Y** hot reload.
- Every command-line flag and exit code.

---

## 2. Decisions (recommended choices)

### 2.1 Vulkan 1.3 core, no RHI abstraction

The minimum is Vulkan 1.3. These features are required, and device selection
refuses a GPU that lacks any of them:

- `dynamicRendering`: no `VkRenderPass` or framebuffer objects.
- `synchronization2`
- `timelineSemaphore`: one semaphore counts frames, and the same value drives
  the deferred deletion queue.
- Descriptor indexing: `runtimeDescriptorArray`, `descriptorBindingPartiallyBound`,
  `descriptorBindingUpdateAfterBind` for sampled images, storage images and
  storage buffers, and `shaderSampledImageArrayNonUniformIndexing`.
- `multiDrawIndirect`, `drawIndirectFirstInstance`, and `drawIndirectCount`
  (optional to use, nice for particles).
- `shaderStorageImageExtendedFormats`, for the R16F and R32F smoke storage
  images. Also check each format's support at create time, as
  `texture_supports_format` does today.
- `bufferDeviceAddress`: we enable it now but don't depend on it until the
  Slang phase.

Every Windows desktop GPU from the last 8 years supports all of these.

**There will be no backend interface and no `virtual`.** SDL_GPU and Vulkan
never ship side by side (CLAUDE.md: no `virtual` unless two real
implementations exist). The port happens in place on a branch. The SDL build's
screenshots are the reference the Vulkan build is checked against (§5).

### 2.2 vulkan-hpp RAII without exceptions, which needs C++23

Owner classes return `std::optional` and never throw, and per-frame code must
not throw. By default `vk::raii` throws `vk::SystemError`.
`SwapchainKHR::acquireNextImage` and `Queue::presentKHR` even throw
`OutOfDateKHRError` on an ordinary window resize, and both run every frame.

- **Recommended:** move to C++23 and define `VULKAN_HPP_NO_EXCEPTIONS`. The
  `vk::raii` factory functions (`device.createBuffer(...)`, ...) then return
  `std::expected<vk::raii::Buffer, vk::Result>`, which maps one-to-one onto
  our `create()` returning `std::optional`. Use the factory functions only,
  never the throwing `vk::raii::Buffer(device, info)` constructors. Check this
  against `C:\VulkanSDK\1.4.341.1\Include\vulkan\vulkan_raii.hpp` in phase 0:
  the macro is `VULKAN_HPP_RAII_NO_EXCEPTIONS`, and it needs `<expected>`.
- **Fallback if we stay on C++20:** keep exceptions on, catch them only
  inside `create()`, `resize()` and `reload()`, and call acquire and present
  through the raw dispatcher (`vkAcquireNextImageKHR`), which returns a
  `VkResult`.

Other vulkan-hpp settings:

- `VULKAN_HPP_NO_CONSTRUCTORS`, so create-info structs are built with
  designated initializers, the style the code already uses.
- `VULKAN_HPP_NO_SMART_HANDLE`
- `VULKAN_HPP_NO_SPACESHIP_OPERATOR` is not needed.
- Load Vulkan through SDL: `vk::raii::Context(SDL_Vulkan_GetVkGetInstanceProcAddr())`.
  There is no link-time dependency on `vulkan-1.lib`, and SDL already knows
  where the loader is.
- `vulkan_raii.hpp` is a very large header. Give `lumi_render`, `lumi_editor`
  and `lumi` a precompiled header (`target_precompile_headers`). Keep Vulkan
  types out of headers that `sim/` or `tests/` could include; the layer check
  already enforces that. The `vulkan_hpp` C++20 module is a later option, once
  clang-cl and CMake handle it reliably.

**vk::raii and the owner rules.** A `vk::raii::*` child handle stores its
`VkDevice` and a pointer to the `vk::raii::Device`'s dispatcher, which lives
on the heap. Moving the `vk::raii::Device` doesn't move the dispatcher, so
owners holding `vk::raii` members can still be moved, and "no pointer to
another owner" still holds in our code. `vk::raii` handles are themselves
move-only RAII types, so they slot in where `gpu_resource<>` members sit today.

### 2.3 Memory: VMA, wrapped in our own RAII types

`vk::raii` has no allocator. We use VMA (`vk_mem_alloc.h` ships in the SDK,
under `Include/vma`) behind two small types in `render/vk/gpu_memory.hpp`:

```cpp
// A VkBuffer and its VMA allocation; released together.
class gpu_buffer { ... VmaAllocator m_allocator; VkBuffer m_buffer; VmaAllocation m_allocation;
                   void* m_mapped; vk::DeviceSize m_size; uint32_t m_bindless_index; };
// Same for images, plus a default view and its tracked state (§2.5).
class gpu_texture { ... };
```

They keep the names `gpu_buffer` and `gpu_texture`, so `gbuffer`,
`shadow_map`, `frame_state`, `particle_system` and `smoke_system` change in
how they create resources but not in which members they have. Samplers,
pipelines, shader modules, command pools, fences and semaphores become
`vk::raii::*` directly.

### 2.4 Bindless binding model

There is one pipeline layout for every graphics and compute pipeline:

```
set 0 (update-after-bind, partially bound, created once):
  binding 0: Texture2D / Texture3D       g_textures[4096]          sampled images
  binding 1: RWTexture*                  g_storage_images[1024]
  binding 2: ByteAddressBuffer / RW...   g_buffers[4096]           every storage buffer
  binding 3: SamplerState                g_samplers[16]            immutable samplers
push constants: 128 bytes, every stage
```

- Creating a `gpu_texture` or `gpu_buffer` takes a slot from a fixed-size
  free list (`descriptor_heap`), writes its descriptor once, and returns the
  index. Destroying it hands the slot back through the deletion queue (§2.6).
  Nothing is written per frame.
- Slot 0 of each array holds a default resource (1x1 black texture, an empty
  buffer). An unported or optional input such as the shadow atlas with
  `--cascades 0` or smoke with `--no-smoke` points at it, with no special
  case and no "shader expects N samplers" mismatch.
- Samplers are a fixed set, chosen once: point clamp, linear clamp, linear
  wrap, shadow compare. They're immutable in the layout and named by
  `SAMPLER_*` constants in a shared header.
- **Per-frame constants** (camera, composite, shadow, pixel art, post,
  palette, particle frame, smoke...) replace `push_*_uniform_data`. They're
  bump-allocated into the frame's upload ring (§2.7), and the pass gets their
  byte offset in a push constant. The shader reads
  `g_buffers[FRAME_RING].Load<composite_constants>(pc.composite)`.
- **Per-draw data** (object index, first sprite, cascade, light count) goes
  straight into push constants.
- Each pass declares its push-constant block in a shared header
  (`shared/push_constants.h`), checked with `static_assert(sizeof <= 128)`
  and `test_shared_layout.cpp`.

In `shader_shared.h`, the `LUMI_*_BUFFER(type, name, slot)` macros and their
register spaces go away. In their place is one bindless prelude
(`shared/bindless.h`) that declares the global set and accessors:
`get_texture2d(i)`, `get_buffer(i)`, `load_frame<T>(offset)`. A
`pipeline_recipe` no longer carries uniform, storage or sampler counts. It is
file, entry points and fixed-function state, and nothing else.

Why storage buffers rather than bindless UBO arrays or descriptor buffers:
`ByteAddressBuffer.Load<T>` works the same in DXC and Slang, has no 64 KB UBO
range limit, and on desktop GPUs costs about the same for blocks of this size.
`VK_EXT_descriptor_buffer` can be revisited later if writing descriptors ever
shows up in a profile. It won't at these counts.

**As built** (`src/shared/shader_shared.h`, `render/vk_commands.cpp`), and
where it differs from the plan above:

- Six arrays in set 0: 2D and 3D sampled textures, samplers, 2D and 3D
  storage textures, storage buffers. 2D and 3D are separate arrays so slot 0
  of each can hold a dummy of the right dimension.
- Samplers stay ordinary objects, not a fixed immutable set: the renderer
  creates them as before, and each takes a slot.
- The `bind_*` / `push_*_uniform_data` slot API stayed, so no renderer code
  changed. Binding writes heap indices into a `gpu_stage_bindings` per
  stage; a draw whose bindings changed copies that table into the frame's
  uniform ring, and the push constants say where.
- Uniform blocks are read as `StructuredBuffer<T>` elements of the ring (a
  push lands at a multiple of its own size), not `ByteAddressBuffer.Load`.
  DXC folds a structured-buffer read through a static alias into direct
  loads, so `Composite.field` keeps working in shader bodies and
  dynamically indexed arrays (palette, cascades) are never copied.
  `Load<T>` and buffer-device-address pointers both copied whole arrays into
  function-local memory.
- `shared/bindless.h` did not become a separate header: the heap declarations
  live in `shader_shared.h` with the `LUMI_*` declaration macros (by slot,
  e.g. `LUMI_FRAGMENT_TEXTURE2D(float4, Albedo, AlbedoSampler, 0)`). Raw heap
  access is `LUMI_TEXTURE2D_HEAP` and friends with
  `vulkan_backend::texture_index`.
- Reflection stays, as a check: a shader declaring anything outside the heap
  (a leftover `register()`) fails to create, with its set and binding.

### 2.5 Synchronization: tracked resource state, not a render graph

Today SDL_GPU inserts every barrier for us. The frame has a fixed pass order
and runs on one queue, so we don't need a render graph. Instead:

- Every `gpu_texture` and `gpu_buffer` records its last use as a
  `resource_use` enum: `color_target`, `depth_target`, `depth_read`,
  `sampled_fragment`, `sampled_compute`, `storage_read_compute`,
  `storage_write_compute`, `indirect_args`, `transfer_dst`, `transfer_src`,
  `present`, ... with an enum + table in `render/vk/resource_use.hpp`.
- `barrier_batch` is a fixed-capacity stack object: `use(texture, new_use)`
  appends a `VkImageMemoryBarrier2` only when the use changes (or when
  write -> write needs ordering), and `flush(cmd)` issues one
  `vkCmdPipelineBarrier2`. Each pass starts by declaring what it reads and
  writes:

  ```cpp
  barrier_batch b;
  b.use(m_gbuffer.albedo(), resource_use::sampled_fragment);
  b.use(m_shadow_map.atlas(), resource_use::depth_read);
  b.use(m_scene_hdr, resource_use::color_target);
  b.flush(cmd);
  ```
- The table that maps a `resource_use` to (stage, access, layout) is pure
  data. It sits in `core/` as plain enums and integers, so a headless test
  can check which pairs need a barrier.
- Compute -> compute chains on the same buffer (the particle scan, sort,
  pressure iterations) use `b.use(buffer, storage_write_compute)` on both
  sides, which always emits an execution + memory barrier.
- `--validate` runs with the synchronization validation layer enabled, and
  `check.ps1` runs it (§5), so a missing barrier turns into a failing check
  instead of a flicker.

A render graph is still possible later, if passes start getting reordered at
runtime. Nothing here rules one out.

### 2.6 Frames in flight and deferred destruction

- `FRAMES_IN_FLIGHT = 2`. Each frame slot has a command pool and a primary
  command buffer, an upload ring slice, a timestamp query pool, and a
  swapchain-acquire semaphore. There is one render-finished semaphore *per
  swapchain image*, not per frame, as the validation layer requires.
- One timeline semaphore counts submitted frames. Waiting for slot `i` means
  waiting for value `frame - FRAMES_IN_FLIGHT`.
- SDL used to defer releasing an object until the GPU was done with it; with
  Vulkan we do that ourselves:
  - **Rare events** (shader hot reload, window resize, shadow atlas
    resolution change, level reload) call `device.waitIdle()` and replace the
    object directly. This is the simplest correct choice, and none of these
    are on the hot path.
  - **Runtime** retirements (a texture replaced while the game runs, a freed
    bindless slot) go into a fixed-capacity `retire_queue` tagged with the
    timeline value, and are dropped once the GPU passes it. The queue logic
    is a template in `core/` and tested headless. The Vulkan part only
    supplies the element type.

### 2.7 Uploads

- **Per-frame streams** (object constants, indirect commands, sprites,
  lights, shadow draws, particle spawns, force fields, smoke obstacles,
  impulses) and the per-frame constant blocks go into one persistently mapped
  `upload_ring` buffer per frame slot. It is host-visible, preferring
  device-local + host-visible (ReBAR) memory when VMA offers it. **Shaders
  read it directly**, so there is no copy pass for per-frame data at all.
  `upload_arena::alloc<T>()` keeps its API, and `copy()` disappears for
  these streams.
- Buffers that the GPU itself writes or that have to stay device-local
  (indirect args written by compute, particle pools, mesh arenas) are
  `gpu_buffer`s. They're filled through a staging copy at load time
  (`gpu_upload.cpp`), and through a frame-slot staging range when a stream
  has to land in device-local memory.
- Texture upload is a staging buffer, then `copyBufferToImage`, then a
  barrier to `sampled_fragment`. It's batched into one immediate submit at
  load, as `upload_to_gpu_buffer` does today.

### 2.8 Swapchain, present, `--hidden` and screenshots

- `post/post.hlsl` writes into an **offscreen LDR target**
  (`R8G8B8A8_UNORM`, owned by the renderer) instead of straight into the
  swapchain. A blit copies it into the swapchain image, and ImGui draws on
  top of that.
  - `--screenshot` reads the offscreen target, so "scene only, no ImGui"
    comes for free and doesn't depend on the swapchain format.
  - With `--hidden`, **no surface and no swapchain are created**, and the
    frame loop never presents. Some drivers block or fail when acquiring
    from a hidden window, and CI and agents shouldn't need a desktop.
- The swapchain format is `B8G8R8A8_UNORM` (not `_SRGB`), because `post/post.hlsl`
  does the sRGB encode itself. The existing "swapchain is sRGB; output will
  be encoded twice" check moves to swapchain creation.
- Present mode is FIFO by default, with MAILBOX available behind a flag.
  `--bench` uses IMMEDIATE when it's available, so the numbers aren't
  vsync-bound.
- When acquire or present returns `eErrorOutOfDateKHR` or `eSuboptimalKHR`,
  or SDL sends `SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED`, we wait for the device
  to go idle, recreate the swapchain, then recreate the size-dependent
  targets (`gbuffer::resize`, smoke march targets).
- **Clip space:** SDL_GPU follows D3D conventions (NDC +Y up, depth 0..1,
  texture origin top-left). We keep that by using a **negative viewport
  height** (core since Vulkan 1.1), which means no shader or matrix changes.
  The shadow-atlas tile viewports follow the same rule.

### 2.9 Shaders: DXC first, Slang second

Keep the backend switch and the language switch apart, so a broken image has
one possible cause.

- **Phase A, DXC to SPIR-V.** Today's HLSL already goes HLSL -> DXC -> SPIR-V
  on SDL_GPU's Vulkan path, inside shadercross, so the language carries over
  unchanged. Only the binding declarations change (§2.4). We compile at
  runtime through `dxcompiler.dll` from the SDK (`IDxcCompiler3`, with
  `-spirv -fspv-target-env=vulkan1.3 -fvk-use-dx-layout -I <shared>`) and
  keep hot reload. Graphics stages no longer need hand-typed resource counts
  and compute stages no longer need reflection, because the layout is global.
- **Phase B, Slang** (§4) is a separate migration that starts once the
  Vulkan port is at parity.

### 2.10 ImGui

`imgui_impl_sdlgpu3.cpp` is replaced by `imgui_impl_vulkan.cpp`, with
`UseDynamicRendering = true` and the swapchain's colour format.
`imgui_impl_sdl3.cpp` stays. ImGui gets its own small descriptor pool for the
font and any `ImTextureID`s; it doesn't use the bindless set. In `--hidden`
mode the overlay still builds its UI, so editor code runs, but nothing is
recorded.

---

## 3. Phases

Each phase leaves a build that runs and that `check.ps1` can verify. Phases 1
to 7 happen on a branch (`vulkan`). `master` stays on SDL_GPU until phase 7
merges.

### Phase 0: Baseline and prep (still on SDL_GPU, on `master`)

1. **Land the smoke work first.** `stash@{0}` touches 72 files and adds 15
   compute kernels. Porting it from inside a stash means porting it twice. If
   SDL_GPU limits are what's blocking it, commit what works now and finish
   the rest on Vulkan.
2. **Golden images.** Add `scripts/golden.ps1`. It runs a fixed set of scenes
   with `--frames N --fixed-frame --hidden --screenshot` across a few views,
   writes the PNGs to `tests/golden/` with a manifest, and records `--bench`
   JSON:

   | Case | Purpose |
   |---|---|
   | default, 120 frames | everything |
   | `--cascades 0` / `4` | shadows |
   | `--view 1..12` | each G-buffer target, particle light and overdraw, smoke views |
   | `--no-smoke` | particles alone |
   | `--tonemap none`, `--palette X` | post |
   | `--replay jump.lumiinput` | moving player, sprites |
3. **`scripts/compare_images.py`**: per-pixel difference with a tolerance,
   which writes a diff PNG and exits non-zero above the threshold. The SDL
   build ran on D3D12, so expect sub-LSB differences, not exact equality.
4. Decide C++20 vs C++23 (§2.2). If C++23: bump `CMAKE_CXX_STANDARD`, build,
   and run the full check before any Vulkan code goes in.
5. Confirm on the target machine that the SDK's `vulkan_raii.hpp`, VMA, DXC
   and Slang are present (Vulkan SDK 1.4.341.1 is). Add a `find_package(Vulkan)`
   requirement on the DXC and Slang components to `good-to-know.txt`.

### Phase 1: Device bring-up (clear colour + ImGui)

New directory `src/render/vk/`, still part of `lumi_render`:

| File | Owner | Holds |
|---|---|---|
| `vk/vulkan_context.hpp/.cpp` | `vulkan_context` | `vk::raii::Context`, instance, debug messenger, physical device selection, device, graphics+compute queue, VMA allocator, pipeline cache (loaded from and saved to disk) |
| `vk/swapchain.hpp/.cpp` | `swapchain` | surface, swapchain, image views, per-image render-finished semaphores, recreate |
| `vk/frame_ring.hpp/.cpp` | `frame_ring` | per-slot command pools and buffers, acquire semaphores, timeline semaphore, timestamp pools |
| `vk/debug.hpp` | free functions | `begin_label(cmd, name)` / `end_label` (RAII `scoped_label`), object names |

- `sdl_backend` shrinks to `platform_window`: SDL init, window with
  `SDL_WINDOW_VULKAN`, `SDL_Vulkan_GetInstanceExtensions`,
  `SDL_Vulkan_CreateSurface`, relative mouse mode and window size. Every
  `SDL_GPU*` member function goes away. App member order becomes
  `m_window` -> `m_vulkan` -> `m_swapchain` -> everything else.
- Validation layers and the debug messenger are on in Debug builds and with
  `--validate`. The messenger counts errors, and `--frames N` exits with a
  **new exit code 4** when the count is non-zero.
- `imgui_overlay` moves to the Vulkan backend.
- **Done when:** the window clears to a colour, ImGui's Tools window works,
  resizing and minimizing don't trip validation, and
  `--frames 60 --hidden --validate` exits 0.

During phases 1 to 4, `renderer.cpp` is compiled out
(`LUMI_RENDERER_PORTED` or a stub `draw()`), and passes come back one at a
time.

### Phase 2: Resources, bindless, uploads

- `vk/gpu_memory.hpp`: `gpu_buffer`, `gpu_texture` (VMA, bindless slot,
  tracked `resource_use`).
- `vk/descriptor_heap.hpp`: the global set, its layout, the single pipeline
  layout, the fixed samplers, slot free lists. The free-list logic is a
  template in `core/` (`core/slot_allocator.hpp`) and tested.
- `vk/barriers.hpp`: `resource_use` table (in `core/`) and `barrier_batch`.
- `vk/retire_queue`: core template plus Vulkan element type.
- `upload_arena` becomes the per-slot `upload_ring` (§2.7). `gpu_upload.cpp`
  does the staging copies and texture uploads at load time.
- `render_resources`: texture and mesh arenas on the new types.
  `shader_upload_desc` and `get_or_upload_shader` go away (the shader pool
  was SDL_GPU-specific; check that nothing in `assets/` still needs it).
- `shared/gbuffer_layout.h`: the `SDL_GPU_TEXTUREFORMAT_*` constants inside
  `#ifdef __cplusplus` become `VkFormat` values. Check every other shared
  header for SDL types (`particle_constants.h`, `particle_light.h` include
  some).
- Remove `gpu_resource.hpp`.
- **Tests (headless):** slot allocator, retire queue, `resource_use` barrier
  table, upload ring alignment and wrap. **Done when:** the demo level's
  meshes and textures upload with validation clean.

### Phase 3: Shader compiler and pipelines

- `vk/shader_compiler.hpp/.cpp` (owner): DXC instance, include handler for
  `get_shader_include_dir()`, `compile(file, entry, stage) -> std::optional<spirv>`,
  and errors in the log in the same format as today.
- `shared/shader_shared.h` becomes the bindless prelude (§2.4), and
  `shared/push_constants.h` holds one push block per pass.
- `pipeline_recipe` keeps the same table shape, minus the resource counts.
  `create_*_pipeline` builds `vk::GraphicsPipelineCreateInfo` with a
  `vk::PipelineRenderingCreateInfo` (the target formats). Compute kernels
  (`particle_system::KERNEL_FILES`, the smoke kernels) build
  `vk::ComputePipelineCreateInfo` against the same layout.
- Hot reload keeps its behaviour (stamp, keep the old pipeline on failure,
  force everything on a shared-header change), with a `waitIdle()` before the
  swap (§2.6).
- **Done when:** every `.hlsl` compiles to SPIR-V and builds a pipeline at
  startup, and **Y** reloads it.

### Phase 4: Geometry, composite, post, screenshot

- Port the shader side of `mesh`, `sprite`, `composite`, `post` (bindings
  only) and the C++ passes in `renderer::draw`: `beginRendering` with the
  G-buffer attachments, the indirect multi-draw of meshes and boxes, sprite
  runs (texture index in push constants instead of rebinding), the
  full-screen composite into HDR, post into the offscreen LDR target, blit to
  swapchain, ImGui.
- Draw ids: keep `m_draw_id_buffer` for now so `geometry/mesh.hlsl` doesn't change.
  Later option: `SV_DrawIndex` / `gl_DrawID` from multi-draw indirect, and
  drop the buffer.
- `screenshot.cpp`: copy the offscreen target to a readback buffer, wait on
  the timeline, write the PNG. Exit codes are unchanged.
- **Done when:** golden cases with `--cascades 0 --no-smoke` and particles
  off match within tolerance, and G-buffer views 1 to 6 match.

### Phase 5: Shadows

- The shadow atlas as a `gpu_texture` in depth format, a `depth_target` ->
  `depth_read` transition, per-cascade viewport and scissor (negative-height
  rule), depth bias and depth clamp (`depthClampEnable`, which replaces "depth
  clip off").
- `shadow/mesh.hlsl`, `shadow/sprite.hlsl`, `shadow/particle.hlsl`.
- **Done when:** the `--cascades 1..4` goldens and the Shadow cascades view
  match.

### Phase 6: Particles (compute heavy)

- Port the 12 particle kernels and `particle_system`'s compute passes. The
  barriers between emit -> simulate -> light volume -> scan
  (reduce/blocks/scatter) -> sort (local/global) are the main risk. Declare
  every buffer's use per dispatch with `barrier_batch`, and run sync
  validation.
- Indirect args: `indirect_args` use before `drawIndirect` and
  `dispatchIndirect`.
- Depth-buffer collision reads last frame's G-buffer. That needs the
  G-buffer depth in `sampled_compute` at the start of the frame, and the
  barrier comes from the tracked state of last frame's last use.
- **Done when:** the particle goldens match, the two-run byte-identical
  `--fixed-frame` check still holds, and sync validation is clean.

### Phase 7: Smoke, then cleanup and merge

- Port `smoke_system`: 15 kernels, 3D storage images, ping-pong textures
  (swapping indices is now free, since the bindless index travels in the
  push constant), the march and resolve passes, and smoke shadow in
  composite.
- **Timestamps:** wrap each pass in a `gpu_timer` scope that writes
  timestamps into the frame slot's query pool, read back one frame later.
  `--bench` JSON gains `gpu_ms` per pass. Update `docs/particles.md` and
  `docs/volumetric_smoke.md` costs.
- **Remove:** SDL_shadercross from `deps/CMakeLists.txt`,
  `scripts/build_deps.ps1`, the top-level `CMakeLists.txt`, and the
  dxcompiler copy step (now copied from the SDK). `deps/` builds SDL3 only,
  which takes minutes off a clean setup. Remove `imgui_impl_sdlgpu3`.
- **Docs:**
  - `CLAUDE.md`: the stack line, commands (`--validate`, exit code 4),
    layers table (`render/vk/`, Vulkan + VMA), GPU passes description, and
    gotchas (replace the D3D12 pitfalls with Vulkan ones: negative viewport,
    UNORM swapchain, `waitIdle` before replacing objects, bindless slot 0).
  - `docs/recipes.md`: "Add a render pipeline", "Add a particle compute
    kernel", "Add a GPU-shared constant block" (push blocks), "Add per-frame
    GPU data" (upload ring), and a new "Add a bindless resource" and "Add a
    `resource_use`".
  - `good-to-know.txt` (Vulkan SDK version, DLLs) and `ENGINE_PLAN.md`
    (status).
- **Merge criteria:** all goldens within tolerance; `check.ps1` green,
  including the new validation step; `--bench` overall no slower than the
  phase 0 baseline; no heap allocation inside `renderer::draw` after warm-up
  (below).

### Ongoing checks added to `check.ps1`

| Stage | What it proves |
|---|---|
| `--frames 120 --fixed-frame --hidden --validate` (with sync validation) | no validation or sync errors |
| golden compare (`scripts/golden.ps1 -Compare`) | the image didn't change unintentionally |
| allocation guard: a counting `operator new` in lumi, armed after frame 10 under `--frames`, exits non-zero when `renderer::draw` allocates | the "nothing allocates per frame" rule now covers the renderer, not only sim + extraction. Watch for `vk::raii` calls that return `std::vector` (`getQueryPoolResults`, `allocateCommandBuffers`) and use the array or C overloads in per-frame code |

---

## 4. Slang migration (after phase 7)

Slang ships in the same SDK (`slangc.exe`, `slang.dll`, `Include/slang`). It
accepts most HLSL as-is, so this can happen one file at a time.

1. **S1, compiler swap.** `shader_compiler` uses the Slang API (`IGlobalSession`,
   one `ISession` with the SPIR-V target, `-I shared`, and matrix layout
   column-major to match `float4x4`). It compiles the existing `.hlsl` files
   unchanged, keeping DXC as a fallback per file until every file compiles,
   then drops DXC. Check the goldens. Watch for reserved-word clashes (the
   smoke notes list `point`, `sampler_state`, `step`, `length` for HLSL;
   Slang adds a few more, such as `this`, `extension`, `import`, `module`).

   **Done** (Slang 2026.17, Vulkan SDK 1.4.363). As built:
   - Every file compiled unchanged except for `shader_shared.h`, so there
     was no per-file DXC fallback; DXC and SDL_shadercross are gone.
   - Slang rejects the `static const` aliases DXC folded (initializers must
     be compile-time constants, and resource-typed globals cannot be
     `static`). The `LUMI_*` macros now declare `[ForceInline]` global
     properties. Without `ForceInline` a getter returns the uniform block by
     value and copies its arrays into function memory; inlined, the reads
     are direct loads as before.
   - One fresh `ISession` per compile, the global session shared; a
     recording `ISlangFileSystem` gives the cache its dependency hashes the
     way DXC's include handler did.
   - Slang drops vertex inputs nothing reads (DXC kept them with
     `-fspv-preserve-interface`; Slang has no equivalent), so the mesh
     pipeline no longer describes the unread `uv` attribute.
   - Goldens match the DXC build (no pixel over tolerance) and `--bench` GPU
     time is unchanged (1.52 vs 1.53 ms). Cold compile of every entry point
     ~4.9 s with validation on.
   - Slang 2026.1 (SDK 1.4.341) crashes generating SPIR-V for the smoke
     shaders; CMake requires 2026.17.
2. **S2, modules.** Rename the files to `.slang`. `src/shared/*.h` keeps
   working as `#include` for structs shared with C++. Shader-only libraries
   (`lighting.h`, `sky.h`, `tonemap.h`, `particle_math.h`, the smoke maths)
   become `module`s and are `import`ed, which caches compiled modules and
   speeds up hot reload. Hot reload tracks module dependencies through Slang's
   dependency list instead of "any shared header changed: recompile
   everything".
3. **S3, language features where they pay off.**
   - Pointers (`ConstBufferPointer<T>` / `T*`) through buffer device address
     replace "ring buffer index + byte offset" in push constants.
   - Interfaces and generics for light types and particle blends instead of
     `switch` on `LIGHT_TYPE_*`. One dispatch site, still static.
   - Reflection: generate `push_constants.h` layout checks, or check the C++
     structs against reflected sizes in a test.
   - Optionally, generate the C++ side of shared structs from Slang
     reflection instead of keeping the `#ifdef __cplusplus` header. Decide
     after S2: the current shared-header approach works and is already
     tested.

---

## 5. Risks and mitigations

| Risk | Mitigation |
|---|---|
| Missing or wrong barriers: flicker that only happens on some GPUs | tracked `resource_use` + `barrier_batch`, sync validation in `check.ps1`, the particle and smoke phases verified on their own |
| Y-flip or winding mismatch after leaving SDL's conventions | negative viewport height, decided once in phase 1, checked by the phase 4 goldens |
| Destroying an object the GPU is still using (SDL used to defer this) | `waitIdle()` before rare replacements, `retire_queue` for runtime ones, validation catches the rest |
| Exceptions leaking into per-frame code | `VULKAN_HPP_NO_EXCEPTIONS` + C++23, or the raw acquire and present path (§2.2) |
| `vulkan_raii.hpp` compile time | PCH, Vulkan types only in `render/` and `editor/` |
| Big-bang branch drifting from `master` | land smoke first, freeze renderer features on `master` during the port, keep phases short and merge `master` into `vulkan` at each phase boundary |
| D3D12 vs Vulkan output differences make the goldens noisy | tolerance plus a diff PNG; regenerate the goldens on the Vulkan build only after a human looks at the diffs |

---

## 6. Open decisions

1. **C++23** (recommended) or C++20 with exceptions caught at `create()`
   (§2.2).
2. **Land the smoke work on SDL_GPU first** (recommended), or port it
   straight from the stash.
3. **Minimum Vulkan 1.3**, or also require 1.4 or
   `VK_KHR_push_descriptor` / `maintenance5`. Not needed for this plan.
4. **Precompiled SPIR-V for release builds** (a CMake step running
   `slangc`), or always compile at runtime. Runtime-only is fine until there
   is a shipping build.
