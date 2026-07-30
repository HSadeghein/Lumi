#pragma once

#include <SDL3/SDL.h>

#include "game/Game.hpp"
#include "render/Camera.hpp"

namespace render {

// GPU resources needed to draw the game world; owned by AppState, created
// once via RendererInit and destroyed via RendererShutdown.
struct GpuRenderState {
    SDL_GPUGraphicsPipeline* pipeline       = nullptr;
    SDL_GPUBuffer*           vertexBuffer   = nullptr;
    SDL_GPUTransferBuffer*   transferBuffer = nullptr;
    // Depth buffer for the 3D world; (re)created to match the window size.
    SDL_GPUTexture*          depthTexture   = nullptr;
    Uint32                   depthTextureWidth  = 0;
    Uint32                   depthTextureHeight = 0;
    Camera                   camera{};
};

// Compiles the built-in shape shaders and builds the graphics pipeline used
// to draw the floor/player as colored 3D boxes. Returns false on failure.
[[nodiscard]] bool RendererInit(SDL_GPUDevice* device, SDL_Window* window,
                                GpuRenderState& state);

// Releases the pipeline/buffers created by RendererInit.
void RendererShutdown(SDL_GPUDevice* device, GpuRenderState& state);

// Renders one frame: builds the floor/player boxes in world space, uploads
// them to the GPU, and draws them through a fixed-angle orthographic camera
// that follows the player.
void RendererDrawGame(SDL_GPUDevice* device, SDL_Window* window,
                      GpuRenderState& state, const GameState& game);

}  // namespace render
