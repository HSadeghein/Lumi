#include "render/renderer.hpp"

#include <cstddef>
#include <cstring>
#include <vector>

namespace {

struct vertex {
    float x, y, z;
    float r, g, b, a;
};

// 2 boxes (floor, player), 6 faces each, 2 triangles per face, 3 vertices
// per triangle.
constexpr Uint32 kMaxVertices = 2 * 6 * 2 * 3;

const char* kVertexShaderSource = R"(
cbuffer UniformBlock : register(b0, space1)
{
    float4x4 ViewProjection;
};

struct Input
{
    float3 Position : TEXCOORD0;
    float4 Color : TEXCOORD1;
};

struct Output
{
    float4 Color : TEXCOORD0;
    float4 Position : SV_Position;
};

Output main(Input input)
{
    Output output;
    output.Color = input.Color;
    output.Position = mul(ViewProjection, float4(input.Position, 1.0f));
    return output;
}
)";

const char* kFragmentShaderSource = R"(
struct Input
{
    float4 Color : TEXCOORD0;
};

float4 main(Input input) : SV_Target0
{
    return input.Color;
}
)";

// Uniforms the mesh pipeline reads. Laid out to match the cbuffer below:
// every member is a multiple of 16 bytes, so HLSL's packing rules place them
// at the same offsets this struct does.
struct mesh_uniforms {
    float view_projection[16];
    float model[16];
    // xyz scales normals back after the model matrix' non-uniform scale; w is
    // padding to keep the float4 alignment the cbuffer expects.
    float normal_scale[4];
    float base_color[4];
};

const char* kMeshVertexShaderSource = R"(
cbuffer UniformBlock : register(b0, space1)
{
    float4x4 ViewProjection;
    float4x4 Model;
    float4 NormalScale;
    float4 BaseColor;
};

struct Input
{
    float3 Position : TEXCOORD0;
    float3 Normal : TEXCOORD1;
    float2 UV : TEXCOORD2;
    float4 Color : TEXCOORD3;
};

struct Output
{
    float4 Color : TEXCOORD0;
    float3 Normal : TEXCOORD1;
    float4 Position : SV_Position;
};

Output main(Input input)
{
    Output output;
    float4 world = mul(Model, float4(input.Position, 1.0f));
    output.Position = mul(ViewProjection, world);
    // The model matrix only ever scales and translates here, so the inverse
    // transpose reduces to dividing each axis by its scale.
    output.Normal = normalize(input.Normal * NormalScale.xyz);
    output.Color = input.Color * BaseColor;
    return output;
}
)";

// Hemisphere ambient plus one fixed directional light, matching the direction
// the box shader's hand-picked per-face brightnesses imply: the scene reads the
// same whether a shape came from a box or from a mesh.
const char* kMeshFragmentShaderSource = R"(
struct Input
{
    float4 Color : TEXCOORD0;
    float3 Normal : TEXCOORD1;
};

float4 main(Input input) : SV_Target0
{
    float3 normal = normalize(input.Normal);
    float3 light_direction = normalize(float3(-0.3f, 0.9f, -0.35f));
    // abs() rather than saturate(): the pipeline does not cull, so a face seen
    // from behind should still be lit rather than falling to pure ambient.
    float diffuse = abs(dot(normal, light_direction));
    float brightness = 0.4f + 0.6f * diffuse;
    return float4(input.Color.rgb * brightness, input.Color.a);
}
)";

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

    SDL_GPUTexture* texture = backend.create_texture(create_info);
    if (!texture)
        SDL_Log("Failed to create depth texture: %s", SDL_GetError());
    return texture;
}

