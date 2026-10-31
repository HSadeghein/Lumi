
#include "render/imgui_overlay.hpp"

#include <imgui.h>
#include <imgui_impl_sdl3.h>
#include <imgui_impl_vulkan.h>

#include <algorithm>
#include <cstring>
#include <utility>

#include "core/log.hpp"
#include "render/vk_internal.hpp"
#include "shared/composite_constants.h"

namespace lumi {

namespace {

// ImGui keeps one global context; a second overlay would share and then
// destroy it out from under the first.
bool g_overlay_alive = false;

// The colour format ImGui's pipeline renders into. ImGui keeps a pointer to
// it in its pipeline description, so it must outlive ImGui_ImplVulkan_Init.
VkFormat g_overlay_format = VK_FORMAT_B8G8R8A8_UNORM;

// ImGui's Vulkan backend loads its entry points through this (nothing here
// links the Vulkan loader; see CMakeLists.txt).
PFN_vkVoidFunction load_vulkan_function(const char* name, void* user)
{
    const gpu_device& device = *static_cast<const gpu_device*>(user);
    return device.instance.getDispatcher()->vkGetInstanceProcAddr(
        *device.instance, name);
}

}  // namespace

std::optional<imgui_overlay> imgui_overlay::create(vulkan_backend& backend)
{
    SDL_assert(!g_overlay_alive && "only one imgui_overlay may exist");

    imgui_overlay overlay;
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    overlay.m_owns_context = true;
    g_overlay_alive        = true;

    // One tools window that starts hidden, so there is no layout worth
    // persisting across runs.
    ImGui::GetIO().IniFilename = nullptr;

    if (!ImGui_ImplSDL3_InitForVulkan(backend.window())) {
        log_error("ImGui_ImplSDL3_InitForVulkan failed");
        return std::nullopt;
    }
    overlay.m_owns_sdl_backend = true;

    gpu_device& device = *backend.device();
    overlay.m_device   = &device;
    if (!ImGui_ImplVulkan_LoadFunctions(VK_API_VERSION_1_3,
                                        load_vulkan_function, &device)) {
        log_error("ImGui_ImplVulkan_LoadFunctions failed");
        return std::nullopt;
    }

    // Drawn last into the swapchain image, inside the post pass's dynamic
    // rendering.
    g_overlay_format = backend.get_swapchain_texture_format();
    ImGui_ImplVulkan_InitInfo init_info{};
    init_info.ApiVersion     = VK_API_VERSION_1_3;
    init_info.Instance       = *device.instance;
    init_info.PhysicalDevice = *device.physical;
    init_info.Device         = *device.device;
    init_info.QueueFamily    = device.queue_family;
    init_info.Queue          = *device.queue;
    // ImGui's own pool, for the font atlas and any texture the UI shows.
    init_info.DescriptorPoolSize = 64;
    init_info.MinImageCount      = 2;
    init_info.ImageCount    = std::max(backend.swapchain_image_count(), 2u);
    init_info.PipelineCache = *device.pipeline_cache;
    init_info.UseDynamicRendering          = true;
    init_info.PipelineInfoMain.MSAASamples = VK_SAMPLE_COUNT_1_BIT;
    init_info.PipelineInfoMain.PipelineRenderingCreateInfo = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO,
        .colorAttachmentCount    = 1,
        .pColorAttachmentFormats = &g_overlay_format,
    };
    if (!ImGui_ImplVulkan_Init(&init_info)) {
        log_error("ImGui_ImplVulkan_Init failed");
        return std::nullopt;
    }
    overlay.m_owns_gpu_backend = true;

    return overlay;
}

imgui_overlay::imgui_overlay(imgui_overlay&& other) noexcept
    : m_owns_context(std::exchange(other.m_owns_context, false)),
      m_owns_sdl_backend(std::exchange(other.m_owns_sdl_backend, false)),
      m_owns_gpu_backend(std::exchange(other.m_owns_gpu_backend, false)),
      m_device(other.m_device),
      m_tools_visible(other.m_tools_visible),
      m_pending_tab(other.m_pending_tab)
{}

