#include "render/renderer.hpp"

#include <algorithm>
#include <cstddef>
#include <filesystem>
#include <vector>

#include "render/frame_state.hpp"
#include "render/gpu_upload.hpp"
#include "render/imgui_overlay.hpp"
#include "render/render_list.hpp"
#include "shared/object_constants.h"

namespace {

// Shader source lives in assets/shaders/*.hlsl, staged next to the executable
// by CMake and read at startup; these are the file names inside that directory.
constexpr const char* MESH_VERTEX_SHADER_FILE   = "mesh.vert.hlsl";
constexpr const char* MESH_FRAGMENT_SHADER_FILE = "mesh.frag.hlsl";
constexpr const char* SPRITE_VERTEX_SHADER_FILE   = "sprite.vert.hlsl";
constexpr const char* SPRITE_FRAGMENT_SHADER_FILE = "sprite.frag.hlsl";

// Vertices per sprite quad: two triangles, expanded in sprite.vert.hlsl.
constexpr uint32_t SPRITE_QUAD_VERTEX_COUNT = 6;

// Write time of one file in the shader directory, as a raw tick count. A file
// that cannot be stat'd reads as 0, which makes a deleted-then-restored shader
// register as changed rather than wedging the reload.
int64_t shader_file_write_time(const char* file)
{
    std::error_code error;
    const auto      stamp = std::filesystem::last_write_time(
        std::filesystem::path(lumi::sdl_backend::get_shader_dir()) / file,
        error);
    return error ? 0 : static_cast<int64_t>(stamp.time_since_epoch().count());
}

// Newest write time across the shared CPU/GPU headers. The whole directory is
// folded together rather than parsing #include lines: those headers are shared
// with the C++ side, so editing one changes what the shaders compile to without
// any .hlsl file being touched.
int64_t shared_header_write_time()
{
    std::error_code error;
    int64_t         newest = 0;

    std::filesystem::directory_iterator include_dir(
        lumi::sdl_backend::get_shader_include_dir(), error);
    if (error)
        return 0;

    for (const auto& entry : include_dir) {
        const auto stamp =
            std::filesystem::last_write_time(entry.path(), error);
        if (!error)
            newest = std::max(
                newest, static_cast<int64_t>(stamp.time_since_epoch().count()));
    }
    return newest;
}

}  // namespace

