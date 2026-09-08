#include "render/imgui_overlay.hpp"

#include <imgui.h>
#include <imgui_impl_sdl3.h>
#include <imgui_impl_sdlgpu3.h>

namespace lumi {

bool imgui_overlay_init(sdl_backend& backend)
{
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();

    // The only window this overlay ever shows is the pinned FPS text below,
    // so there is no layout worth persisting across runs.
    ImGui::GetIO().IniFilename = nullptr;

    if (!ImGui_ImplSDL3_InitForSDLGPU(backend.window())) {
        SDL_Log("ImGui_ImplSDL3_InitForSDLGPU failed");
        return false;
    }

    ImGui_ImplSDLGPU3_InitInfo init_info{};
    init_info.Device            = backend.device();
    init_info.ColorTargetFormat = backend.get_swapchain_texture_format();
    init_info.MSAASamples       = SDL_GPU_SAMPLECOUNT_1;

    if (!ImGui_ImplSDLGPU3_Init(&init_info)) {
        SDL_Log("ImGui_ImplSDLGPU3_Init failed");
        ImGui_ImplSDL3_Shutdown();
        return false;
    }

    return true;
}

void imgui_overlay_shutdown()
{
    ImGui_ImplSDLGPU3_Shutdown();
    ImGui_ImplSDL3_Shutdown();
    ImGui::DestroyContext();
}

void imgui_overlay_process_event(const SDL_Event& event)
{
    ImGui_ImplSDL3_ProcessEvent(&event);
}

void imgui_overlay_new_frame()
{
    ImGui_ImplSDLGPU3_NewFrame();
    ImGui_ImplSDL3_NewFrame();
    ImGui::NewFrame();
}

void imgui_overlay_draw_fps()
{
    constexpr ImGuiWindowFlags flags =
        ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
        ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing |
        ImGuiWindowFlags_NoNav | ImGuiWindowFlags_AlwaysAutoResize;

    ImGui::SetNextWindowPos(ImVec2(10.0f, 10.0f));
    ImGui::SetNextWindowBgAlpha(0.35f);
    ImGui::Begin("FPS", nullptr, flags);
    ImGui::Text("FPS: %.1f", ImGui::GetIO().Framerate);
    ImGui::End();
}

void imgui_overlay_prepare(SDL_GPUCommandBuffer* cmd_buf)
{
    ImGui::Render();
    ImGui_ImplSDLGPU3_PrepareDrawData(ImGui::GetDrawData(), cmd_buf);
}

void imgui_overlay_render(SDL_GPUCommandBuffer* cmd_buf,
                          SDL_GPURenderPass*    render_pass)
{
    ImGui_ImplSDLGPU3_RenderDrawData(ImGui::GetDrawData(), cmd_buf, render_pass);
}

}  // namespace lumi