imgui_overlay& imgui_overlay::operator=(imgui_overlay&& other) noexcept
{
    if (this != &other) {
        release();
        m_owns_context     = std::exchange(other.m_owns_context, false);
        m_owns_sdl_backend = std::exchange(other.m_owns_sdl_backend, false);
        m_owns_gpu_backend = std::exchange(other.m_owns_gpu_backend, false);
        m_device           = other.m_device;
        m_tools_visible    = other.m_tools_visible;
        m_pending_tab      = other.m_pending_tab;
    }
    return *this;
}

imgui_overlay::~imgui_overlay()
{
    release();
}

void imgui_overlay::release()
{
    if (m_owns_gpu_backend) {
        // ImGui destroys its buffers and pipeline immediately; the frames
        // in flight may still be drawing with them.
        gpu_wait_idle(m_device);
        ImGui_ImplVulkan_Shutdown();
    }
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
    ImGui_ImplVulkan_NewFrame();
    ImGui_ImplSDL3_NewFrame();
    ImGui::NewFrame();
}

bool imgui_overlay::wants_text_input() const
{
    return ImGui::GetIO().WantTextInput;
}

bool imgui_overlay::begin_tools()
{
    // Ignored while a text field has focus, so it cannot be hidden mid-edit.
    if (!ImGui::GetIO().WantTextInput &&
        ImGui::IsKeyPressed(ImGuiKey_F1, false))
        m_tools_visible = !m_tools_visible;
    if (!m_tools_visible)
        return false;

    // Beside the scene editor's hierarchy, under its menu bar.
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(
        ImVec2(viewport->WorkPos.x + 280.0f, viewport->WorkPos.y + 40.0f),
        ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize(ImVec2(360.0f, 480.0f), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowBgAlpha(0.85f);

    // Tighter than ImGui's defaults, popped in end_tools.
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(6.0f, 3.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(4.0f, 2.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(8.0f, 6.0f));
    if (!ImGui::Begin("Tools", &m_tools_visible)) {
        ImGui::End();
        ImGui::PopStyleVar(3);
        return false;
    }

    ImGui::TextDisabled("%.0f fps   F1: hide", ImGui::GetIO().Framerate);
    // Wide enough for the longest label on the right.
    ImGui::PushItemWidth(-130.0f);
    if (!ImGui::BeginTabBar("##tools")) {
        ImGui::PopItemWidth();
        ImGui::End();
        ImGui::PopStyleVar(3);
        return false;
    }
    return true;
}

void imgui_overlay::end_tools()
{
    ImGui::EndTabBar();
    ImGui::PopItemWidth();
    ImGui::End();
    ImGui::PopStyleVar(3);
}

bool imgui_overlay::begin_tab(const char* name)
{
    ImGuiTabItemFlags flags = ImGuiTabItemFlags_None;
    if (m_pending_tab && std::strcmp(m_pending_tab, name) == 0) {
        flags         = ImGuiTabItemFlags_SetSelected;
        m_pending_tab = nullptr;
    }
    return ImGui::BeginTabItem(name, nullptr, flags);
}

void imgui_overlay::end_tab()
{
    ImGui::EndTabItem();
}

void imgui_overlay::draw_gbuffer_view(uint32_t& view)
{
    // Indexed by GBUFFER_VIEW_*.
    static const char* const VIEW_NAMES[GBUFFER_VIEW_COUNT] = {
        "Final",           "Albedo",         "Normal",
        "Emissive",        "Material ID",    "Depth",
        "Shadow cascades", "Particle light", "Particle overdraw",
        "Smoke density",   "Smoke light",    "Smoke obstacles",
        "Smoke velocity"};

    int selected = view < GBUFFER_VIEW_COUNT ? static_cast<int>(view) : 0;
    if (ImGui::Combo("G-buffer", &selected, VIEW_NAMES,
                     static_cast<int>(GBUFFER_VIEW_COUNT)))
        view = static_cast<uint32_t>(selected);
}

void imgui_overlay::draw_pixel_art(pixel_art_constants& style)
{
    ImGui::SeparatorText("Pixel art");
    ImGui::SliderFloat("Pixel size", &style.pixel_size, 1.0f, 8.0f, "%.0f",
                       ImGuiSliderFlags_AlwaysClamp);
    ImGui::SliderFloat("Light bands", &style.light_bands, 1.0f, 16.0f, "%.0f",
                       ImGuiSliderFlags_AlwaysClamp);
    ImGui::SliderFloat("Dither", &style.dither, 0.0f, 1.0f, "%.2f",
                       ImGuiSliderFlags_AlwaysClamp);
    ImGui::SliderFloat("Texture noise", &style.texture_noise, 0.0f, 0.3f,
                       "%.2f", ImGuiSliderFlags_AlwaysClamp);
    ImGui::SliderFloat("Edge rims", &style.edge_strength, 0.0f, 0.6f, "%.2f",
                       ImGuiSliderFlags_AlwaysClamp);
}

void imgui_overlay::draw_particles(particle_settings& settings)
{
    ImGui::SeparatorText("Particles");
    ImGui::Checkbox("Enabled", &settings.enabled);
    ImGui::SameLine();
    ImGui::Checkbox("Collision", &settings.collision);
    ImGui::SameLine();
    ImGui::Checkbox("Sort alpha", &settings.sort);
    ImGui::Checkbox("Particle light", &settings.light_volume);
    ImGui::SliderFloat("Light scale", &settings.light_scale, 0.0f, 8.0f, "%.2f",
                       ImGuiSliderFlags_AlwaysClamp);
    ImGui::SliderFloat("Cell size", &settings.light_cell_size, 8.0f, 128.0f,
                       "%.0f units", ImGuiSliderFlags_AlwaysClamp);
    ImGui::SliderFloat("Cell depth", &settings.light_cell_depth, 8.0f, 256.0f,
                       "%.0f units", ImGuiSliderFlags_AlwaysClamp);
    ImGui::SliderFloat("Max light radius", &settings.max_light_radius, 8.0f,
                       512.0f, "%.0f units", ImGuiSliderFlags_AlwaysClamp);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip(
            "How far any particle's light reaches. Sets how many cells the "
            "resolve gathers: the light volume's main cost.");
}

void imgui_overlay::draw_smoke(smoke_settings&    settings,
                               const smoke_stats& stats)
{
    ImGui::SeparatorText("Volumetric smoke");
    ImGui::Checkbox("Enabled##smoke", &settings.enabled);
    ImGui::SameLine();
    ImGui::Checkbox("Pixel look", &settings.pixel_look);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip(
            "March at the art-pixel size and band the smoke with the Bayer "
            "dither: hand-dithered pixel smoke.");
    if (stats.active)
        ImGui::TextDisabled("%u obstacles  %u carves  %u passes  %.1f s left",
                            stats.obstacles, stats.carves, stats.compute_passes,
                            stats.seconds_left);
    else
        ImGui::TextDisabled("No smoke this frame");

    const auto slider_u32 = [](const char* label, uint32_t& value, int lo,
                               int hi) {
        int v = static_cast<int>(value);
        if (ImGui::SliderInt(label, &v, lo, hi, "%d",
                             ImGuiSliderFlags_AlwaysClamp))
            value = static_cast<uint32_t>(v);
    };
    constexpr ImGuiSliderFlags CLAMP = ImGuiSliderFlags_AlwaysClamp;

    if (ImGui::TreeNode("Simulation")) {
        ImGui::SliderFloat("Cell size", &settings.cell_size, 4.0f, 32.0f,
                           "%.0f units", CLAMP);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Changing it starts the smoke over.");
        slider_u32("Pressure iterations", settings.pressure_iterations, 1, 64);
        ImGui::SliderFloat("Vorticity", &settings.vorticity, 0.0f, 2.0f, "%.2f",
                           CLAMP);
        ImGui::SliderFloat("Lift (heat)", &settings.lift, 0.0f, 200.0f, "%.0f",
                           CLAMP);
        ImGui::SliderFloat("Weight (density)", &settings.weight, 0.0f, 50.0f,
                           "%.1f", CLAMP);
        ImGui::SliderFloat("Cooling", &settings.cooling, 0.0f, 4.0f, "%.2f",
                           CLAMP);
        ImGui::SliderFloat("Lane damping", &settings.lane_damping, 0.0f, 10.0f,
                           "%.2f", CLAMP);
        ImGui::TreePop();
    }
    if (ImGui::TreeNode("Medium")) {
        ImGui::SliderFloat("Extinction", &settings.extinction, 0.0f, 0.3f,
                           "%.3f", CLAMP);
        ImGui::SliderFloat("Density scale", &settings.density_scale, 0.0f, 4.0f,
                           "%.2f", CLAMP);
        ImGui::SliderFloat("Albedo (clean)", &settings.albedo_clean, 0.0f, 1.0f,
                           "%.2f", CLAMP);
        ImGui::SliderFloat("Albedo (soot)", &settings.albedo_soot, 0.0f, 1.0f,
                           "%.2f", CLAMP);
        ImGui::ColorEdit3("Scatter colour", &settings.scatter_color.x);
        ImGui::SliderFloat("Heat glow", &settings.glow, 0.0f, 20.0f, "%.2f",
                           CLAMP);
        ImGui::TreePop();
    }
    if (ImGui::TreeNode("Lighting")) {
        ImGui::SliderFloat("Forward g", &settings.g_forward, 0.0f, 0.95f,
                           "%.2f", CLAMP);
        ImGui::SliderFloat("Back g", &settings.g_back, -0.95f, 0.0f, "%.2f",
                           CLAMP);
        ImGui::SliderFloat("Back share", &settings.back_mix, 0.0f, 1.0f, "%.2f",
                           CLAMP);
        slider_u32("Octaves", settings.octaves, 1, 6);
        ImGui::SliderFloat("Powder", &settings.powder, 0.0f, 1.0f, "%.2f",
                           CLAMP);
        ImGui::SliderFloat("Ambient", &settings.ambient_strength, 0.0f, 4.0f,
                           "%.2f", CLAMP);
        ImGui::SliderFloat("Scene occlusion", &settings.scene_occlusion, 0.0f,
                           1.0f, "%.2f", CLAMP);
        slider_u32("Bounces", settings.bounces, 0, 12);
        slider_u32("Sun steps", settings.sun_steps, 4, 96);
        slider_u32("Light steps", settings.light_steps, 1, 24);
        ImGui::TreePop();
    }
    if (ImGui::TreeNode("Look and quality")) {
        ImGui::SliderFloat("Erosion", &settings.erosion, 0.0f, 1.0f, "%.2f",
                           CLAMP);
        ImGui::SliderFloat("Noise scale", &settings.noise_scale, 8.0f, 256.0f,
                           "%.0f units", CLAMP);
        ImGui::SliderFloat("Flow period", &settings.flow_period, 0.2f, 8.0f,
                           "%.1f s", CLAMP);
        ImGui::SliderFloat("Edge", &settings.edge, 0.0f, 0.9f, "%.2f", CLAMP);
        ImGui::SliderFloat("Carve softness", &settings.carve_softness, 0.0f,
                           32.0f, "%.1f", CLAMP);
        slider_u32("March divisor", settings.march_divisor, 1, 4);
        ImGui::SliderFloat("Step (cells)", &settings.step_scale, 0.25f, 2.0f,
                           "%.2f", CLAMP);
        ImGui::TreePop();
    }
}

void imgui_overlay::draw_shadows(shadow_settings&    settings,
                                 const shadow_stats& stats)
{
    ImGui::SeparatorText("Sun shadows");
    int cascades = static_cast<int>(settings.cascade_count);
    if (ImGui::SliderInt(
            "Cascades", &cascades, 0, static_cast<int>(MAX_SHADOW_CASCADES),
            cascades == 0 ? "off" : "%d", ImGuiSliderFlags_AlwaysClamp))
        settings.cascade_count = static_cast<uint32_t>(cascades);

    // Per cascade tile; the atlas is twice this on a side.
    static const uint32_t    RESOLUTIONS[]      = {512, 1024, 2048, 4096};
    static const char* const RESOLUTION_NAMES[] = {"512", "1024", "2048",
                                                   "4096"};
    int                      resolution         = 0;
    for (int i = 0; i < 4; ++i)
        if (RESOLUTIONS[i] == settings.resolution)
            resolution = i;
    if (ImGui::Combo("Resolution", &resolution, RESOLUTION_NAMES, 4))
        settings.resolution = RESOLUTIONS[resolution];

    ImGui::Checkbox("Soft edges (4 taps)", &settings.soft_filter);
    ImGui::SliderFloat("Split lambda", &settings.split_lambda, 0.0f, 1.0f,
                       "%.2f", ImGuiSliderFlags_AlwaysClamp);
    ImGui::DragFloat("Max distance", &settings.max_distance, 10.0f, 100.0f,
                     20000.0f, "%.0f", ImGuiSliderFlags_AlwaysClamp);
    ImGui::SliderFloat("Normal offset", &settings.normal_offset, 0.0f, 6.0f,
                       "%.2f texels", ImGuiSliderFlags_AlwaysClamp);
    ImGui::SliderFloat("Depth bias", &settings.depth_bias, 0.0f, 10.0f, "%.2f",
                       ImGuiSliderFlags_AlwaysClamp);
    ImGui::SliderFloat("Sprite offset", &settings.sprite_offset, 0.0f, 100.0f,
                       "%.0f", ImGuiSliderFlags_AlwaysClamp);

    if (stats.cascades.count == 0) {
        ImGui::TextDisabled("No shadow pass this frame");
        return;
    }
    for (uint32_t i = 0; i < stats.cascades.count; ++i) {
        const shadow_cascade& cascade = stats.cascades.cascades[i];
        ImGui::TextDisabled("#%u  depth %.0f-%.0f  %.2f u/texel  %u draws", i,
                            cascade.split_near, cascade.split_far,
                            cascade.texel_world_size, stats.draws[i]);
    }
}

void imgui_overlay::draw_camera(camera& cam)
{
    ImGui::SeparatorText("Camera");
    ImGui::Checkbox("Free camera captures input", &cam.fly_captures_input);
    ImGui::SliderFloat("Fly speed", &cam.fly_move_units_per_sec, 50.0f, 3000.0f,
                       "%.0f", ImGuiSliderFlags_AlwaysClamp);
    ImGui::SliderFloat("Shift multiplier", &cam.fly_fast_multiplier, 1.0f,
                       10.0f, "%.1fx", ImGuiSliderFlags_AlwaysClamp);
    ImGui::TextDisabled("F: toggle free camera");
    ImGui::TextDisabled("WASD/QE: fly, hold Shift: faster");
    if (!cam.fly_captures_input)
        ImGui::TextDisabled("Hold right mouse to look");
}

void imgui_overlay::draw_tonemap(tonemap_settings& settings,
                                 const assets&     asset_store)
{
    ImGui::SeparatorText("Tonemap");
    int op = static_cast<int>(settings.op);
    if (ImGui::Combo("Operator", &op, TONEMAP_OPERATOR_NAMES,
                     static_cast<int>(TONEMAP_OPERATOR_COUNT)))
        settings.op = static_cast<tonemap_operator>(op);

    if (settings.op == tonemap_operator::agx) {
        int look = static_cast<int>(settings.look);
        if (ImGui::Combo("Look", &look, AGX_LOOK_NAMES,
                         static_cast<int>(AGX_LOOK_COUNT)))
            settings.look = static_cast<agx_look>(look);
    }

    ImGui::SliderFloat("Exposure (EV)", &settings.exposure_ev, -4.0f, 4.0f,
                       "%.2f");

    ImGui::SeparatorText("Palette");
    const size_t palette_count = asset_store.palette_count();
    if (palette_count == 0) {
        ImGui::TextDisabled("No palettes in art/palettes");
    } else {
        ImGui::Checkbox("Snap to palette", &settings.palette_snap);
        if (!settings.palette.valid() ||
            settings.palette.index >= palette_count)
            settings.palette = palette_handle{0};

        if (ImGui::BeginCombo(
                "Palette",
                asset_store.palette_name(settings.palette).c_str())) {
            for (uint32_t i = 0; i < palette_count; ++i) {
                const palette_handle handle{i};
                if (ImGui::Selectable(asset_store.palette_name(handle).c_str(),
                                      handle == settings.palette))
                    settings.palette = handle;
            }
            ImGui::EndCombo();
        }
        ImGui::SliderFloat("Palette dither", &settings.palette_dither, 0.0f,
                           0.5f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
    }

    if (!settings.palette_snap)
        ImGui::SliderFloat("Banding dither", &settings.output_dither, 0.0f,
                           2.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
}

void imgui_overlay::prepare()
{
    ImGui::Render();
}

void imgui_overlay::render(vk_render_pass* render_pass)
{
    vk_command_buffer& cmd = *render_pass->cmd;
    ImGui_ImplVulkan_RenderDrawData(ImGui::GetDrawData(), cmd.cmd);
    // ImGui bound its own pipeline and descriptors.
    invalidate_bindings(cmd);
}

}  // namespace lumi