namespace lumi {

namespace {
SDL_GPUTexture* create_depth_texture(sdl_backend& backend, Uint32 width,
                                     Uint32 height)
{
    SDL_GPUTextureCreateInfo create_info{};
    create_info.type                 = SDL_GPU_TEXTURETYPE_2D;
    create_info.format               = SDL_GPU_TEXTUREFORMAT_D16_UNORM;
    create_info.width                = width;
    create_info.height               = height;
    create_info.layer_count_or_depth = 1;
    create_info.num_levels           = 1;
    create_info.sample_count         = SDL_GPU_SAMPLECOUNT_1;
    create_info.usage = SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET;

    return backend.create_texture(create_info);
}

// Builds the scene pipeline from stages the caller already compiled. Split out
// of renderer_init so a shader reload can rebuild it on its own, leaving the
// buffers and depth texture alone; the shaders stay owned by the caller, which
// reuses them across reloads.
SDL_GPUGraphicsPipeline* create_mesh_pipeline(sdl_backend&   backend,
                                              SDL_GPUShader* vertex_shader,
                                              SDL_GPUShader* fragment_shader)
{
    SDL_GPUVertexBufferDescription vertex_buffer_descs[2]{};
    vertex_buffer_descs[0].slot       = 0;
    vertex_buffer_descs[0].pitch      = sizeof(mesh_vertex);
    vertex_buffer_descs[0].input_rate = SDL_GPU_VERTEXINPUTRATE_VERTEX;
    // Draw id: one uint per indirect draw command, stepped once per instance
    // rather than per vertex so every vertex of a given draw reads the same
    // id — vertex fetch for instance-rate data is offset by a draw's
    // first_instance uniformly across backends, unlike SV_InstanceID.
    vertex_buffer_descs[1].slot       = 1;
    vertex_buffer_descs[1].pitch      = sizeof(uint32_t);
    vertex_buffer_descs[1].input_rate = SDL_GPU_VERTEXINPUTRATE_INSTANCE;
    vertex_buffer_descs[1].instance_step_rate = 1;

    // Mirrors mesh_vertex field for field; the loader converts every source
    // file to that layout so this never has to vary per mesh.
    SDL_GPUVertexAttribute attributes[5]{};
    attributes[0].location    = 0;
    attributes[0].buffer_slot = 0;
    attributes[0].format      = SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3;
    attributes[0].offset      = offsetof(mesh_vertex, position);
    attributes[1].location    = 1;
    attributes[1].buffer_slot = 0;
    attributes[1].format      = SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3;
    attributes[1].offset      = offsetof(mesh_vertex, normal);
    attributes[2].location    = 2;
    attributes[2].buffer_slot = 0;
    attributes[2].format      = SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2;
    attributes[2].offset      = offsetof(mesh_vertex, uv);
    attributes[3].location    = 3;
    attributes[3].buffer_slot = 0;
    attributes[3].format      = SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4;
    attributes[3].offset      = offsetof(mesh_vertex, color);
    attributes[4].location    = 4;
    attributes[4].buffer_slot = 1;
    attributes[4].format      = SDL_GPU_VERTEXELEMENTFORMAT_UINT;
    attributes[4].offset      = 0;

    SDL_GPUColorTargetDescription color_target_desc{};
    color_target_desc.format = backend.get_swapchain_texture_format();

    SDL_GPUGraphicsPipelineCreateInfo pipeline_info{};
    pipeline_info.vertex_shader   = vertex_shader;
    pipeline_info.fragment_shader = fragment_shader;
    pipeline_info.vertex_input_state.vertex_buffer_descriptions =
        vertex_buffer_descs;
    pipeline_info.vertex_input_state.num_vertex_buffers    = 2;
    pipeline_info.vertex_input_state.vertex_attributes     = attributes;
    pipeline_info.vertex_input_state.num_vertex_attributes = 5;
    pipeline_info.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
    // Nothing here depends on winding, and culling would hide geometry from any
    // mesh authored with the other one.
    pipeline_info.rasterizer_state.cull_mode            = SDL_GPU_CULLMODE_NONE;
    pipeline_info.target_info.color_target_descriptions = &color_target_desc;
    pipeline_info.target_info.num_color_targets         = 1;
    pipeline_info.target_info.depth_stencil_format =
        SDL_GPU_TEXTUREFORMAT_D16_UNORM;
    pipeline_info.target_info.has_depth_stencil_target   = true;
    pipeline_info.depth_stencil_state.enable_depth_test  = true;
    pipeline_info.depth_stencil_state.enable_depth_write = true;
    pipeline_info.depth_stencil_state.compare_op =
        SDL_GPU_COMPAREOP_LESS_OR_EQUAL;

    return backend.create_graphics_pipeline(pipeline_info);
}

// Builds the sprite pipeline. There is no vertex input at all - the quad is
// generated from SV_VertexID and everything else comes from the sprite
// storage buffer - and no blending, since the fragment stage discards
// transparent texels. Depth is tested and written like the meshes, so sprites
// and 3D geometry occlude each other correctly in either draw order.
SDL_GPUGraphicsPipeline* create_sprite_pipeline(sdl_backend&   backend,
                                                SDL_GPUShader* vertex_shader,
                                                SDL_GPUShader* fragment_shader)
{
    SDL_GPUColorTargetDescription color_target_desc{};
    color_target_desc.format = backend.get_swapchain_texture_format();

    SDL_GPUGraphicsPipelineCreateInfo pipeline_info{};
    pipeline_info.vertex_shader   = vertex_shader;
    pipeline_info.fragment_shader = fragment_shader;
    pipeline_info.primitive_type  = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
    pipeline_info.rasterizer_state.cull_mode            = SDL_GPU_CULLMODE_NONE;
    pipeline_info.target_info.color_target_descriptions = &color_target_desc;
    pipeline_info.target_info.num_color_targets         = 1;
    pipeline_info.target_info.depth_stencil_format =
        SDL_GPU_TEXTUREFORMAT_D16_UNORM;
    pipeline_info.target_info.has_depth_stencil_target   = true;
    pipeline_info.depth_stencil_state.enable_depth_test  = true;
    pipeline_info.depth_stencil_state.enable_depth_write = true;
    pipeline_info.depth_stencil_state.compare_op =
        SDL_GPU_COMPAREOP_LESS_OR_EQUAL;

    return backend.create_graphics_pipeline(pipeline_info);
}

SDL_GPUSampler* create_sprite_sampler(sdl_backend& backend)
{
    SDL_GPUSamplerCreateInfo info{};
    info.min_filter     = SDL_GPU_FILTER_NEAREST;
    info.mag_filter     = SDL_GPU_FILTER_NEAREST;
    info.mipmap_mode    = SDL_GPU_SAMPLERMIPMAPMODE_NEAREST;
    info.address_mode_u = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
    info.address_mode_v = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
    info.address_mode_w = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
    return backend.create_sampler(info);
}

// The GPU form of one sprite_draw: the quad stands on the bottom-centre of the
// draw's box, halfway into its depth.
sprite_instance make_sprite_instance(const sprite_draw& draw)
{
    sprite_instance instance{};
    instance.anchor  = {draw.min.x + draw.size.x * 0.5f, draw.min.y,
                        draw.min.z + draw.size.z * 0.5f, 1.0f};
    instance.size    = {draw.quad_size.x, draw.quad_size.y, 0.0f, 0.0f};
    instance.uv_rect = draw.uv_rect;
    instance.tint    = draw.tint;
    return instance;
}

// The model matrix that fits a mesh's own bounds into a world-space box, so a
// model authored at any scale lands exactly where the gameplay box says it is.
// Axes the mesh has no extent along (a flat plane, a single point) are left
// unscaled rather than blowing up to infinity.
float4x4 fit_bounds_to_box(const float3& bounds_min, const float3& bounds_max,
                           const float3& target_min, const float3& target_size)
{
    const float3 extent     = bounds_max - bounds_min;
    const float  size[3]    = {target_size.x, target_size.y, target_size.z};
    const float  source[3]  = {extent.x, extent.y, extent.z};
    const float  origin[3]  = {target_min.x, target_min.y, target_min.z};
    const float  minimum[3] = {bounds_min.x, bounds_min.y, bounds_min.z};

    float4x4 model = float4x4::identity();
    for (int axis = 0; axis < 3; ++axis) {
        const float scale =
            source[axis] > 1e-6f ? size[axis] / source[axis] : 1.0f;
        model.m[axis * 4 + axis] = scale;
        model.m[12 + axis]       = origin[axis] - minimum[axis] * scale;
    }
    return model;
}

// Per-draw constants for `model`, tinted by `color`. `lighting` is 1 for lit
// meshes and 0 for boxes, whose unit cube carries its own per-face brightness.
object_constants make_object_constants(const float4x4& model, const float4& color,
                                       float lighting)
{
    object_constants constants{};
    constants.model = model;

    float normal_scale[3];
    for (int axis = 0; axis < 3; ++axis) {
        const float scale  = model.m[axis * 4 + axis];
        normal_scale[axis] = scale != 0.0f ? 1.0f / scale : 1.0f;
    }
    constants.normal_scale = {normal_scale[0], normal_scale[1], normal_scale[2],
                              lighting};
    constants.base_color   = color;
    return constants;
}

// Pushes one lit draw per primitive of `mesh`, each tinted by its material's
// base colour. All or nothing: returns false, pushing nothing, when the list
// lacks room for every primitive, so a mesh is never drawn half-finished.
bool push_mesh_draws(draw_list& draws, const gpu_mesh& mesh,
                     const float4x4& model)
{
    if (mesh.primitives.size() > draw_list_remaining(draws))
        return false;

    for (const mesh_primitive& primitive : mesh.primitives) {
        float4 color{1.0f, 1.0f, 1.0f, 1.0f};
        if (primitive.material >= 0 &&
            static_cast<size_t>(primitive.material) < mesh.materials.size()) {
            const float* base = mesh.materials[primitive.material].base_color;
            color             = {base[0], base[1], base[2], base[3]};
        }
        draw_list_push(draws, mesh, primitive,
                       make_object_constants(model, color, /*lighting=*/1.0f));
    }
    return true;
}

// Pushes one unlit draw of the unit cube stretched over min/size. Returns
// false when the list is full or the cube never made it into the arena.
bool push_box_draw(draw_list& draws, const gpu_mesh& unit_box,
                   const float3& min, const float3& size, const float4& color)
{
    if (unit_box.primitives.empty())
        return false;

    const float4x4 model = fit_bounds_to_box(
        unit_box.bounds_min, unit_box.bounds_max, min, size);
    return draw_list_push(draws, unit_box, unit_box.primitives[0],
                          make_object_constants(model, color, /*lighting=*/0.0f));
}

// What one shader stage is compiled from. The uniform/storage-buffer counts
// are part of the stage rather than the pipeline because SDL_shadercross
// needs them when it turns the SPIR-V into a shader object.
struct stage_source {
    const char*                 file;
    SDL_ShaderCross_ShaderStage stage;
    uint32_t                    num_uniform_buffers;
    uint32_t                    num_storage_buffers = 0;
    uint32_t                    num_samplers        = 0;
};

enum class refresh_result { unchanged, rebuilt, failed };

// How a refresh behaves. `force` recompiles even an unchanged file, which is
// what a moved shared header requires; `announce` logs the file that triggered
// the work, which is the point of a reload but only noise during startup, where
// every file is "changed" and the per-file compile log already says as much.
struct refresh_options {
    bool force    = false;
    bool announce = false;
};

// Recompiles one stage when its file changed since it was last compiled, or
// when `force` says a shared header did. An unchanged stage is left alone, so
// editing one .hlsl costs one compile rather than one per stage. The previous
// shader is released only once its replacement exists, so a file that fails to
// compile leaves the pipeline's current stage in place.
refresh_result refresh_stage(sdl_backend& backend, const stage_source& source,
                             SDL_GPUShader*& shader, int64_t& stamp,
                             refresh_options options)
{
    const int64_t current = shader_file_write_time(source.file);
    const bool    changed = current != stamp;

    if (options.announce) {
        if (changed)
            SDL_Log("Shader reload: %s changed", source.file);
        else if (!shader)
            SDL_Log("Shader reload: retrying %s, which has never compiled",
                    source.file);
    }

    // Stamped before the attempt, not after: a shader that fails to compile
    // should not be retried on every keypress until it is edited again. A stage
    // that has never compiled is the exception - there is no working shader to
    // fall back on, so every reload retries it until it builds.
    stamp = current;

    if (shader && !changed && !options.force)
        return refresh_result::unchanged;

    SDL_GPUShader* compiled = backend.compile_graphics_shader_hlsl_file(
        source.file, "main", source.stage, source.num_uniform_buffers,
        source.num_storage_buffers, source.num_samplers);
    if (!compiled)
        return refresh_result::failed;

    if (shader)
        backend.release_shader(shader);
    shader = compiled;
    return refresh_result::rebuilt;
}

// Refreshes both stages of a pipeline and rebuilds it if either was recompiled.
// The pipeline is only replaced once its successor exists: SDL bakes both
// stages in at creation, so a single changed shader still means a new pipeline,
// but a failed compile costs nothing but the log line.
refresh_result refresh_pipeline(
    sdl_backend& backend, const char* name, pipeline_shaders& shaders,
    const stage_source& vertex_source, const stage_source& fragment_source,
    SDL_GPUGraphicsPipeline*& pipeline,
    SDL_GPUGraphicsPipeline* (*create)(sdl_backend&, SDL_GPUShader*,
                                       SDL_GPUShader*),
    refresh_options options)
{
    const refresh_result vertex = refresh_stage(
        backend, vertex_source, shaders.vertex, shaders.vertex_stamp, options);
    const refresh_result fragment =
        refresh_stage(backend, fragment_source, shaders.fragment,
                      shaders.fragment_stamp, options);

    if (vertex == refresh_result::failed ||
        fragment == refresh_result::failed) {
        SDL_Log("Shader reload failed for %s; keeping the previous pipeline",
                name);
        return refresh_result::failed;
    }
    if (vertex == refresh_result::unchanged &&
        fragment == refresh_result::unchanged)
        return refresh_result::unchanged;

    SDL_GPUGraphicsPipeline* rebuilt =
        create(backend, shaders.vertex, shaders.fragment);
    if (!rebuilt) {
        SDL_Log("Failed to create %s pipeline: %s", name, SDL_GetError());
        return refresh_result::failed;
    }

    // Safe while a previous frame is still in flight: SDL defers the actual
    // destruction until no command buffer references the pipeline.
    if (pipeline)
        backend.release_graphics_pipeline(pipeline);
    pipeline = rebuilt;
    return refresh_result::rebuilt;
}

refresh_result refresh_mesh_pipeline(sdl_backend&      backend,
                                     gpu_render_state& state,
                                     refresh_options   options)
{
    // Vertex stage: one uniform buffer (slot 0, the per-frame camera) and one
    // storage buffer (slot 0, per-draw object constants indexed by DrawID).
    return refresh_pipeline(
        backend, "mesh", state.mesh_shaders,
        {MESH_VERTEX_SHADER_FILE, SDL_SHADERCROSS_SHADERSTAGE_VERTEX, 1, 1},
        {MESH_FRAGMENT_SHADER_FILE, SDL_SHADERCROSS_SHADERSTAGE_FRAGMENT, 0},
        state.mesh_pipeline, &create_mesh_pipeline, options);
}

refresh_result refresh_sprite_pipeline(sdl_backend&      backend,
                                       gpu_render_state& state,
                                       refresh_options   options)
{
    // Vertex stage: two uniform buffers (slot 0 the per-frame camera, slot 1
    // the draw's first sprite) and one storage buffer (the sprite instances).
    // Fragment stage: one texture/sampler pair, the sprite sheet.
    return refresh_pipeline(
        backend, "sprite", state.sprite_shaders,
        {SPRITE_VERTEX_SHADER_FILE, SDL_SHADERCROSS_SHADERSTAGE_VERTEX, 2, 1},
        {SPRITE_FRAGMENT_SHADER_FILE, SDL_SHADERCROSS_SHADERSTAGE_FRAGMENT, 0,
         0, 1},
        state.sprite_pipeline, &create_sprite_pipeline, options);
}

// Releases both stages of a pipeline and forgets their stamps.
void release_pipeline_shaders(sdl_backend& backend, pipeline_shaders& shaders)
{
    if (shaders.vertex)
        backend.release_shader(shaders.vertex);
    if (shaders.fragment)
        backend.release_shader(shaders.fragment);
    shaders = {};
}

// The static draw-id buffer: 0..count-1, one uint per possible draw.
SDL_GPUBuffer* create_draw_id_buffer(sdl_backend& backend, uint32_t count)
{
    const Uint32 bytes = static_cast<Uint32>(count * sizeof(uint32_t));

    SDL_GPUBufferCreateInfo info{};
    info.usage            = SDL_GPU_BUFFERUSAGE_VERTEX;
    info.size             = bytes;
    SDL_GPUBuffer* buffer = backend.create_buffer(info);
    if (!buffer)
        return nullptr;

    std::vector<uint32_t> draw_ids(count);
    for (uint32_t i = 0; i < count; ++i)
        draw_ids[i] = i;
    upload_to_gpu_buffer(backend.device(), buffer, draw_ids.data(), bytes);
    return buffer;
}

}  // namespace

bool renderer_init(sdl_backend& backend, gpu_render_state& state,
                   const frame_config& config)
{
    state.shared_header_stamp = shared_header_write_time();

    // Everything in the scene draws through this pipeline, boxes included, so
    // unlike a later reload a failed compile here has nothing to fall back on.
    if (refresh_mesh_pipeline(backend, state, {}) == refresh_result::failed)
        return false;
    if (refresh_sprite_pipeline(backend, state, {}) == refresh_result::failed)
        return false;

    state.sprite_sampler = create_sprite_sampler(backend);
    if (!state.sprite_sampler) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                     "renderer_init: failed to create sprite sampler: %s",
                     SDL_GetError());
        return false;
    }

    // Capacities come from `config` rather than constants baked in here, so
    // the caller decides how much the scene may draw.
    if (!frame_state_init(backend, state.frame, config))
        return false;

    state.draw_id_buffer = create_draw_id_buffer(backend, state.frame.max_draws);
    if (!state.draw_id_buffer) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                     "renderer_init: failed to create draw-id buffer: %s",
                     SDL_GetError());
        return false;
    }
    state.sprite_runs.reserve(state.frame.max_sprites);

    int window_width = 0, window_height = 0;
    backend.get_window_size_in_pixels(&window_width, &window_height);
    state.depth_texture =
        create_depth_texture(backend, static_cast<Uint32>(window_width),
                             static_cast<Uint32>(window_height));
    if (!state.depth_texture)
        return false;
    state.depth_texture_width  = static_cast<Uint32>(window_width);
    state.depth_texture_height = static_cast<Uint32>(window_height);

    return true;
}

