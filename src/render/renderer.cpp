#include "render/renderer.hpp"

#include <algorithm>
#include <cstddef>
#include <cstring>
#include <filesystem>
#include <vector>

#include "render/gpu_upload.hpp"
#include "render/imgui_overlay.hpp"
#include "shared/object_constants.h"

namespace {

struct vertex {
    float x, y, z;
    float r, g, b, a;
};

// 2 boxes (floor, player), 6 faces each, 2 triangles per face, 3 vertices
// per triangle.
constexpr Uint32 kMaxVertices = 2 * 6 * 2 * 3;

// Capacity of the per-frame indirect draw / object-constants / draw-id
// buffers. Sized generously above the player mesh's primitive count, with
// headroom for more draws once more than one mesh is drawn per frame.
constexpr Uint32 MAX_INDIRECT_DRAWS = 64;

// Shader source lives in assets/shaders/*.hlsl, staged next to the executable
// by CMake and read at startup; these are the file names inside that directory.
constexpr const char* kBoxVertexShaderFile    = "box.vert.hlsl";
constexpr const char* kBoxFragmentShaderFile  = "box.frag.hlsl";
constexpr const char* kMeshVertexShaderFile   = "mesh.vert.hlsl";
constexpr const char* kMeshFragmentShaderFile = "mesh.frag.hlsl";

// Write time of one file in the shader directory, as a raw tick count. A file
// that cannot be stat'd reads as 0, which makes a deleted-then-restored shader
// register as changed rather than wedging the reload.
int64_t shader_file_write_time(const char* file)
{
    std::error_code error;
    const auto      stamp = std::filesystem::last_write_time(
        std::filesystem::path(lumi::sdl_backend::get_shader_dir()) / file, error);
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
        const auto stamp = std::filesystem::last_write_time(entry.path(), error);
        if (!error)
            newest = std::max(
                newest, static_cast<int64_t>(stamp.time_since_epoch().count()));
    }
    return newest;
}

// Appends one face (two triangles, wound counter-clockwise when viewed from
// outside the box) shaded by a fixed brightness so the faces read as
// distinct surfaces under the camera's tilt.
void append_face(std::vector<vertex>& out, const vertex& a, const vertex& b,
                 const vertex& c, const vertex& d)
{
    out.push_back(a);
    out.push_back(b);
    out.push_back(c);
    out.push_back(a);
    out.push_back(c);
    out.push_back(d);
}

// Builds all 6 faces of a world-space box, with per-face brightness so the
// top/front/side faces are visually distinguishable (a cheap stand-in for
// lighting that makes the 3D depth obvious even under a flat camera angle).
void append_box_vertices(std::vector<vertex>& out, const box3& box, float r,
                         float g, float b)
{
    const float x0 = box.x, x1 = box.x + box.w;
    const float y0 = box.y, y1 = box.y + box.h;
    const float z0 = box.z, z1 = box.z + box.d;

    auto vertex_at = [&](float x, float y, float z, float brightness) {
        return vertex{x, y, z, r * brightness, g * brightness, b * brightness,
                      1.0f};
    };

    // Top (+Y): brightest, this is what a near-overhead-tilted camera sees most of.
    {
        constexpr float k = 1.0f;
        append_face(out, vertex_at(x0, y1, z0, k), vertex_at(x1, y1, z0, k),
                    vertex_at(x1, y1, z1, k), vertex_at(x0, y1, z1, k));
    }
    // Front (-Z, faces the camera): full brightness, this is the "2D sprite" face.
    {
        constexpr float k = 0.9f;
        append_face(out, vertex_at(x0, y0, z0, k), vertex_at(x1, y0, z0, k),
                    vertex_at(x1, y1, z0, k), vertex_at(x0, y1, z0, k));
    }
    // Back (+Z): darkest.
    {
        constexpr float k = 0.55f;
        append_face(out, vertex_at(x1, y0, z1, k), vertex_at(x0, y0, z1, k),
                    vertex_at(x0, y1, z1, k), vertex_at(x1, y1, z1, k));
    }
    // Left (-X).
    {
        constexpr float k = 0.7f;
        append_face(out, vertex_at(x0, y0, z1, k), vertex_at(x0, y0, z0, k),
                    vertex_at(x0, y1, z0, k), vertex_at(x0, y1, z1, k));
    }
    // Right (+X).
    {
        constexpr float k = 0.7f;
        append_face(out, vertex_at(x1, y0, z0, k), vertex_at(x1, y0, z1, k),
                    vertex_at(x1, y1, z1, k), vertex_at(x1, y1, z0, k));
    }
    // Bottom (-Y): never visible from above, kept dark.
    {
        constexpr float k = 0.4f;
        append_face(out, vertex_at(x0, y0, z1, k), vertex_at(x1, y0, z1, k),
                    vertex_at(x1, y0, z0, k), vertex_at(x0, y0, z0, k));
    }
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
    create_info.usage                = SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET;

    return backend.create_texture(create_info);
}