// Builds the pipeline that draws uploaded meshes. It shares the box pipeline's
// targets and depth state so both can draw into the same render pass; only the
// vertex layout and shaders differ.
SDL_GPUGraphicsPipeline* create_mesh_pipeline(sdl_backend& backend)
{
    SDL_GPUShader* vertex_shader = backend.compile_graphics_shader_hlsl(
        kMeshVertexShaderSource, "main", SDL_SHADERCROSS_SHADERSTAGE_VERTEX, 1);
    SDL_GPUShader* fragment_shader = backend.compile_graphics_shader_hlsl(
        kMeshFragmentShaderSource, "main", SDL_SHADERCROSS_SHADERSTAGE_FRAGMENT,
        0);
    if (!vertex_shader || !fragment_shader) {
        SDL_Log("Failed to compile mesh shaders: %s", SDL_GetError());
        if (vertex_shader)
            backend.release_shader(vertex_shader);
        if (fragment_shader)
            backend.release_shader(fragment_shader);
        return nullptr;
    }

    SDL_GPUVertexBufferDescription vertex_buffer_desc{};
    vertex_buffer_desc.slot       = 0;
    vertex_buffer_desc.pitch      = sizeof(mesh_vertex);
    vertex_buffer_desc.input_rate = SDL_GPU_VERTEXINPUTRATE_VERTEX;

    // Mirrors mesh_vertex field for field; the loader converts every source
    // file to that layout so this never has to vary per mesh.
    SDL_GPUVertexAttribute attributes[4]{};
    attributes[0].location = 0;
    attributes[0].format   = SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3;
    attributes[0].offset   = offsetof(mesh_vertex, position);
    attributes[1].location = 1;
    attributes[1].format   = SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3;
    attributes[1].offset   = offsetof(mesh_vertex, normal);
    attributes[2].location = 2;
    attributes[2].format   = SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2;
    attributes[2].offset   = offsetof(mesh_vertex, uv);
    attributes[3].location = 3;
    attributes[3].format   = SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4;
    attributes[3].offset   = offsetof(mesh_vertex, color);

    SDL_GPUColorTargetDescription color_target_desc{};
    color_target_desc.format = backend.get_swapchain_texture_format();

    SDL_GPUGraphicsPipelineCreateInfo pipeline_info{};
    pipeline_info.vertex_shader   = vertex_shader;
    pipeline_info.fragment_shader = fragment_shader;
    pipeline_info.vertex_input_state.vertex_buffer_descriptions =
        &vertex_buffer_desc;
    pipeline_info.vertex_input_state.num_vertex_buffers    = 1;
    pipeline_info.vertex_input_state.vertex_attributes     = attributes;
    pipeline_info.vertex_input_state.num_vertex_attributes = 4;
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

    SDL_GPUGraphicsPipeline* pipeline =
        backend.create_graphics_pipeline(pipeline_info);
    if (!pipeline)
        SDL_Log("Failed to create mesh pipeline: %s", SDL_GetError());

    backend.release_shader(vertex_shader);
    backend.release_shader(fragment_shader);
    return pipeline;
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

// Draws every primitive of a mesh, pushing fresh uniforms per primitive so each
// one is tinted by its own material.
void draw_mesh(sdl_backend& backend, SDL_GPUCommandBuffer* cmd_buf,
               SDL_GPURenderPass* render_pass, const gpu_mesh& mesh,
               const float4x4& view_projection, const float4x4& model)
{
    SDL_GPUBufferBinding vertex_binding{};
    vertex_binding.buffer = mesh.vertex_buffer;
    backend.bind_vertex_buffers(render_pass, 0, &vertex_binding, 1);

    SDL_GPUBufferBinding index_binding{};
    index_binding.buffer = mesh.index_buffer;
    backend.bind_index_buffer(render_pass, index_binding,
                              SDL_GPU_INDEXELEMENTSIZE_32BIT);

    mesh_uniforms uniforms{};
    std::memcpy(uniforms.view_projection, view_projection.m,
                sizeof(uniforms.view_projection));
    std::memcpy(uniforms.model, model.m, sizeof(uniforms.model));
    for (int axis = 0; axis < 3; ++axis) {
        const float scale = model.m[axis * 4 + axis];
        uniforms.normal_scale[axis] = scale != 0.0f ? 1.0f / scale : 1.0f;
    }
    uniforms.normal_scale[3] = 0.0f;

    for (const mesh_primitive& primitive : mesh.primitives) {
        const float* base_color = nullptr;
        if (primitive.material >= 0 &&
            static_cast<size_t>(primitive.material) < mesh.materials.size())
            base_color = mesh.materials[primitive.material].base_color;

        if (base_color)
            std::memcpy(uniforms.base_color, base_color,
                        sizeof(uniforms.base_color));
        else
            uniforms.base_color[0] = uniforms.base_color[1] =
                uniforms.base_color[2] = uniforms.base_color[3] = 1.0f;

        backend.push_vertex_uniform_data(cmd_buf, 0, &uniforms,
                                         sizeof(uniforms));
        backend.draw_indexed_primitives(render_pass, primitive.index_count, 1,
                                        primitive.first_index, 0, 0);
    }
}
}  // namespace

