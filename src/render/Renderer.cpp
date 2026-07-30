#include "render/Renderer.hpp"

#include <SDL3_shadercross/SDL_shadercross.h>

#include <cstddef>
#include <cstring>
#include <vector>

namespace {

struct Vertex {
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

SDL_GPUShader* CompileShader(SDL_GPUDevice* device, const char* source,
                             SDL_ShaderCross_ShaderStage stage,
                             Uint32 numUniformBuffers)
{
    SDL_ShaderCross_HLSL_Info hlslInfo{};
    hlslInfo.source       = source;
    hlslInfo.entrypoint   = "main";
    hlslInfo.include_dir  = nullptr;
    hlslInfo.defines      = nullptr;
    hlslInfo.shader_stage = stage;
    hlslInfo.props        = 0;

    size_t spirvSize = 0;
    void*  spirv = SDL_ShaderCross_CompileSPIRVFromHLSL(&hlslInfo, &spirvSize);
    if (!spirv) {
        SDL_Log("SDL_ShaderCross_CompileSPIRVFromHLSL failed: %s",
                SDL_GetError());
        return nullptr;
    }

    SDL_ShaderCross_SPIRV_Info spirvInfo{};
    spirvInfo.bytecode      = static_cast<const Uint8*>(spirv);
    spirvInfo.bytecode_size = spirvSize;
    spirvInfo.entrypoint    = "main";
    spirvInfo.shader_stage  = stage;
    spirvInfo.props         = 0;

    SDL_ShaderCross_GraphicsShaderResourceInfo resourceInfo{};
    resourceInfo.num_uniform_buffers = numUniformBuffers;

    SDL_GPUShader* shader = SDL_ShaderCross_CompileGraphicsShaderFromSPIRV(
        device, &spirvInfo, &resourceInfo, 0);
    SDL_free(spirv);

    if (!shader)
        SDL_Log("SDL_ShaderCross_CompileGraphicsShaderFromSPIRV failed: %s",
                SDL_GetError());

    return shader;
}

// Appends one face (two triangles, wound counter-clockwise when viewed from
// outside the box) shaded by a fixed brightness so the faces read as
// distinct surfaces under the camera's tilt.
void AppendFace(std::vector<Vertex>& out, const Vertex& a, const Vertex& b,
                const Vertex& c, const Vertex& d)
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
void AppendBoxVertices(std::vector<Vertex>& out, const Box3& box, float r,
                       float g, float b)
{
    const float x0 = box.x, x1 = box.x + box.w;
    const float y0 = box.y, y1 = box.y + box.h;
    const float z0 = box.z, z1 = box.z + box.d;

    auto vertexAt = [&](float x, float y, float z, float brightness) {
        return Vertex{x, y, z, r * brightness, g * brightness, b * brightness,
                     1.0f};
    };

    // Top (+Y): brightest, this is what a near-overhead-tilted camera sees most of.
    {
        constexpr float k = 1.0f;
        AppendFace(out, vertexAt(x0, y1, z0, k), vertexAt(x1, y1, z0, k),
                  vertexAt(x1, y1, z1, k), vertexAt(x0, y1, z1, k));
    }
    // Front (-Z, faces the camera): full brightness, this is the "2D sprite" face.
    {
        constexpr float k = 0.9f;
        AppendFace(out, vertexAt(x0, y0, z0, k), vertexAt(x1, y0, z0, k),
                  vertexAt(x1, y1, z0, k), vertexAt(x0, y1, z0, k));
    }
    // Back (+Z): darkest.
    {
        constexpr float k = 0.55f;
        AppendFace(out, vertexAt(x1, y0, z1, k), vertexAt(x0, y0, z1, k),
                  vertexAt(x0, y1, z1, k), vertexAt(x1, y1, z1, k));
    }
    // Left (-X).
    {
        constexpr float k = 0.7f;
        AppendFace(out, vertexAt(x0, y0, z1, k), vertexAt(x0, y0, z0, k),
                  vertexAt(x0, y1, z0, k), vertexAt(x0, y1, z1, k));
    }
    // Right (+X).
    {
        constexpr float k = 0.7f;
        AppendFace(out, vertexAt(x1, y0, z0, k), vertexAt(x1, y0, z1, k),
                  vertexAt(x1, y1, z1, k), vertexAt(x1, y1, z0, k));
    }
    // Bottom (-Y): never visible from above, kept dark.
    {
        constexpr float k = 0.4f;
        AppendFace(out, vertexAt(x0, y0, z1, k), vertexAt(x1, y0, z1, k),
                  vertexAt(x1, y0, z0, k), vertexAt(x0, y0, z0, k));
    }
}

SDL_GPUTexture* CreateDepthTexture(SDL_GPUDevice* device, Uint32 width,
                                   Uint32 height)
{
    SDL_GPUTextureCreateInfo createInfo{};
    createInfo.type                 = SDL_GPU_TEXTURETYPE_2D;
    createInfo.format               = SDL_GPU_TEXTUREFORMAT_D16_UNORM;
    createInfo.width                = width;
    createInfo.height               = height;
    createInfo.layer_count_or_depth = 1;
    createInfo.num_levels           = 1;
    createInfo.sample_count         = SDL_GPU_SAMPLECOUNT_1;
    createInfo.usage                = SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET;

    SDL_GPUTexture* texture = SDL_CreateGPUTexture(device, &createInfo);
    if (!texture)
        SDL_Log("Failed to create depth texture: %s", SDL_GetError());
    return texture;
}

}  // namespace

namespace render {

bool RendererInit(SDL_GPUDevice* device, SDL_Window* window,
                  GpuRenderState& state)
{
    if (!SDL_ShaderCross_Init()) {
        SDL_Log("SDL_ShaderCross_Init failed: %s", SDL_GetError());
        return false;
    }

    SDL_GPUShader* vertexShader =
        CompileShader(device, kVertexShaderSource,
                     SDL_SHADERCROSS_SHADERSTAGE_VERTEX, 1);
    SDL_GPUShader* fragmentShader = CompileShader(
        device, kFragmentShaderSource, SDL_SHADERCROSS_SHADERSTAGE_FRAGMENT, 0);
    if (!vertexShader || !fragmentShader) {
        if (vertexShader)
            SDL_ReleaseGPUShader(device, vertexShader);
        if (fragmentShader)
            SDL_ReleaseGPUShader(device, fragmentShader);
        return false;
    }

    SDL_GPUVertexBufferDescription vertexBufferDesc{};
    vertexBufferDesc.slot               = 0;
    vertexBufferDesc.pitch              = sizeof(Vertex);
    vertexBufferDesc.input_rate         = SDL_GPU_VERTEXINPUTRATE_VERTEX;
    vertexBufferDesc.instance_step_rate = 0;

    SDL_GPUVertexAttribute attributes[2]{};
    attributes[0].location    = 0;
    attributes[0].buffer_slot = 0;
    attributes[0].format      = SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3;
    attributes[0].offset      = offsetof(Vertex, x);
    attributes[1].location    = 1;
    attributes[1].buffer_slot = 0;
    attributes[1].format      = SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4;
    attributes[1].offset      = offsetof(Vertex, r);

    SDL_GPUColorTargetDescription colorTargetDesc{};
    colorTargetDesc.format = SDL_GetGPUSwapchainTextureFormat(device, window);

    SDL_GPUGraphicsPipelineCreateInfo pipelineInfo{};
    pipelineInfo.vertex_shader   = vertexShader;
    pipelineInfo.fragment_shader = fragmentShader;
    pipelineInfo.vertex_input_state.vertex_buffer_descriptions =
        &vertexBufferDesc;
    pipelineInfo.vertex_input_state.num_vertex_buffers    = 1;
    pipelineInfo.vertex_input_state.vertex_attributes     = attributes;
    pipelineInfo.vertex_input_state.num_vertex_attributes = 2;
    pipelineInfo.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
    // Boxes are viewed from a single fixed angle and never seen from behind,
    // so culling isn't needed and skipping it avoids winding-order bugs.
    pipelineInfo.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
    pipelineInfo.target_info.color_target_descriptions = &colorTargetDesc;
    pipelineInfo.target_info.num_color_targets         = 1;
    pipelineInfo.target_info.depth_stencil_format = SDL_GPU_TEXTUREFORMAT_D16_UNORM;
    pipelineInfo.target_info.has_depth_stencil_target = true;
    pipelineInfo.depth_stencil_state.enable_depth_test  = true;
    pipelineInfo.depth_stencil_state.enable_depth_write = true;
    pipelineInfo.depth_stencil_state.compare_op = SDL_GPU_COMPAREOP_LESS_OR_EQUAL;

    state.pipeline = SDL_CreateGPUGraphicsPipeline(device, &pipelineInfo);

    // The pipeline copies what it needs from the shaders; they can be released now.
    SDL_ReleaseGPUShader(device, vertexShader);
    SDL_ReleaseGPUShader(device, fragmentShader);

    if (!state.pipeline) {
        SDL_Log("SDL_CreateGPUGraphicsPipeline failed: %s", SDL_GetError());
        return false;
    }

    SDL_GPUBufferCreateInfo vertexBufferInfo{};
    vertexBufferInfo.usage = SDL_GPU_BUFFERUSAGE_VERTEX;
    vertexBufferInfo.size  = sizeof(Vertex) * kMaxVertices;
    state.vertexBuffer     = SDL_CreateGPUBuffer(device, &vertexBufferInfo);

    SDL_GPUTransferBufferCreateInfo transferBufferInfo{};
    transferBufferInfo.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
    transferBufferInfo.size  = sizeof(Vertex) * kMaxVertices;
    state.transferBuffer =
        SDL_CreateGPUTransferBuffer(device, &transferBufferInfo);

    if (!state.vertexBuffer || !state.transferBuffer) {
        SDL_Log("Failed to create vertex/transfer buffer: %s", SDL_GetError());
        return false;
    }

    int windowWidth = 0, windowHeight = 0;
    SDL_GetWindowSizeInPixels(window, &windowWidth, &windowHeight);
    state.depthTexture = CreateDepthTexture(
        device, static_cast<Uint32>(windowWidth), static_cast<Uint32>(windowHeight));
    if (!state.depthTexture)
        return false;
    state.depthTextureWidth  = static_cast<Uint32>(windowWidth);
    state.depthTextureHeight = static_cast<Uint32>(windowHeight);

    return true;
}

void RendererShutdown(SDL_GPUDevice* device, GpuRenderState& state)
{
    if (state.depthTexture) {
        SDL_ReleaseGPUTexture(device, state.depthTexture);
        state.depthTexture = nullptr;
    }
    if (state.transferBuffer) {
        SDL_ReleaseGPUTransferBuffer(device, state.transferBuffer);
        state.transferBuffer = nullptr;
    }
    if (state.vertexBuffer) {
        SDL_ReleaseGPUBuffer(device, state.vertexBuffer);
        state.vertexBuffer = nullptr;
    }
    if (state.pipeline) {
        SDL_ReleaseGPUGraphicsPipeline(device, state.pipeline);
        state.pipeline = nullptr;
    }
    SDL_ShaderCross_Quit();
}

void RendererDrawGame(SDL_GPUDevice* device, SDL_Window* window,
                      GpuRenderState& state, const GameState& game)
{
    SDL_GPUCommandBuffer* cmdBuf = SDL_AcquireGPUCommandBuffer(device);
    if (!cmdBuf) {
        SDL_Log("SDL_AcquireGPUCommandBuffer failed: %s", SDL_GetError());
        return;
    }

    SDL_GPUTexture* swapchainTexture = nullptr;
    Uint32          windowWidth = 0, windowHeight = 0;
    if (!SDL_WaitAndAcquireGPUSwapchainTexture(
            cmdBuf, window, &swapchainTexture, &windowWidth, &windowHeight)) {
        SDL_Log("SDL_WaitAndAcquireGPUSwapchainTexture failed: %s",
                SDL_GetError());
        SDL_CancelGPUCommandBuffer(cmdBuf);
        return;
    }

    if (!swapchainTexture) {
        // Window is minimized or too many frames are in flight; nothing to draw.
        SDL_SubmitGPUCommandBuffer(cmdBuf);
        return;
    }

    if (windowWidth != state.depthTextureWidth ||
        windowHeight != state.depthTextureHeight) {
        SDL_ReleaseGPUTexture(device, state.depthTexture);
        state.depthTexture = CreateDepthTexture(device, windowWidth, windowHeight);
        state.depthTextureWidth  = windowWidth;
        state.depthTextureHeight = windowHeight;
    }

    std::vector<Vertex> vertices;
    vertices.reserve(kMaxVertices);
    AppendBoxVertices(vertices, game.floor, 0.31373f, 0.31373f, 0.31373f);
    AppendBoxVertices(vertices, game.player, 0.86275f, 0.31373f, 0.31373f);

    void* mapped = SDL_MapGPUTransferBuffer(device, state.transferBuffer, true);
    std::memcpy(mapped, vertices.data(), sizeof(Vertex) * vertices.size());
    SDL_UnmapGPUTransferBuffer(device, state.transferBuffer);

    SDL_GPUCopyPass* copyPass = SDL_BeginGPUCopyPass(cmdBuf);

    SDL_GPUTransferBufferLocation source{};
    source.transfer_buffer = state.transferBuffer;
    source.offset          = 0;

    SDL_GPUBufferRegion destination{};
    destination.buffer = state.vertexBuffer;
    destination.offset = 0;
    destination.size   = static_cast<Uint32>(sizeof(Vertex) * vertices.size());

    SDL_UploadToGPUBuffer(copyPass, &source, &destination, true);
    SDL_EndGPUCopyPass(copyPass);

    const Mat4 viewProjection = CameraComputeViewProjection(
        state.camera, game, static_cast<float>(windowWidth),
        static_cast<float>(windowHeight));
    SDL_PushGPUVertexUniformData(cmdBuf, 0, viewProjection.m,
                                 sizeof(viewProjection.m));

    SDL_GPUColorTargetInfo colorTarget{};
    colorTarget.texture     = swapchainTexture;
    colorTarget.clear_color = SDL_FColor{0.11765f, 0.11765f, 0.11765f, 1.0f};
    colorTarget.load_op     = SDL_GPU_LOADOP_CLEAR;
    colorTarget.store_op    = SDL_GPU_STOREOP_STORE;

    SDL_GPUDepthStencilTargetInfo depthTarget{};
    depthTarget.texture     = state.depthTexture;
    depthTarget.clear_depth = 1.0f;
    depthTarget.load_op     = SDL_GPU_LOADOP_CLEAR;
    depthTarget.store_op    = SDL_GPU_STOREOP_DONT_CARE;
    depthTarget.stencil_load_op  = SDL_GPU_LOADOP_DONT_CARE;
    depthTarget.stencil_store_op = SDL_GPU_STOREOP_DONT_CARE;

    SDL_GPURenderPass* renderPass =
        SDL_BeginGPURenderPass(cmdBuf, &colorTarget, 1, &depthTarget);
    SDL_BindGPUGraphicsPipeline(renderPass, state.pipeline);

    SDL_GPUBufferBinding vertexBinding{};
    vertexBinding.buffer = state.vertexBuffer;
    vertexBinding.offset = 0;
    SDL_BindGPUVertexBuffers(renderPass, 0, &vertexBinding, 1);

    SDL_DrawGPUPrimitives(renderPass, static_cast<Uint32>(vertices.size()), 1,
                          0, 0);
    SDL_EndGPURenderPass(renderPass);

    SDL_SubmitGPUCommandBuffer(cmdBuf);
}

}  // namespace render