bool renderer_reload_shaders(sdl_backend& backend, gpu_render_state& state)
{
    // A changed shared header invalidates every stage, since any shader may
    // #include it, so it is checked up front and forces a full recompile.
    const int64_t headers         = shared_header_write_time();
    const bool    headers_changed = headers != state.shared_header_stamp;
    if (headers_changed) {
        state.shared_header_stamp = headers;
        SDL_Log("Shader reload: shared headers changed");
    }

    const refresh_options options{headers_changed, /*announce=*/true};
    const refresh_result  mesh = refresh_mesh_pipeline(backend, state, options);
    const refresh_result  sprite =
        refresh_sprite_pipeline(backend, state, options);

    if (mesh == refresh_result::unchanged &&
        sprite == refresh_result::unchanged)
        SDL_Log("Shader reload: no shader files changed");
    if (mesh == refresh_result::rebuilt)
        SDL_Log("Reloaded mesh pipeline");
    if (sprite == refresh_result::rebuilt)
        SDL_Log("Reloaded sprite pipeline");

    return mesh == refresh_result::rebuilt ||
           sprite == refresh_result::rebuilt;
}

void renderer_shutdown(sdl_backend& backend, gpu_render_state& state)
{
    if (state.depth_texture) {
        backend.release_texture(state.depth_texture);
        state.depth_texture = nullptr;
    }
    if (state.draw_id_buffer) {
        backend.release_buffer(state.draw_id_buffer);
        state.draw_id_buffer = nullptr;
    }
    frame_state_shutdown(backend, state.frame);
    if (state.mesh_pipeline) {
        backend.release_graphics_pipeline(state.mesh_pipeline);
        state.mesh_pipeline = nullptr;
    }
    if (state.sprite_pipeline) {
        backend.release_graphics_pipeline(state.sprite_pipeline);
        state.sprite_pipeline = nullptr;
    }
    if (state.sprite_sampler) {
        backend.release_sampler(state.sprite_sampler);
        state.sprite_sampler = nullptr;
    }
    // Held across reloads rather than released right after pipeline creation,
    // so they outlive the pipeline and are freed here instead.
    release_pipeline_shaders(backend, state.mesh_shaders);
    release_pipeline_shaders(backend, state.sprite_shaders);
}