bool renderer_init(sdl_backend& backend, gpu_render_state& state)
{
    SDL_GPUShader* vertex_shader = backend.compile_graphics_shader_hlsl(
        kVertexShaderSource, "main", SDL_SHADERCROSS_SHADERSTAGE_VERTEX, 1);
    SDL_GPUShader* fragment_shader = backend.compile_graphics_shader_hlsl(
        kFragmentShaderSource, "main", SDL_SHADERCROSS_SHADERSTAGE_FRAGMENT,
        0);
    if (!vertex_shader || !fragment_shader) {
        if (vertex_shader)
            backend.release_shader(vertex_shader);
        if (fragment_shader)
            backend.release_shader(fragment_shader);
        return false;
    }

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

    state.pipeline = backend.create_graphics_pipeline(pipeline_info);

    // The pipeline copies what it needs from the shaders; they can be released now.
    backend.release_shader(vertex_shader);
    backend.release_shader(fragment_shader);

    if (!state.pipeline)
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
    // fail to compile.
    state.mesh_pipeline = create_mesh_pipeline(backend);

    return true;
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
    if (state.mesh_pipeline) {
        backend.release_graphics_pipeline(state.mesh_pipeline);
        state.mesh_pipeline = nullptr;
    }
    if (state.pipeline) {
        backend.release_graphics_pipeline(state.pipeline);
        state.pipeline = nullptr;
    }
}

void renderer_draw_game(sdl_backend& backend, gpu_render_state& state,
                        render_resources& resources, assets& asset_store,
                        const game_state& game)
{
    // Uploaded on the first frame and cached by render_resources after that.
    // The asset is checked first because get_or_upload_mesh logs a missing mesh
    // as an error, which would repeat every frame when the model failed to
    // load; here that case is expected and simply draws the player as a box.
    const gpu_mesh* player_mesh = nullptr;
    if (state.mesh_pipeline && asset_store.get_mesh(kPlayerMeshName))
        player_mesh = resources.get_or_upload_mesh(asset_store, kPlayerMeshName);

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

    void* mapped = backend.map_transfer_buffer(state.transfer_buffer, true);
    std::memcpy(mapped, vertices.data(), sizeof(vertex) * vertices.size());
    backend.unmap_transfer_buffer(state.transfer_buffer);

    SDL_GPUCopyPass* copy_pass = backend.begin_copy_pass(cmd_buf);

    SDL_GPUTransferBufferLocation source{};
    source.transfer_buffer = state.transfer_buffer;
    source.offset          = 0;

    SDL_GPUBufferRegion destination{};
    destination.buffer = state.vertex_buffer;
    destination.offset = 0;
    destination.size   = static_cast<Uint32>(sizeof(vertex) * vertices.size());

    backend.upload_to_buffer(copy_pass, source, destination, true);
    backend.end_copy_pass(copy_pass);

    const float4x4 view_projection = camera_compute_view_projection(
        state.camera, game, static_cast<float>(window_width),
        static_cast<float>(window_height));
    backend.push_vertex_uniform_data(cmd_buf, 0, view_projection.m,
                                     sizeof(view_projection.m));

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

    if (player_mesh) {
        backend.bind_graphics_pipeline(render_pass, state.mesh_pipeline);
        draw_mesh(backend, cmd_buf, render_pass, *player_mesh, view_projection,
                  fit_bounds_to_box(player_mesh->bounds_min,
                                    player_mesh->bounds_max, game.player));
    }

    backend.end_render_pass(render_pass);

    backend.submit_command_buffer(cmd_buf);
}

}  // namespace lumi
