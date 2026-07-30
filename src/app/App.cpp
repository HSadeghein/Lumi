#include "app/App.hpp"

#include "render/Renderer.hpp"

namespace {
float GetFrameDeltaSeconds(Uint64& previousTicks)
{
    const Uint64 currentTicks = SDL_GetTicks();
    const float  delta =
        static_cast<float>(currentTicks - previousTicks) / 1000.0f;
    previousTicks = currentTicks;
    return delta > 0.0f ? delta : 0.016f;
}
}  // namespace

bool AppInit(AppState& app)
{
    if (!SDL_Init(SDL_INIT_VIDEO)) {
        SDL_Log("SDL_Init failed: %s", SDL_GetError());
        return false;
    }

    app.window = SDL_CreateWindow("SDL3 Platformer", app.windowWidth,
                                  app.windowHeight, 0);
    if (!app.window) {
        SDL_Log("SDL_CreateWindow failed: %s", SDL_GetError());
        return false;
    }

    SDL_GPUShaderFormat shaderFormat =
        SDL_GPU_SHADERFORMAT_SPIRV | SDL_GPU_SHADERFORMAT_DXIL;
    app.device = SDL_CreateGPUDevice(shaderFormat, false, NULL);
    if (!app.device) {
        SDL_Log("SDL_CreateGPUDevice failed: %s", SDL_GetError());
        return false;
    }

    if (!SDL_ClaimWindowForGPUDevice(app.device, app.window)) {
        SDL_Log("SDL_ClaimWindowForGPUDevice failed: %s", SDL_GetError());
        return false;
    }

    if (!render::RendererInit(app.device, app.window, app.renderState)) {
        SDL_Log("RendererInit failed");
        return false;
    }

    // RenderResources acquires the GPU device here; destructor releases all handles.
    app.resources = std::make_unique<render::RenderResources>(app.device);

    GameInit(app.game);
    SDL_Log("Using GPU driver: %s", SDL_GetGPUDeviceDriver(app.device));
    return true;
}

void AppRun(AppState& app)
{
    Uint64 previousTicks = SDL_GetTicks();

    while (app.running) {
        const float dt = GetFrameDeltaSeconds(previousTicks);

        InputBeginFrame(app.input);

        SDL_Event event;
        while (SDL_PollEvent(&event))
            InputHandleEvent(app.input, event);

        InputUpdateKeyboardState(app.input);

        if (app.input.quitRequested || app.input.escapePressed)
            app.running = false;

        GameUpdate(app.game, app.input, dt);

        render::RendererDrawGame(app.device, app.window, app.renderState,
                                 app.game);
    }
}

void AppShutdown(AppState& app)
{
    // Destroy all GPU texture/shader handles before the device is destroyed.
    app.resources.reset();

    if (app.device) {
        render::RendererShutdown(app.device, app.renderState);

        if (app.window)
            SDL_ReleaseWindowFromGPUDevice(app.device, app.window);

        SDL_DestroyGPUDevice(app.device);
        app.device = nullptr;
    }

    if (app.window) {
        SDL_DestroyWindow(app.window);
        app.window = nullptr;
    }

    SDL_Quit();
}