void renderer_draw_game(sdl_backend& backend, gpu_render_state& state,
                        render_resources& resources, assets& asset_store,
                        const render_list& list, const input_state& input,
                        float delta_seconds)
{
    imgui_overlay_new_frame();
    imgui_overlay_draw_fps();

    SDL_GPUCommandBuffer* cmd_buf = backend.acquire_command_buffer();
    if (!cmd_buf)
        return;

    SDL_GPUTexture* swapchain_texture = nullptr;
    Uint32          window_width = 0, window_height = 0;
    if (!backend.wait_and_acquire_swapchain_texture(
            cmd_buf, &swapchain_texture, &window_width, &window_height)) {
        backend.cancel_command_buffer(cmd_buf);
        return;
    }

    if (!swapchain_texture) {
        // Window is minimized or too many frames are in flight; nothing to draw.
        backend.submit_command_buffer(cmd_buf);
        return;
    }

    if (window_width != state.depth_texture_width ||
        window_height != state.depth_texture_height) {
        backend.release_texture(state.depth_texture);
        state.depth_texture =
            create_depth_texture(backend, window_width, window_height);
        state.depth_texture_width  = window_width;
        state.depth_texture_height = window_height;
    }

    // Every draw is written straight into the mapped upload arena: meshes get
    // one draw per primitive, boxes one draw of the unit cube. Whenever a mesh
    // cannot be drawn - a failed upload, or not enough room left for all of its
    // primitives - it is drawn as a box in its fallback colour instead, so the
    // entity stays visible. Only when even that does not fit is a draw dropped.
    sprite_list     sprites;
    draw_list       draws    = frame_state_begin(backend, state.frame, sprites);
    const gpu_mesh& unit_box = resources.unit_box();

    uint32_t dropped_draws     = 0;
    bool     meshes_overflowed = false;

    for (const box_draw& box : list.boxes)
        if (!push_box_draw(draws, unit_box, box.min, box.size, box.color))
            ++dropped_draws;

    for (const mesh_draw& draw : list.meshes) {
        const gpu_mesh* mesh =
            draw.mesh != INVALID_HANDLE
                ? resources.get_or_upload_mesh(asset_store, draw.mesh)
                : nullptr;

        if (mesh) {
            if (push_mesh_draws(
                    draws, *mesh,
                    fit_bounds_to_box(mesh->bounds_min, mesh->bounds_max,
                                      draw.min, draw.size)))
                continue;
            meshes_overflowed = true;
        }

        if (!push_box_draw(draws, unit_box, draw.min, draw.size,
                           draw.fallback_color))
            ++dropped_draws;
    }

    // Sprites are batched into one instanced draw per run of consecutive
    // sprites sharing a texture. Runs are not merged across the list: an
    // extraction pass that interleaves textures gets one draw per switch,
    // which is correct, just less batched. A sprite that cannot be drawn
    // falls back to a box, like a mesh does.
    uint32_t dropped_sprites = 0;
    state.sprite_runs.clear();
    for (const sprite_draw& draw : list.sprites) {
        SDL_GPUTexture* texture =
            draw.texture != INVALID_HANDLE
                ? resources.get_or_upload_texture(asset_store, draw.texture)
                : nullptr;

        if (texture && sprite_list_push(sprites, make_sprite_instance(draw))) {
            if (!state.sprite_runs.empty() &&
                state.sprite_runs.back().texture == texture)
                ++state.sprite_runs.back().count;
            else
                state.sprite_runs.push_back({texture, sprites.count - 1, 1});
            continue;
        }
        if (texture)
            ++dropped_sprites;

        if (!push_box_draw(draws, unit_box, draw.min, draw.size,
                           draw.fallback_color))
            ++dropped_draws;
    }

    if (dropped_sprites > 0)
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                     "renderer_draw_game: more sprites than the frame holds "
                     "(%u); drew %u as boxes",
                     state.frame.max_sprites, dropped_sprites);
    if (meshes_overflowed)
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                     "renderer_draw_game: mesh primitives exceed the frame's "
                     "draw capacity (%u); drew the meshes that did not fit as "
                     "boxes",
                     state.frame.max_draws);
    if (dropped_draws > 0)
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                     "renderer_draw_game: more draws than the frame holds "
                     "(%u); dropped %u",
                     state.frame.max_draws, dropped_draws);

    frame_state_upload(state.frame, draws, sprites);

    SDL_GPUCopyPass* copy_pass = backend.begin_copy_pass(cmd_buf);
    upload_arena_flush(backend, state.frame.uploads, copy_pass);
    backend.end_copy_pass(copy_pass);

    // Uploads ImGui's vertex/index data; must run outside any render/copy
    // pass, which is exactly the gap between the two passes here.
    imgui_overlay_prepare(cmd_buf);

    camera_update(state.camera, list.focus, input, delta_seconds,
                  static_cast<float>(window_width),
                  static_cast<float>(window_height));
    const camera_constants camera_gpu = camera_gpu_constants(state.camera);
    backend.push_vertex_uniform_data(cmd_buf, 0, &camera_gpu,
                                     sizeof(camera_gpu));

    SDL_GPUColorTargetInfo color_target{};
    color_target.texture     = swapchain_texture;
    color_target.clear_color = SDL_FColor{0.11765f, 0.11765f, 0.11765f, 1.0f};
    color_target.load_op     = SDL_GPU_LOADOP_CLEAR;
    color_target.store_op    = SDL_GPU_STOREOP_STORE;

    SDL_GPUDepthStencilTargetInfo depth_target{};
    depth_target.texture          = state.depth_texture;
    depth_target.clear_depth      = 1.0f;
    depth_target.load_op          = SDL_GPU_LOADOP_CLEAR;
    depth_target.store_op         = SDL_GPU_STOREOP_DONT_CARE;
    depth_target.stencil_load_op  = SDL_GPU_LOADOP_DONT_CARE;
    depth_target.stencil_store_op = SDL_GPU_STOREOP_DONT_CARE;

    SDL_GPURenderPass* render_pass =
        backend.begin_render_pass(cmd_buf, &color_target, 1, &depth_target);

    if (draws.count > 0) {
        backend.bind_graphics_pipeline(render_pass, state.mesh_pipeline);

        SDL_GPUBufferBinding vertex_bindings[2]{};
        vertex_bindings[0].buffer = resources.vertex_arena();
        vertex_bindings[1].buffer = state.draw_id_buffer;
        backend.bind_vertex_buffers(render_pass, 0, vertex_bindings, 2);

        SDL_GPUBufferBinding index_binding{};
        index_binding.buffer = resources.index_arena();
        backend.bind_index_buffer(render_pass, index_binding,
                                  SDL_GPU_INDEXELEMENTSIZE_32BIT);

        SDL_GPUBuffer* const object_buffers[] = {state.frame.object_buffer};
        backend.bind_vertex_storage_buffers(render_pass, 0, object_buffers, 1);

        backend.draw_indexed_primitives_indirect(
            render_pass, state.frame.indirect_buffer, 0, draws.count);
    }

    if (!state.sprite_runs.empty()) {
        backend.bind_graphics_pipeline(render_pass, state.sprite_pipeline);

        SDL_GPUBuffer* const sprite_buffers[] = {state.frame.sprite_buffer};
        backend.bind_vertex_storage_buffers(render_pass, 0, sprite_buffers, 1);

        for (const sprite_run& run : state.sprite_runs) {
            SDL_GPUTextureSamplerBinding sampler_binding{};
            sampler_binding.texture = run.texture;
            sampler_binding.sampler = state.sprite_sampler;
            backend.bind_fragment_samplers(render_pass, 0, &sampler_binding, 1);

            const sprite_batch_constants batch{run.first, 0, 0, 0};
            backend.push_vertex_uniform_data(cmd_buf, 1, &batch,
                                             sizeof(batch));
            backend.draw_primitives(render_pass, SPRITE_QUAD_VERTEX_COUNT,
                                    run.count, 0, 0);
        }
    }

    // Drawn last so the overlay always ends up on top of the scene.
    imgui_overlay_render(cmd_buf, render_pass);

    backend.end_render_pass(render_pass);

    backend.submit_command_buffer(cmd_buf);
}

}  // namespace lumi
