#include "editor/play_mode.hpp"

#include <cmath>

#include <imgui.h>

namespace lumi {

namespace {

constexpr float RADIANS_TO_DEGREES = 180.0f / 3.14159265f;

// Points the free camera along the game camera's view, so Stop lands the
// editor where the player was looking instead of wherever it was left.
void free_camera_from_game_view(camera& cam)
{
    const float3 forward = (cam.target - cam.eye).normalized();
    cam.fly_position     = cam.eye;
    cam.fly_yaw_degrees = std::atan2(forward.z, forward.x) * RADIANS_TO_DEGREES;
    cam.fly_pitch_degrees = std::asin(forward.y) * RADIANS_TO_DEGREES;
}

// A button tinted `color`, drawn greyed out and inert when !enabled.
bool tinted_button(const char* label, const ImVec4& color, bool enabled = true)
{
    ImGui::BeginDisabled(!enabled);
    ImGui::PushStyleColor(ImGuiCol_Button, color);
    const bool pressed = ImGui::Button(label);
    ImGui::PopStyleColor();
    ImGui::EndDisabled();
    return pressed;
}

}  // namespace

void play_mode::begin(world& w, camera& cam)
{
    cam.free_mode          = editing();
    cam.fly_captures_input = false;
    // Starting straight in Play still needs a start point to Reset to.
    if (m_playing) {
        capture_world(w, m_snapshot);
        m_has_start = true;
    }
}

void play_mode::play(world& w, camera& cam)
{
    // The first Play of a run marks where Reset goes back to; later ones
    // resume from wherever Stop left the world.
    if (!m_has_start) {
        capture_world(w, m_snapshot);
        m_has_start = true;
    }
    m_playing = true;
    m_paused  = false;
    ++m_generation;
    // The game camera follows the player. Mouse stays free for the UI.
    cam.free_mode = false;
}

void play_mode::stop(camera& cam)
{
    m_playing = false;
    m_paused  = false;
    ++m_generation;
    // Leaving the game camera behind: start the editor where it was looking.
    // A camera already in free-fly (F during play) keeps its own position.
    if (!cam.free_mode)
        free_camera_from_game_view(cam);
    cam.free_mode          = true;
    cam.fly_captures_input = false;
}

void play_mode::reset(world& w)
{
    restore_world(w, m_snapshot);
    ++m_generation;
    // In Edit the run is over: edits made from here on belong to the next
    // start point. While playing, the run restarts from the same start.
    if (!m_playing)
        m_has_start = false;
}

void play_mode::toggle_pause()
{
    if (m_playing)
        m_paused = !m_paused;
}

void play_mode::draw_toolbar(world& w, camera& cam)
{
    const ImGuiIO& io   = ImGui::GetIO();
    const bool     keys = !io.WantTextInput;

    const bool f5            = keys && ImGui::IsKeyPressed(ImGuiKey_F5, false);
    bool       play_pressed  = f5 && !io.KeyShift;
    bool       reset_pressed = f5 && io.KeyShift;

    // Under the editor's menu bar when it is shown (the work area starts
    // below it).
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(
        ImVec2(viewport->WorkPos.x + viewport->WorkSize.x * 0.5f,
               viewport->WorkPos.y + 8.0f),
        ImGuiCond_Always, ImVec2(0.5f, 0.0f));
    constexpr ImGuiWindowFlags FLAGS =
        ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize |
        ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
        ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav;
    if (ImGui::Begin("##play_toolbar", nullptr, FLAGS)) {
        // Green to start, red to stop, like the editor this is modelled on.
        const ImVec4 play_color = m_playing ? ImVec4(0.75f, 0.2f, 0.2f, 1.0f)
                                            : ImVec4(0.2f, 0.6f, 0.25f, 1.0f);
        if (tinted_button(m_playing ? "Stop (F5)" : "Play (F5)", play_color))
            play_pressed = true;
        ImGui::SameLine();
        if (tinted_button("Reset (Shift+F5)", ImVec4(0.3f, 0.35f, 0.5f, 1.0f),
                          m_has_start))
            reset_pressed = true;
        if (m_playing) {
            ImGui::SameLine();
            if (tinted_button(m_paused ? "Resume (Space)" : "Pause (Space)",
                              ImVec4(0.55f, 0.45f, 0.15f, 1.0f)))
                toggle_pause();
        }
        ImGui::SameLine();
        // Stopped: halted mid-run, so Play resumes and Reset has a start.
        const char* status = m_playing     ? (m_paused ? "Paused" : "Playing")
                             : m_has_start ? "Stopped (edit mode)"
                                           : "Edit mode";
        ImGui::TextUnformatted(status);
    }
    ImGui::End();

    if (reset_pressed && m_has_start)
        reset(w);
    else if (play_pressed) {
        if (m_playing)
            stop(cam);
        else
            play(w, cam);
    }
}

}  // namespace lumi
