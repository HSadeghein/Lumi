#include "render/imgui_overlay.hpp"

#include <imgui.h>
#include <imgui_impl_sdl3.h>
#include <imgui_impl_sdlgpu3.h>

#include <utility>

#include "shared/composite_constants.h"

namespace lumi {

namespace {

// ImGui keeps one global context; a second overlay would share and then
// destroy it out from under the first.
bool g_overlay_alive = false;

}  // namespace

std::optional<imgui_overlay> imgui_overlay::create(sdl_backend& backend)
{
    SDL_assert(!g_overlay_alive && "only one imgui_overlay may exist");

    imgui_overlay overlay;
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    overlay.m_owns_context = true;
    g_overlay_alive        = true;

    // The overlay only shows small windows pinned in place (FPS, G-buffer
    // view), so there is no layout worth persisting across runs.
    ImGui::GetIO().IniFilename = nullptr;

    if (!ImGui_ImplSDL3_InitForSDLGPU(backend.window())) {
        SDL_Log("ImGui_ImplSDL3_InitForSDLGPU failed");
        return std::nullopt;
    }
    overlay.m_owns_sdl_backend = true;

    ImGui_ImplSDLGPU3_InitInfo init_info{};
    init_info.Device            = backend.device();
    init_info.ColorTargetFormat = backend.get_swapchain_texture_format();
    init_info.MSAASamples       = SDL_GPU_SAMPLECOUNT_1;

    if (!ImGui_ImplSDLGPU3_Init(&init_info)) {
        SDL_Log("ImGui_ImplSDLGPU3_Init failed");
        return std::nullopt;
    }
    overlay.m_owns_gpu_backend = true;

    return overlay;
}

imgui_overlay::imgui_overlay(imgui_overlay&& other) noexcept
    : m_owns_context(std::exchange(other.m_owns_context, false)),
      m_owns_sdl_backend(std::exchange(other.m_owns_sdl_backend, false)),
      m_owns_gpu_backend(std::exchange(other.m_owns_gpu_backend, false))
{}

imgui_overlay& imgui_overlay::operator=(imgui_overlay&& other) noexcept
{
    if (this != &other) {
        release();
        m_owns_context     = std::exchange(other.m_owns_context, false);
        m_owns_sdl_backend = std::exchange(other.m_owns_sdl_backend, false);
        m_owns_gpu_backend = std::exchange(other.m_owns_gpu_backend, false);
    }
    return *this;
}

imgui_overlay::~imgui_overlay()
{
    release();
}

void imgui_overlay::release()
{
    if (m_owns_gpu_backend)
        ImGui_ImplSDLGPU3_Shutdown();
    if (m_owns_sdl_backend)
        ImGui_ImplSDL3_Shutdown();
    if (m_owns_context) {
        ImGui::DestroyContext();
        g_overlay_alive = false;
    }
    m_owns_context     = false;
    m_owns_sdl_backend = false;
    m_owns_gpu_backend = false;
}

void imgui_overlay::process_event(const SDL_Event& event)
{
    ImGui_ImplSDL3_ProcessEvent(&event);
}

void imgui_overlay::new_frame()
{
    ImGui_ImplSDLGPU3_NewFrame();
    ImGui_ImplSDL3_NewFrame();
    ImGui::NewFrame();
}

void imgui_overlay::draw_fps()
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

void imgui_overlay::draw_gbuffer_view(uint32_t& view)
{
    // Indexed by GBUFFER_VIEW_*.
    static const char* const VIEW_NAMES[GBUFFER_VIEW_COUNT] = {
        "Final", "Albedo", "Normal", "Emissive", "Material ID", "Depth"};

    constexpr ImGuiWindowFlags flags =
        ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
        ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing |
        ImGuiWindowFlags_NoNav | ImGuiWindowFlags_AlwaysAutoResize;

    ImGui::SetNextWindowPos(ImVec2(10.0f, 45.0f));
    ImGui::SetNextWindowBgAlpha(0.35f);
    ImGui::Begin("G-buffer", nullptr, flags);

    int selected = view < GBUFFER_VIEW_COUNT ? static_cast<int>(view) : 0;
    ImGui::SetNextItemWidth(120.0f);
    if (ImGui::Combo("G-buffer", &selected, VIEW_NAMES,
                     static_cast<int>(GBUFFER_VIEW_COUNT)))
        view = static_cast<uint32_t>(selected);

    ImGui::End();
}

void imgui_overlay::draw_pixel_art(pixel_art_constants& style)
{
    ImGui::SetNextWindowPos(ImVec2(10.0f, 80.0f), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowCollapsed(true, ImGuiCond_FirstUseEver);
    if (ImGui::Begin("Pixel art", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::SetNextItemWidth(140.0f);
        ImGui::SliderFloat("Pixel size", &style.pixel_size, 1.0f, 8.0f, "%.0f",
                           ImGuiSliderFlags_AlwaysClamp);
        ImGui::SetNextItemWidth(140.0f);
        ImGui::SliderFloat("Light bands", &style.light_bands, 1.0f, 16.0f,
                           "%.0f", ImGuiSliderFlags_AlwaysClamp);
        ImGui::SetNextItemWidth(140.0f);
        ImGui::SliderFloat("Dither", &style.dither, 0.0f, 1.0f, "%.2f",
                           ImGuiSliderFlags_AlwaysClamp);
        ImGui::SetNextItemWidth(140.0f);
        ImGui::SliderFloat("Texture noise", &style.texture_noise, 0.0f, 0.3f,
                           "%.2f", ImGuiSliderFlags_AlwaysClamp);
        ImGui::SetNextItemWidth(140.0f);
        ImGui::SliderFloat("Edge rims", &style.edge_strength, 0.0f, 0.6f,
                           "%.2f", ImGuiSliderFlags_AlwaysClamp);
    }
    ImGui::End();
}

void imgui_overlay::prepare(SDL_GPUCommandBuffer* cmd_buf)
{
    ImGui::Render();
    ImGui_ImplSDLGPU3_PrepareDrawData(ImGui::GetDrawData(), cmd_buf);
}

void imgui_overlay::render(SDL_GPUCommandBuffer* cmd_buf,
                           SDL_GPURenderPass*    render_pass)
{
    ImGui_ImplSDLGPU3_RenderDrawData(ImGui::GetDrawData(), cmd_buf,
                                     render_pass);
}

}  // namespace lumi