// Builds the pipeline that draws the procedural floor/player boxes from stages
// the caller already compiled. Split out of renderer_init so a shader reload
// can rebuild it on its own, leaving the buffers and depth texture alone; the
// shaders stay owned by the caller, which reuses them across reloads.
SDL_GPUGraphicsPipeline* create_box_pipeline(sdl_backend& backend,
                                             SDL_GPUShader* vertex_shader,
                                             SDL_GPUShader* fragment_shader)
{
    SDL_GPUVertexBufferDescription vertex_buffer_desc{};
    vertex_buffer_desc.slot               = 0;
    vertex_buffer_desc.pitch              = sizeof(vertex);
    vertex_buffer_desc.input_rate         = SDL_GPU_VERTEXINPUTRATE_VERTEX;
    vertex_buffer_desc.instance_step_rate = 0;

    SDL_GPUVertexAttribute attributes[2]{};
    attributes[0].location    = 0;
    attributes[0].buffer_slot = 0;
    attributes[0].format      = SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3;
    attributes[0].offset      = offsetof(vertex, x);
    attributes[1].location    = 1;
    attributes[1].buffer_slot = 0;
    attributes[1].format      = SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4;
    attributes[1].offset      = offsetof(vertex, r);

    SDL_GPUColorTargetDescription color_target_desc{};
    color_target_desc.format = backend.get_swapchain_texture_format();

    SDL_GPUGraphicsPipelineCreateInfo pipeline_info{};
    pipeline_info.vertex_shader   = vertex_shader;
    pipeline_info.fragment_shader = fragment_shader;
    pipeline_info.vertex_input_state.vertex_buffer_descriptions =
        &vertex_buffer_desc;
    pipeline_info.vertex_input_state.num_vertex_buffers    = 1;
    pipeline_info.vertex_input_state.vertex_attributes     = attributes;
    pipeline_info.vertex_input_state.num_vertex_attributes = 2;
    pipeline_info.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
    // Boxes are viewed from a single fixed angle and never seen from behind,
    // so culling isn't needed and skipping it avoids winding-order bugs.
    pipeline_info.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
    pipeline_info.target_info.color_target_descriptions = &color_target_desc;
    pipeline_info.target_info.num_color_targets         = 1;
    pipeline_info.target_info.depth_stencil_format = SDL_GPU_TEXTUREFORMAT_D16_UNORM;
    pipeline_info.target_info.has_depth_stencil_target = true;
    pipeline_info.depth_stencil_state.enable_depth_test  = true;
    pipeline_info.depth_stencil_state.enable_depth_write = true;
    pipeline_info.depth_stencil_state.compare_op = SDL_GPU_COMPAREOP_LESS_OR_EQUAL;

    return backend.create_graphics_pipeline(pipeline_info);
}

