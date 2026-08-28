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
    if (state.pipeline) {
        backend.release_graphics_pipeline(state.pipeline);
        state.pipeline = nullptr;
    }
}

void renderer_draw_game(sdl_backend& backend, gpu_render_state& state,
                        const game_state& game)
{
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
    append_box_vertices(vertices, game.player, 0.86275f, 0.31373f, 0.31373f);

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
    backend.end_render_pass(render_pass);

    backend.submit_command_buffer(cmd_buf);
}

}  // namespace lumi
