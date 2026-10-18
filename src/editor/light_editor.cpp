#include "editor/light_editor.hpp"

#include <cmath>
#include <cstdio>

#include <imgui.h>
// ImGuizmo expects imgui.h to be included first.
#include <ImGuizmo.h>

#include "sim/extract_render_list.hpp"

namespace lumi {

namespace {

// Screen-space radius of the icon drawn over each light, in pixels; also how
// close a click has to land to select it.
constexpr float LIGHT_ICON_RADIUS = 8.0f;
// Segments in the circle that outlines the selected light's range.
constexpr int RANGE_RING_SEGMENTS = 64;
// How far in front of the camera's target "Add" places a new light, towards
// the camera, so it lands in front of the play plane rather than inside it.
constexpr float NEW_LIGHT_DISTANCE = 60.0f;

constexpr ImU32 ICON_OUTLINE_COLOR  = IM_COL32(255, 255, 255, 200);
constexpr ImU32 ICON_SELECTED_COLOR = IM_COL32(255, 210, 60, 255);
constexpr ImU32 RANGE_RING_COLOR    = IM_COL32(255, 210, 60, 110);

// Where world point `p` lands on screen, in ImGui display coordinates.
// Returns false for a point behind the camera, which has no such place.
bool project_to_screen(const camera& cam, const ImVec2& display,
                       const float3& p, ImVec2& out)
{
    const float* m = cam.view_projection.m;
    const float  x = m[0] * p.x + m[4] * p.y + m[8] * p.z + m[12];
    const float  y = m[1] * p.x + m[5] * p.y + m[9] * p.z + m[13];
    const float  w = m[3] * p.x + m[7] * p.y + m[11] * p.z + m[15];
    if (w <= 1e-5f)
        return false;

    // Clip space is y-up; the screen runs down.
    out = ImVec2((x / w * 0.5f + 0.5f) * display.x,
                 (0.5f - y / w * 0.5f) * display.y);
    return true;
}

ImU32 light_icon_color(const light& l)
{
    return ImGui::ColorConvertFloat4ToU32(
        ImVec4(l.color.x, l.color.y, l.color.z, 1.0f));
}

// The light's range as a circle facing the camera. A point light reaches a
// sphere; this is that sphere's outline as the camera sees it.
void draw_range_ring(ImDrawList* draw_list, const camera& cam,
                     const ImVec2& display, const float3& centre, float range)
{
    // The view matrix's first two rows are the camera's right and up axes.
    const float* view = cam.view.m;
    const float3 right{view[0], view[4], view[8]};
    const float3 up{view[1], view[5], view[9]};

    ImVec2 points[RANGE_RING_SEGMENTS];
    for (int i = 0; i < RANGE_RING_SEGMENTS; ++i) {
        const float  angle = 6.2831853f * static_cast<float>(i) /
                             static_cast<float>(RANGE_RING_SEGMENTS);
        const float3 point = centre + right * (std::cos(angle) * range) +
                             up * (std::sin(angle) * range);
        if (!project_to_screen(cam, display, point, points[i]))
            return;
    }
    draw_list->AddPolyline(points, RANGE_RING_SEGMENTS, RANGE_RING_COLOR,
                           ImDrawFlags_Closed, 1.5f);
}

// Draws an icon over every light, and returns the one under `mouse`, if any.
entt::entity draw_light_icons(entt::entity selected_light, const world& w,
                              const camera& cam, const ImVec2& mouse)
{
    ImDrawList*  draw_list = ImGui::GetBackgroundDrawList();
    const ImVec2 display   = ImGui::GetIO().DisplaySize;
    entt::entity hovered   = entt::null;
    float        nearest   = LIGHT_ICON_RADIUS * LIGHT_ICON_RADIUS;

    // A view on a const registry is invalid while no light has ever existed;
    // see extract_render_list.
    const auto lights = w.registry.view<const transform, const light>();
    if (!lights)
        return hovered;

    for (const auto& [entity, t, l] : lights.each()) {
        const float3 position = light_world_position(t, l);
        ImVec2       screen;
        if (!project_to_screen(cam, display, position, screen))
            continue;

        const bool selected = entity == selected_light;
        if (selected)
            draw_range_ring(draw_list, cam, display, position, l.range);

        draw_list->AddCircleFilled(screen, LIGHT_ICON_RADIUS,
                                   light_icon_color(l));
        draw_list->AddCircle(
            screen, LIGHT_ICON_RADIUS + 1.0f,
            selected ? ICON_SELECTED_COLOR : ICON_OUTLINE_COLOR, 0,
            selected ? 3.0f : 1.5f);

        const float dx       = mouse.x - screen.x;
        const float dy       = mouse.y - screen.y;
        const float distance = dx * dx + dy * dy;
        if (distance <= nearest) {
            nearest = distance;
            hovered = entity;
        }
    }
    return hovered;
}

// The translate gizmo on the selected light. Moves the light by moving its
// offset, which works the same whether the light stands alone or rides on
// another entity.
void draw_gizmo(const camera& cam, const transform& t, light& l)
{
    const ImVec2 display = ImGui::GetIO().DisplaySize;
    ImGuizmo::SetDrawlist(ImGui::GetBackgroundDrawList());
    ImGuizmo::SetRect(0.0f, 0.0f, display.x, display.y);
    ImGuizmo::SetOrthographic(!cam.free_mode);
    // A capturing free camera owns the mouse, so the gizmo cannot be dragged
    // there; it is still drawn, greyed out, to show which light is selected.
    ImGuizmo::Enable(!camera_captures_input(cam));

    const float3 position = light_world_position(t, l);

    // ImGuizmo reads column-major matrices with the translation in 12..14,
    // which is float4x4's own layout.
    float4x4 model = float4x4::identity();
    model.m[12]    = position.x;
    model.m[13]    = position.y;
    model.m[14]    = position.z;

    if (ImGuizmo::Manipulate(cam.view.m, cam.projection.m, ImGuizmo::TRANSLATE,
                             ImGuizmo::WORLD, model.m)) {
        l.offset += float3{model.m[12], model.m[13], model.m[14]} - position;
    }
}

// The inspector for the selected light. Returns false once the light has been
// deleted.
bool draw_light_settings(world& w, entt::entity entity, transform& t, light& l)
{
    int type = static_cast<int>(l.type);
    if (ImGui::Combo("Type", &type, LIGHT_TYPE_NAMES,
                     static_cast<int>(LIGHT_TYPE_COUNT)))
        l.type = static_cast<light_type>(type);

    ImGui::ColorEdit3("Colour", &l.color.x);
    ImGui::DragFloat("Intensity", &l.intensity, 0.01f, 0.0f, 100.0f, "%.2f",
                     ImGuiSliderFlags_AlwaysClamp);
    ImGui::DragFloat("Range", &l.range, 1.0f, 1.0f, 10000.0f, "%.0f",
                     ImGuiSliderFlags_AlwaysClamp);

    // Shown and edited as a world position, stored as the offset from the
    // entity: the same thing the gizmo does.
    const float3 position = light_world_position(t, l);
    float3       edited   = position;
    if (ImGui::DragFloat3("Position", &edited.x, 1.0f))
        l.offset += edited - position;

    if (ImGui::Button("Delete light")) {
        remove_light(w, entity);
        return false;
    }
    return true;
}

}  // namespace

void light_editor::draw_panel(world& w, const camera& cam)
{
    entt::entity& selected = m_selected;

    world_environment& env = w.environment;

    ImGui::SeparatorText("Sun");
    ImGui::ColorEdit3("Sun colour", &env.sun.color.x);
    ImGui::DragFloat("Sun intensity", &env.sun.intensity, 0.01f, 0.0f, 20.0f,
                     "%.2f", ImGuiSliderFlags_AlwaysClamp);
    ImGui::SliderFloat("Azimuth", &env.sun.azimuth_degrees, -180.0f, 180.0f,
                       "%.0f deg", ImGuiSliderFlags_AlwaysClamp);
    ImGui::SliderFloat("Elevation", &env.sun.elevation_degrees, 1.0f, 90.0f,
                       "%.0f deg", ImGuiSliderFlags_AlwaysClamp);
    ImGui::Checkbox("Casts shadows", &env.sun.cast_shadows);

    ImGui::SeparatorText("Sky");
    ImGui::ColorEdit3("Zenith", &env.sky.zenith.x);
    ImGui::ColorEdit3("Horizon", &env.sky.horizon.x);
    ImGui::ColorEdit3("Below horizon", &env.sky.ground.x);

    ImGui::SeparatorText("Ambient");
    ImGui::ColorEdit3("Sky", &env.ambient.sky.x);
    ImGui::ColorEdit3("Ground", &env.ambient.ground.x);

    ImGui::SeparatorText("Lights");
    if (ImGui::Button("Add point light")) {
        const float3 towards_camera = (cam.eye - cam.target).normalized();
        selected                    = spawn_light(
            w, cam.target + towards_camera * NEW_LIGHT_DISTANCE, light{});
    }

    for (const auto& [entity, l] : w.registry.view<const light>().each()) {
        char label[64];
        std::snprintf(label, sizeof(label), "%s light #%u",
                      LIGHT_TYPE_NAMES[static_cast<uint32_t>(l.type)],
                      static_cast<unsigned>(entt::to_integral(entity)));
        if (ImGui::Selectable(label, entity == selected))
            selected = entity;
    }

    if (selected != entt::null) {
        ImGui::SeparatorText("Selected light");
        auto& t = w.registry.get<transform>(selected);
        auto& l = w.registry.get<light>(selected);
        if (!draw_light_settings(w, selected, t, l))
            selected = entt::null;
    }
}

void light_editor::select(const world& w, entt::entity entity)
{
    const bool is_light = entity != entt::null && w.registry.valid(entity) &&
                          w.registry.all_of<transform, light>(entity);
    m_selected          = is_light ? entity : entt::null;
}

void light_editor::draw(world& w, const camera& cam, bool allow_pick,
                        bool active, entt::entity scene_selected)
{
    ImGuizmo::BeginFrame();
    m_clicked = entt::null;

    // The selection may have been destroyed since last frame, by this editor
    // or by gameplay; a light without a transform has nowhere to be.
    if (m_selected != entt::null &&
        !(w.registry.valid(m_selected) &&
          w.registry.all_of<transform, light>(m_selected)))
        m_selected = entt::null;

    // Inactive (playing with the tools window closed) leaves the scene clean:
    // no icons, no gizmo, no picking.
    if (!active) {
        m_hovering = false;
        return;
    }

    const ImGuiIO&     io = ImGui::GetIO();
    const entt::entity hovered =
        draw_light_icons(m_selected, w, cam, io.MousePos);
    m_hovering = hovered != entt::null && !io.WantCaptureMouse;

    if (m_selected != entt::null && m_selected != scene_selected)
        draw_gizmo(cam, w.registry.get<transform>(m_selected),
                   w.registry.get<light>(m_selected));

    // A click on the scene itself - not on a window, not on the gizmo -
    // selects the light under it, or clears the selection over empty space.
    // Checked after the gizmo so ImGuizmo already knows what it is hovering.
    if ((!cam.free_mode || allow_pick) && !camera_captures_input(cam) &&
        ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !io.WantCaptureMouse &&
        !ImGuizmo::IsOver() && !ImGuizmo::IsUsing()) {
        m_selected = hovered;
        m_clicked  = hovered;
    }
}

}  // namespace lumi