// Builds the pipeline that draws uploaded meshes. It shares the box pipeline's
// targets and depth state so both can draw into the same render pass; only the
// vertex layout and shaders differ.
SDL_GPUGraphicsPipeline* create_mesh_pipeline(sdl_backend& backend,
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
    vertex_buffer_descs[1].slot               = 1;
    vertex_buffer_descs[1].pitch              = sizeof(uint32_t);
    vertex_buffer_descs[1].input_rate         = SDL_GPU_VERTEXINPUTRATE_INSTANCE;
    vertex_buffer_descs[1].instance_step_rate = 1;

    // Mirrors mesh_vertex field for field; the loader converts every source
    // file to that layout so this never has to vary per mesh.
    SDL_GPUVertexAttribute attributes[5]{};
    attributes[0].location = 0;
    attributes[0].buffer_slot = 0;
    attributes[0].format   = SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3;
    attributes[0].offset   = offsetof(mesh_vertex, position);
    attributes[1].location = 1;
    attributes[1].buffer_slot = 0;
    attributes[1].format   = SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3;
    attributes[1].offset   = offsetof(mesh_vertex, normal);
    attributes[2].location = 2;
    attributes[2].buffer_slot = 0;
    attributes[2].format   = SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2;
    attributes[2].offset   = offsetof(mesh_vertex, uv);
    attributes[3].location = 3;
    attributes[3].buffer_slot = 0;
    attributes[3].format   = SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4;
    attributes[3].offset   = offsetof(mesh_vertex, color);
    attributes[4].location = 4;
    attributes[4].buffer_slot = 1;
    attributes[4].format   = SDL_GPU_VERTEXELEMENTFORMAT_UINT;
    attributes[4].offset   = 0;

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
    // Same reasoning as the box pipeline: nothing here depends on winding, and
    // culling would hide geometry from any mesh authored with the other one.
    pipeline_info.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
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

// The model matrix that fits a mesh's own bounds into a world-space box, so a
// model authored at any scale lands exactly where the gameplay box says it is.
// Axes the mesh has no extent along (a flat plane, a single point) are left
// unscaled rather than blowing up to infinity.
float4x4 fit_bounds_to_box(const float3& bounds_min, const float3& bounds_max,
                           const box3& target)
{
    const float3 extent = bounds_max - bounds_min;
    const float  size[3]   = {target.w, target.h, target.d};
    const float  source[3] = {extent.x, extent.y, extent.z};
    const float  origin[3] = {target.x, target.y, target.z};
    const float  minimum[3] = {bounds_min.x, bounds_min.y, bounds_min.z};

    float4x4 model = float4x4::identity();
    for (int axis = 0; axis < 3; ++axis) {
        const float scale = source[axis] > 1e-6f ? size[axis] / source[axis]
                                                 : 1.0f;
        model.m[axis * 4 + axis] = scale;
        model.m[12 + axis]       = origin[axis] - minimum[axis] * scale;
    }
    return model;
}

// Appends one indirect draw command and one object_constants entry per
// primitive of `mesh`, so a caller can batch several meshes into a single
// indirect multi-draw call. `commands` and `constants` grow in lock-step —
// command N's first_instance is N, and constants[N] is what DrawID == N reads
// in the vertex shader — so callers can freely call this for multiple meshes
// before issuing one draw_indexed_primitives_indirect over everything.
void append_mesh_draws(
    const gpu_mesh& mesh, const float4x4& model,
    std::vector<SDL_GPUIndexedIndirectDrawCommand>& commands,
    std::vector<object_constants>&                  constants)
{
    object_constants base{};
    base.model = model;

    float normal_scale[3];
    for (int axis = 0; axis < 3; ++axis) {
        const float scale = model.m[axis * 4 + axis];
        normal_scale[axis] = scale != 0.0f ? 1.0f / scale : 1.0f;
    }
    base.normal_scale = {normal_scale[0], normal_scale[1], normal_scale[2],
                         0.0f};

    for (const mesh_primitive& primitive : mesh.primitives) {
        const float* base_color = nullptr;
        if (primitive.material >= 0 &&
            static_cast<size_t>(primitive.material) < mesh.materials.size())
            base_color = mesh.materials[primitive.material].base_color;

        object_constants constant = base;
        constant.base_color =
            base_color ? float4{base_color[0], base_color[1], base_color[2],
                                base_color[3]}
                       : float4{1.0f, 1.0f, 1.0f, 1.0f};

        const uint32_t draw_id = static_cast<uint32_t>(commands.size());
        constants.push_back(constant);

        SDL_GPUIndexedIndirectDrawCommand command{};
        command.num_indices    = primitive.index_count;
        command.num_instances  = 1;
        command.first_index    = mesh.base_index + primitive.first_index;
        command.vertex_offset  = static_cast<Sint32>(mesh.base_vertex);
        command.first_instance = draw_id;
        commands.push_back(command);
    }
}

// What one shader stage is compiled from. The uniform/storage-buffer counts
// are part of the stage rather than the pipeline because SDL_shadercross
// needs them when it turns the SPIR-V into a shader object.
struct stage_source {
    const char*                 file;
    SDL_ShaderCross_ShaderStage stage;
    uint32_t                    num_uniform_buffers;
    uint32_t                    num_storage_buffers = 0;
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
        source.num_storage_buffers);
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

    if (vertex == refresh_result::failed || fragment == refresh_result::failed) {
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

refresh_result refresh_box_pipeline(sdl_backend& backend,
                                    gpu_render_state& state,
                                    refresh_options   options)
{
    return refresh_pipeline(
        backend, "box", state.box_shaders,
        {kBoxVertexShaderFile, SDL_SHADERCROSS_SHADERSTAGE_VERTEX, 1},
        {kBoxFragmentShaderFile, SDL_SHADERCROSS_SHADERSTAGE_FRAGMENT, 0},
        state.pipeline, &create_box_pipeline, options);
}

refresh_result refresh_mesh_pipeline(sdl_backend& backend,
                                     gpu_render_state& state,
                                     refresh_options   options)
{
    // Vertex stage: one uniform buffer (slot 0, the per-frame camera) and one
    // storage buffer (slot 0, per-draw object constants indexed by DrawID).
    return refresh_pipeline(
        backend, "mesh", state.mesh_shaders,
        {kMeshVertexShaderFile, SDL_SHADERCROSS_SHADERSTAGE_VERTEX, 1, 1},
        {kMeshFragmentShaderFile, SDL_SHADERCROSS_SHADERSTAGE_FRAGMENT, 0},
        state.mesh_pipeline, &create_mesh_pipeline, options);
}

}  // namespace

bool renderer_init(sdl_backend& backend, gpu_render_state& state)
{
    state.shared_header_stamp = shared_header_write_time();

    if (refresh_box_pipeline(backend, state, {}) == refresh_result::failed)
        return false;

    SDL_GPUBufferCreateInfo vertex_buffer_info{};
    vertex_buffer_info.usage = SDL_GPU_BUFFERUSAGE_VERTEX;
    vertex_buffer_info.size  = sizeof(vertex) * kMaxVertices;
    state.vertex_buffer      = backend.create_buffer(vertex_buffer_info);

    SDL_GPUTransferBufferCreateInfo transfer_buffer_info{};
    transfer_buffer_info.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
    transfer_buffer_info.size  = sizeof(vertex) * kMaxVertices;
    state.transfer_buffer = backend.create_transfer_buffer(transfer_buffer_info);

    if (!state.vertex_buffer || !state.transfer_buffer) {
        SDL_Log("Failed to create vertex/transfer buffer: %s", SDL_GetError());
        return false;
    }

    SDL_GPUBufferCreateInfo object_storage_info{};
    object_storage_info.usage = SDL_GPU_BUFFERUSAGE_GRAPHICS_STORAGE_READ;
    object_storage_info.size =
        static_cast<Uint32>(MAX_INDIRECT_DRAWS * sizeof(object_constants));
    state.object_storage_buffer = backend.create_buffer(object_storage_info);

    SDL_GPUTransferBufferCreateInfo object_storage_transfer_info{};
    object_storage_transfer_info.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
    object_storage_transfer_info.size  = object_storage_info.size;
    state.object_storage_transfer_buffer =
        backend.create_transfer_buffer(object_storage_transfer_info);

    SDL_GPUBufferCreateInfo indirect_info{};
    indirect_info.usage = SDL_GPU_BUFFERUSAGE_INDIRECT;
    indirect_info.size  = static_cast<Uint32>(
        MAX_INDIRECT_DRAWS * sizeof(SDL_GPUIndexedIndirectDrawCommand));
    state.indirect_buffer = backend.create_buffer(indirect_info);

    SDL_GPUTransferBufferCreateInfo indirect_transfer_info{};
    indirect_transfer_info.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
    indirect_transfer_info.size  = indirect_info.size;
    state.indirect_transfer_buffer =
        backend.create_transfer_buffer(indirect_transfer_info);

    if (!state.object_storage_buffer || !state.object_storage_transfer_buffer ||
        !state.indirect_buffer || !state.indirect_transfer_buffer) {
        SDL_Log("Failed to create indirect draw buffers: %s", SDL_GetError());
        return false;
    }

    SDL_GPUBufferCreateInfo draw_id_info{};
    draw_id_info.usage = SDL_GPU_BUFFERUSAGE_VERTEX;
    draw_id_info.size  = static_cast<Uint32>(MAX_INDIRECT_DRAWS * sizeof(uint32_t));
    state.draw_id_buffer = backend.create_buffer(draw_id_info);
    if (!state.draw_id_buffer) {
        SDL_Log("Failed to create draw id buffer: %s", SDL_GetError());
        return false;
    }

    // Filled once with sequential ids: every draw command's first_instance is
    // its own index into object_storage_buffer, so instance-rate vertex fetch
    // of this buffer always hands the vertex shader the right DrawID.
    std::vector<uint32_t> draw_ids(MAX_INDIRECT_DRAWS);
    for (uint32_t i = 0; i < MAX_INDIRECT_DRAWS; ++i)
        draw_ids[i] = i;
    upload_to_gpu_buffer(backend.device(), state.draw_id_buffer,
                         draw_ids.data(),
                         static_cast<Uint32>(draw_ids.size() * sizeof(uint32_t)));

    int window_width = 0, window_height = 0;
    backend.get_window_size_in_pixels(&window_width, &window_height);
    state.depth_texture = create_depth_texture(
        backend, static_cast<Uint32>(window_width),
        static_cast<Uint32>(window_height));
    if (!state.depth_texture)
        return false;
    state.depth_texture_width  = static_cast<Uint32>(window_width);
    state.depth_texture_height = static_cast<Uint32>(window_height);

    // A missing mesh pipeline is not fatal: the draw path falls back to the box
    // for the player, so the game still runs on a setup where the mesh shaders
    // fail to compile. Stamping the files here is also what stops the first Y
    // press from rebuilding anything that was not edited.
    refresh_mesh_pipeline(backend, state, {});

    return true;
}

bool renderer_reload_shaders(sdl_backend& backend, gpu_render_state& state)
{
    // A changed shared header invalidates every stage, since any shader may
    // #include it, so it is checked once up front rather than per pipeline.
    const int64_t headers         = shared_header_write_time();
    const bool    headers_changed = headers != state.shared_header_stamp;
    if (headers_changed) {
        state.shared_header_stamp = headers;
        SDL_Log("Shader reload: shared headers changed");
    }

    const refresh_options options{headers_changed, /*announce=*/true};
    const refresh_result  box  = refresh_box_pipeline(backend, state, options);
    const refresh_result  mesh = refresh_mesh_pipeline(backend, state, options);

    if (box == refresh_result::unchanged && mesh == refresh_result::unchanged)
        SDL_Log("Shader reload: no shader files changed");
    if (box == refresh_result::rebuilt)
        SDL_Log("Reloaded box pipeline");
    if (mesh == refresh_result::rebuilt)
        SDL_Log("Reloaded mesh pipeline");

    return box == refresh_result::rebuilt || mesh == refresh_result::rebuilt;
}

void renderer_shutdown(sdl_backend& backend, gpu_render_state& state)
{
    if (state.depth_texture) {
        backend.release_texture(state.depth_texture);
        state.depth_texture = nullptr;
    }
    if (state.transfer_buffer) {
        backend.release_transfer_buffer(state.transfer_buffer);
        state.transfer_buffer = nullptr;
    }
    if (state.vertex_buffer) {
        backend.release_buffer(state.vertex_buffer);
        state.vertex_buffer = nullptr;
    }
    if (state.object_storage_transfer_buffer) {
        backend.release_transfer_buffer(state.object_storage_transfer_buffer);
        state.object_storage_transfer_buffer = nullptr;
    }
    if (state.object_storage_buffer) {
        backend.release_buffer(state.object_storage_buffer);
        state.object_storage_buffer = nullptr;
    }
    if (state.indirect_transfer_buffer) {
        backend.release_transfer_buffer(state.indirect_transfer_buffer);
        state.indirect_transfer_buffer = nullptr;
    }
    if (state.indirect_buffer) {
        backend.release_buffer(state.indirect_buffer);
        state.indirect_buffer = nullptr;
    }
    if (state.draw_id_buffer) {
        backend.release_buffer(state.draw_id_buffer);
        state.draw_id_buffer = nullptr;
    }
    if (state.mesh_pipeline) {
        backend.release_graphics_pipeline(state.mesh_pipeline);
        state.mesh_pipeline = nullptr;
    }
    if (state.pipeline) {
        backend.release_graphics_pipeline(state.pipeline);
        state.pipeline = nullptr;
    }
    // Held across reloads rather than released right after pipeline creation,
    // so they outlive the pipelines and are freed here instead.
    for (pipeline_shaders* shaders : {&state.box_shaders, &state.mesh_shaders}) {
        if (shaders->vertex) {
            backend.release_shader(shaders->vertex);
            shaders->vertex = nullptr;
        }
        if (shaders->fragment) {
            backend.release_shader(shaders->fragment);
            shaders->fragment = nullptr;
        }
    }
}

void renderer_draw_game(sdl_backend& backend, gpu_render_state& state,
                        render_resources& resources, assets& asset_store,
                        const game_state& game, const input_state& input,
                        float delta_seconds)
{
    // Uploaded on the first frame and cached by render_resources after that.
    // The handle is checked first because get_or_upload_mesh logs a missing
    // mesh as an error, which would repeat every frame when the model failed
    // to load; here that case is expected and simply draws the player as a box.
    const gpu_mesh* player_mesh = nullptr;
    if (state.mesh_pipeline && state.player_mesh_handle != INVALID_HANDLE)
        player_mesh =
            resources.get_or_upload_mesh(asset_store, state.player_mesh_handle);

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

    std::vector<vertex> vertices;
    vertices.reserve(kMaxVertices);
    append_box_vertices(vertices, game.floor, 0.31373f, 0.31373f, 0.31373f);
    if (!player_mesh)
        append_box_vertices(vertices, game.player, 0.86275f, 0.31373f,
                            0.31373f);

    std::vector<SDL_GPUIndexedIndirectDrawCommand> mesh_commands;
    std::vector<object_constants>                  mesh_constants;
    if (player_mesh) {
        append_mesh_draws(*player_mesh,
                          fit_bounds_to_box(player_mesh->bounds_min,
                                            player_mesh->bounds_max,
                                            game.player),
                          mesh_commands, mesh_constants);
        if (mesh_commands.size() > MAX_INDIRECT_DRAWS) {
            SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                        "renderer_draw_game: player mesh has more primitives "
                        "(%zu) than MAX_INDIRECT_DRAWS (%u); dropping the rest",
                        mesh_commands.size(), MAX_INDIRECT_DRAWS);
            mesh_commands.resize(MAX_INDIRECT_DRAWS);
            mesh_constants.resize(MAX_INDIRECT_DRAWS);
        }
    }

    void* mapped = backend.map_transfer_buffer(state.transfer_buffer, true);
    std::memcpy(mapped, vertices.data(), sizeof(vertex) * vertices.size());
    backend.unmap_transfer_buffer(state.transfer_buffer);

    if (!mesh_commands.empty()) {
        void* object_mapped =
            backend.map_transfer_buffer(state.object_storage_transfer_buffer, true);
        std::memcpy(object_mapped, mesh_constants.data(),
                   mesh_constants.size() * sizeof(object_constants));
        backend.unmap_transfer_buffer(state.object_storage_transfer_buffer);

        void* indirect_mapped =
            backend.map_transfer_buffer(state.indirect_transfer_buffer, true);
        std::memcpy(indirect_mapped, mesh_commands.data(),
                   mesh_commands.size() * sizeof(SDL_GPUIndexedIndirectDrawCommand));
        backend.unmap_transfer_buffer(state.indirect_transfer_buffer);
    }

    SDL_GPUCopyPass* copy_pass = backend.begin_copy_pass(cmd_buf);

    SDL_GPUTransferBufferLocation source{};
    source.transfer_buffer = state.transfer_buffer;
    source.offset          = 0;

    SDL_GPUBufferRegion destination{};
    destination.buffer = state.vertex_buffer;
    destination.offset = 0;
    destination.size   = static_cast<Uint32>(sizeof(vertex) * vertices.size());

    backend.upload_to_buffer(copy_pass, source, destination, true);

    if (!mesh_commands.empty()) {
        SDL_GPUTransferBufferLocation object_source{};
        object_source.transfer_buffer = state.object_storage_transfer_buffer;

        SDL_GPUBufferRegion object_destination{};
        object_destination.buffer = state.object_storage_buffer;
        object_destination.size =
            static_cast<Uint32>(mesh_constants.size() * sizeof(object_constants));

        backend.upload_to_buffer(copy_pass, object_source, object_destination,
                                 true);

        SDL_GPUTransferBufferLocation indirect_source{};
        indirect_source.transfer_buffer = state.indirect_transfer_buffer;

        SDL_GPUBufferRegion indirect_destination{};
        indirect_destination.buffer = state.indirect_buffer;
        indirect_destination.size   = static_cast<Uint32>(
            mesh_commands.size() * sizeof(SDL_GPUIndexedIndirectDrawCommand));

        backend.upload_to_buffer(copy_pass, indirect_source, indirect_destination,
                                 true);
    }

    backend.end_copy_pass(copy_pass);

    // Uploads ImGui's vertex/index data; must run outside any render/copy
    // pass, which is exactly the gap between the two passes here.
    imgui_overlay_prepare(cmd_buf);

    camera_update(state.camera, game, input, delta_seconds,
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
    depth_target.texture     = state.depth_texture;
    depth_target.clear_depth = 1.0f;
    depth_target.load_op     = SDL_GPU_LOADOP_CLEAR;
    depth_target.store_op    = SDL_GPU_STOREOP_DONT_CARE;
    depth_target.stencil_load_op  = SDL_GPU_LOADOP_DONT_CARE;
    depth_target.stencil_store_op = SDL_GPU_STOREOP_DONT_CARE;

    SDL_GPURenderPass* render_pass =
        backend.begin_render_pass(cmd_buf, &color_target, 1, &depth_target);
    backend.bind_graphics_pipeline(render_pass, state.pipeline);

    SDL_GPUBufferBinding vertex_binding{};
    vertex_binding.buffer = state.vertex_buffer;
    vertex_binding.offset = 0;
    backend.bind_vertex_buffers(render_pass, 0, &vertex_binding, 1);

    backend.draw_primitives(render_pass, static_cast<Uint32>(vertices.size()),
                            1, 0, 0);

    if (!mesh_commands.empty()) {
        backend.bind_graphics_pipeline(render_pass, state.mesh_pipeline);

        SDL_GPUBufferBinding mesh_bindings[2]{};
        mesh_bindings[0].buffer = resources.vertex_arena();
        mesh_bindings[1].buffer = state.draw_id_buffer;
        backend.bind_vertex_buffers(render_pass, 0, mesh_bindings, 2);

        SDL_GPUBufferBinding index_binding{};
        index_binding.buffer = resources.index_arena();
        backend.bind_index_buffer(render_pass, index_binding,
                                  SDL_GPU_INDEXELEMENTSIZE_32BIT);

        SDL_GPUBuffer* const object_buffers[] = {state.object_storage_buffer};
        backend.bind_vertex_storage_buffers(render_pass, 0, object_buffers, 1);

        backend.draw_indexed_primitives_indirect(
            render_pass, state.indirect_buffer, 0,
            static_cast<Uint32>(mesh_commands.size()));
    }

    // Drawn last so the overlay always ends up on top of the scene.
    imgui_overlay_render(cmd_buf, render_pass);

    backend.end_render_pass(render_pass);

    backend.submit_command_buffer(cmd_buf);
}

}  // namespace lumi
