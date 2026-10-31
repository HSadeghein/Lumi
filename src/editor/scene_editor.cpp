#include "editor/scene_editor.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <limits>
#include <system_error>
#include <utility>

#include <imgui.h>
// ImGuizmo expects imgui.h to be included first.
#include <ImGuizmo.h>

#include "core/grid_snap.hpp"
#include "editor/component_widgets.hpp"
#include "sim/components.hpp"
#include "sim/scene_io.hpp"

namespace lumi {

namespace fs = std::filesystem;

namespace {

constexpr float PI = 3.14159265f;

// Seconds a status message stays in the menu bar.
constexpr double STATUS_SECONDS = 5.0;
// Screen radius, in pixels, of the marker drawn on an entity with no box to
// click (an emitter, a force field) and of the area that picks it.
constexpr float MARKER_RADIUS = 6.0f;
// Size given to boxes made from the Create menu.
constexpr float3 NEW_BOX_SIZE{32.0f, 32.0f, 32.0f};
// How far a copy without a box of its own lands from its original.
constexpr float POINT_COPY_OFFSET = 32.0f;
// Free-camera distance when framing, per unit of the entity's largest side,
// plus a margin so small things are not framed too tightly.
constexpr float FRAME_DISTANCE_SCALE  = 2.0f;
constexpr float FRAME_DISTANCE_MARGIN = 160.0f;

constexpr ImU32  SELECTION_COLOR = IM_COL32(255, 210, 60, 255);
constexpr ImU32  GHOST_COLOR     = IM_COL32(90, 220, 255, 255);
constexpr ImU32  EMITTER_COLOR   = IM_COL32(255, 150, 60, 230);
constexpr ImU32  FIELD_COLOR     = IM_COL32(120, 200, 255, 230);
constexpr ImU32  POINT_COLOR     = IM_COL32(200, 200, 200, 230);
constexpr ImVec4 ERROR_COLOR{1.0f, 0.45f, 0.4f, 1.0f};
constexpr ImVec4 OK_COLOR{0.55f, 0.85f, 0.55f, 1.0f};
constexpr ImVec4 DIRTY_COLOR{1.0f, 0.8f, 0.35f, 1.0f};

// ---- Geometry ---------------------------------------------------------------

// World point under clip-space (x, y) at clip depth z, through the inverse
// view-projection (column-major, like every float4x4 here).
float3 unproject(const float4x4& inverse_view_projection, float x, float y,
                 float z)
{
    const float* m         = inverse_view_projection.m;
    const float  px        = m[0] * x + m[4] * y + m[8] * z + m[12];
    const float  py        = m[1] * x + m[5] * y + m[9] * z + m[13];
    const float  pz        = m[2] * x + m[6] * y + m[10] * z + m[14];
    const float  pw        = m[3] * x + m[7] * y + m[11] * z + m[15];
    const float  inverse_w = pw != 0.0f ? 1.0f / pw : 0.0f;
    return {px * inverse_w, py * inverse_w, pz * inverse_w};
}

// The world-space ray under a screen point (ImGui display pixels).
struct ray {
    float3 origin{};
    float3 direction{};
};

ray screen_ray(const camera& cam, const ImVec2& display, float x, float y)
{
    const float4x4 inverse = cam.view_projection.inverse();
    const float    ndc_x   = x / display.x * 2.0f - 1.0f;
    const float    ndc_y   = 1.0f - y / display.y * 2.0f;
    // Two points on the ray; any depth convention gives the same line.
    const float3 near_point = unproject(inverse, ndc_x, ndc_y, 0.0f);
    const float3 far_point  = unproject(inverse, ndc_x, ndc_y, 1.0f);
    return {near_point, (far_point - near_point).normalized()};
}

// Where world point `p` lands on screen. False for a point behind the camera.
bool project(const camera& cam, const ImVec2& display, const float3& p,
             ImVec2& out)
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

// A ray's hit on a box: how far along, and the axis (0..2) and side (+1 or
// -1) of the face it entered through.
struct box_hit {
    float distance = -1.0f;
    int   axis     = -1;
    float side     = 0.0f;
};

// Slab test. A ray starting inside the box hits it at 0 through no face.
box_hit ray_box(const ray& r, const float3& box_min, const float3& box_max)
{
    box_hit hit;
    float   near_t = 0.0f;
    float   far_t  = std::numeric_limits<float>::max();
    for (int axis = 0; axis < 3; ++axis) {
        const float o  = (&r.origin.x)[axis];
        const float d  = (&r.direction.x)[axis];
        const float lo = (&box_min.x)[axis];
        const float hi = (&box_max.x)[axis];
        if (d > -1e-8f && d < 1e-8f) {
            if (o < lo || o > hi)
                return {};
            continue;
        }
        float t0 = (lo - o) / d;
        float t1 = (hi - o) / d;
        if (t0 > t1)
            std::swap(t0, t1);
        if (t0 > near_t) {
            near_t   = t0;
            hit.axis = axis;
            // Travelling towards -axis, it enters through the + face.
            hit.side = d < 0.0f ? 1.0f : -1.0f;
        }
        far_t = std::min(far_t, t1);
        if (near_t > far_t)
            return {};
    }
    hit.distance = near_t;
    return hit;
}

bool has_box(const transform& t)
{
    return t.size.x > 0.0f && t.size.y > 0.0f && t.size.z > 0.0f;
}

// The nearest box hit by `r`, or entt::null.
entt::entity raycast(const world& w, const ray& r, box_hit& best)
{
    entt::entity found = entt::null;
    best               = {};
    best.distance      = std::numeric_limits<float>::max();
    for (const auto& [entity, t] : w.registry.view<const transform>().each()) {
        if (!has_box(t))
            continue;
        const box_hit hit = ray_box(r, t.position, t.position + t.size);
        if (hit.distance >= 0.0f && hit.distance < best.distance) {
            best  = hit;
            found = entity;
        }
    }
    return found;
}

// The colour of the marker drawn on a box-less entity, or 0 for none:
// lights have the light editor's icons already.
ImU32 marker_color(const world& w, entt::entity entity)
{
    if (w.registry.all_of<light>(entity))
        return 0;
    if (w.registry.all_of<particle_emitter>(entity))
        return EMITTER_COLOR;
    if (w.registry.all_of<particle_force_field>(entity))
        return FIELD_COLOR;
    return POINT_COLOR;
}

// Draws a marker on every box-less entity and returns the one under `mouse`.
entt::entity draw_markers(const world& w, const camera& cam,
                          const ImVec2& display, const ImVec2& mouse)
{
    ImDrawList*  list    = ImGui::GetBackgroundDrawList();
    entt::entity hovered = entt::null;
    float        nearest = MARKER_RADIUS * MARKER_RADIUS * 2.0f;
    for (const auto& [entity, t] : w.registry.view<const transform>().each()) {
        if (has_box(t))
            continue;
        const ImU32 color = marker_color(w, entity);
        ImVec2      screen;
        if (color == 0 ||
            !project(cam, display, t.position + t.size * 0.5f, screen))
            continue;
        const ImVec2 points[4] = {
            {screen.x, screen.y - MARKER_RADIUS},
            {screen.x + MARKER_RADIUS, screen.y},
            {screen.x, screen.y + MARKER_RADIUS},
            {screen.x - MARKER_RADIUS, screen.y},
        };
        list->AddConvexPolyFilled(points, 4, color);
        list->AddPolyline(points, 4, IM_COL32(0, 0, 0, 200), ImDrawFlags_Closed,
                          1.0f);
        const float dx = mouse.x - screen.x;
        const float dy = mouse.y - screen.y;
        if (dx * dx + dy * dy <= nearest) {
            nearest = dx * dx + dy * dy;
            hovered = entity;
        }
    }
    return hovered;
}

// Outline of a box, so it is clear what is selected or about to be placed.
void draw_box(const camera& cam, const ImVec2& display, const float3& position,
              const float3& size, ImU32 color)
{
    ImVec2 screen[8];
    for (int i = 0; i < 8; ++i) {
        const float3 p =
            position + float3{(i & 1) ? size.x : 0.0f, (i & 2) ? size.y : 0.0f,
                              (i & 4) ? size.z : 0.0f};
        if (!project(cam, display, p, screen[i]))
            return;
    }
    ImDrawList* list = ImGui::GetBackgroundDrawList();
    for (int i = 0; i < 8; ++i)
        for (int bit = 1; bit < 8; bit <<= 1)
            if (!(i & bit))
                list->AddLine(screen[i], screen[i | bit], color, 1.5f);
}

float column_length(const float* m, int column)
{
    const float* c = m + column * 4;
    return std::sqrt(c[0] * c[0] + c[1] * c[1] + c[2] * c[2]);
}

// The move or resize gizmo, grabbed at the box's centre. Keeps
// previous_transform in step, so interpolation does not smear the edit.
// Resizing keeps the centre where it is.
void draw_gizmo(const camera& cam, bool enabled, bool resize, float snap_step,
                transform& t, previous_transform* previous)
{
    const ImVec2 display = ImGui::GetIO().DisplaySize;
    ImGuizmo::SetDrawlist(ImGui::GetBackgroundDrawList());
    ImGuizmo::SetRect(0.0f, 0.0f, display.x, display.y);
    ImGuizmo::SetOrthographic(!cam.free_mode);
    ImGuizmo::Enable(enabled);

    const float3 centre = t.position + t.size * 0.5f;
    // A box-less entity has nothing to resize.
    resize         = resize && has_box(t);
    float4x4 model = float4x4::identity();
    if (resize) {
        model.m[0]  = t.size.x;
        model.m[5]  = t.size.y;
        model.m[10] = t.size.z;
    }
    model.m[12] = centre.x;
    model.m[13] = centre.y;
    model.m[14] = centre.z;

    ImGuizmo::PushID("scene_editor");
    const bool changed = ImGuizmo::Manipulate(
        cam.view.m, cam.projection.m,
        resize ? ImGuizmo::SCALE : ImGuizmo::TRANSLATE,
        resize ? ImGuizmo::LOCAL : ImGuizmo::WORLD, model.m);
    ImGuizmo::PopID();
    if (!changed)
        return;

    if (resize) {
        const float3 size{column_length(model.m, 0), column_length(model.m, 1),
                          column_length(model.m, 2)};
        if (snap_step > 0.0f) {
            const snapped_box box =
                snap_box_about_centre(centre, size, snap_step);
            t.position = box.position;
            t.size     = box.size;
        } else {
            t.size     = {std::max(size.x, 1.0f), std::max(size.y, 1.0f),
                          std::max(size.z, 1.0f)};
            t.position = centre - t.size * 0.5f;
        }
    } else {
        t.position += float3{model.m[12], model.m[13], model.m[14]} - centre;
        if (snap_step > 0.0f)
            t.position = snap_point(t.position, snap_step);
    }
    if (previous)
        previous->position = t.position;
}

// The live entity in the registry slot `entity` occupied, or null: an undo
// may hand an entity back with a newer version of its id.
entt::entity same_slot(const world& w, entt::entity entity)
{
    if (entity == entt::null)
        return entt::null;
    if (w.registry.valid(entity))
        return entity;
    for (const auto [live] : w.registry.storage<entt::entity>()->each())
        if (entt::to_entity(live) == entt::to_entity(entity))
            return live;
    return entt::null;
}

// Moves the free camera to look at `t` from where it is looking now.
void frame_entity(camera& cam, const transform& t)
{
    const float  yaw   = cam.fly_yaw_degrees * (PI / 180.0f);
    const float  pitch = cam.fly_pitch_degrees * (PI / 180.0f);
    const float3 forward{std::cos(pitch) * std::cos(yaw), std::sin(pitch),
                         std::cos(pitch) * std::sin(yaw)};
    const float  extent = std::max({t.size.x, t.size.y, t.size.z});
    const float  distance =
        extent * FRAME_DISTANCE_SCALE + FRAME_DISTANCE_MARGIN;
    cam.free_mode    = true;
    cam.fly_position = t.position + t.size * 0.5f - forward * distance;
}

// The entity the player is, or null.
entt::entity find_player(const world& w)
{
    for (const auto [entity] : w.registry.view<const player_tag>().each())
        return entity;
    return entt::null;
}

bool valid_file_name(const char* name)
{
    if (!name[0] || std::string_view(name) == "." ||
        std::string_view(name) == "..")
        return false;
    for (const char* c = name; *c; ++c)
        if (*c == '/' || *c == '\\' || *c == ':')
            return false;
    return true;
}

// A shortcut's key chord, pressed this frame, with exactly these modifiers.
bool pressed(ImGuiKeyChord chord)
{
    return ImGui::IsKeyChordPressed(chord);
}

}  // namespace

scene_editor::scene_editor(fs::path scene_dir, fs::path prefab_dir)
    : m_scene_dir(std::move(scene_dir)), m_prefab_dir(std::move(prefab_dir))
{}

void scene_editor::begin(const world& w, fs::path scene_path)
{
    m_scene_path = std::move(scene_path);
    m_history.reset(w);
}

void scene_editor::set_mode(const world& w, bool editing,
                            uint32_t play_generation)
{
    m_editing = editing;
    if (play_generation != m_play_generation) {
        m_play_generation = play_generation;
        m_history.rebase(w);
    }
}

void scene_editor::select(entt::entity entity)
{
    m_selected = entity;
}

bool scene_editor::windows_visible() const
{
    return m_editing ? m_show_in_edit : m_show_in_play;
}

bool scene_editor::consume_escape()
{
    if (m_ui_owns_escape)
        return true;
    if (m_editing && m_selected != entt::null) {
        m_selected = entt::null;
        return true;
    }
    return false;
}

bool scene_editor::request_quit()
{
    if (!m_history.modified())
        return true;
    ask_to_save(pending_action::quit);
    return false;
}

bool scene_editor::take_quit()
{
    return std::exchange(m_quit, false);
}

bool scene_editor::take_level_replaced()
{
    return std::exchange(m_level_replaced, false);
}

bool scene_editor::take_prefabs_changed()
{
    return std::exchange(m_prefabs_changed, false);
}

void scene_editor::set_status(std::string message, bool is_error)
{
    m_status          = std::move(message);
    m_status_time     = ImGui::GetTime();
    m_status_is_error = is_error;
}

// ---- Placing ----------------------------------------------------------------

float3 scene_editor::placement(const world& w, const camera& cam,
                               float screen_x, float screen_y,
                               const float3& size) const
{
    const ImVec2 display = ImGui::GetIO().DisplaySize;
    const ray    r       = screen_ray(cam, display, screen_x, screen_y);

    // Against the surface under the mouse: touching the face it entered
    // through, centred on the hit along the other two axes.
    box_hit    hit;
    const auto target = raycast(w, r, hit);
    float3     position{};
    int        face_axis = -1;
    if (target != entt::null && hit.axis >= 0) {
        const float3 point = r.origin + r.direction * hit.distance;
        position           = point - size * 0.5f;
        face_axis          = hit.axis;
        (&position.x)[face_axis] =
            hit.side > 0.0f ? (&point.x)[face_axis]
                            : (&point.x)[face_axis] - (&size.x)[face_axis];
    } else {
        // Nothing there: centred on the play plane, the depth the player
        // walks at (or z = 0 without a player).
        float              plane_z = 0.0f;
        const entt::entity player  = find_player(w);
        if (player != entt::null) {
            const auto& t = w.registry.get<transform>(player);
            plane_z       = t.position.z + t.size.z * 0.5f;
        }
        float3 point = cam.target;
        if (std::abs(r.direction.z) > 1e-4f) {
            const float along = (plane_z - r.origin.z) / r.direction.z;
            if (along > 0.0f)
                point = r.origin + r.direction * along;
        }
        position = point - size * 0.5f;
    }

    if (m_snap) {
        // Not along the face's axis, which would sink it into the surface or
        // lift it off.
        for (int axis = 0; axis < 3; ++axis)
            if (axis != face_axis)
                (&position.x)[axis] =
                    snap_value((&position.x)[axis], m_snap_step);
    }
    return position;
}

void scene_editor::place(world& w, const prefab& p, const float3& position,
                         const char* what)
{
    const entt::entity entity = spawn_prefab(w, p, position);
    m_selected                = entity;
    char message[128];
    std::snprintf(message, sizeof(message), "Placed %s", what);
    set_status(message);
}

// ---- Commands ---------------------------------------------------------------

void scene_editor::run(world& w, camera& cam, scene_command command)
{
    const bool has_selection =
        m_selected != entt::null && w.registry.valid(m_selected);
    const transform* t =
        has_selection ? w.registry.try_get<transform>(m_selected) : nullptr;

    switch (command) {
        case scene_command::none:
            return;
        case scene_command::frame:
            if (t)
                frame_entity(cam, *t);
            return;
        case scene_command::duplicate:
            if (has_selection) {
                const float3 at =
                    t ? t->position +
                            float3{has_box(*t) ? t->size.x : POINT_COPY_OFFSET,
                                   0.0f, 0.0f}
                      : float3{};
                place(w, capture_entity(w, m_selected), at, "a copy");
            }
            return;
        case scene_command::copy:
            if (has_selection) {
                m_clipboard          = capture_entity(w, m_selected);
                m_clipboard_position = t ? t->position : float3{};
                m_has_clipboard      = true;
                set_status("Copied");
            }
            return;
        case scene_command::paste: {
            if (!m_has_clipboard)
                return;
            // Under the mouse when it is over the scene, else beside where
            // the original was.
            const float3 size  = prefab_has<transform>(m_clipboard)
                                     ? m_clipboard.transform_value.size
                                     : float3{};
            const ImVec2 mouse = ImGui::GetIO().MousePos;
            const float3 at =
                !ImGui::IsWindowHovered(ImGuiHoveredFlags_AnyWindow) &&
                        ImGui::IsMousePosValid()
                    ? placement(w, cam, mouse.x, mouse.y, size)
                    : m_clipboard_position +
                          float3{std::max(size.x, POINT_COPY_OFFSET), 0.0f,
                                 0.0f};
            place(w, m_clipboard, at, "from the clipboard");
            return;
        }
        case scene_command::remove:
            if (has_selection) {
                w.registry.destroy(m_selected);
                m_selected = entt::null;
                set_status("Deleted (Ctrl+Z brings it back)");
            }
            return;
        case scene_command::deselect:
            m_selected = entt::null;
            return;
        case scene_command::undo:
        case scene_command::redo: {
            const bool undo = command == scene_command::undo;
            if (!(undo ? m_history.undo(w) : m_history.redo(w))) {
                set_status(undo ? "Nothing to undo" : "Nothing to redo");
                return;
            }
            m_selected = same_slot(w, m_selected);
            set_status(undo ? "Undone" : "Redone");
            return;
        }
    }
}

// ---- Scene files ------------------------------------------------------------

void scene_editor::rescan_scene_files()
{
    m_scene_files.clear();
    std::error_code ec;
    for (const auto& item : fs::directory_iterator(m_scene_dir, ec))
        if (item.path().extension() == SCENE_EXTENSION)
            m_scene_files.push_back(item.path());
    std::sort(m_scene_files.begin(), m_scene_files.end());
}

bool scene_editor::save_to(const world& w, const fs::path& path,
                           const prefab_asset_names& names)
{
    std::string error;
    if (!save_scene_file(path, capture_scene(w), names, error)) {
        set_status(error, true);
        return false;
    }
    m_scene_path = path;
    m_history.mark_saved();
    set_status("Saved " + path.filename().string());
    return true;
}

void scene_editor::save(world& w, const prefab_asset_names& names)
{
    if (m_scene_path.empty())
        m_open_save_as = true;
    else
        save_to(w, m_scene_path, names);
}

void scene_editor::open(world& w, const fs::path& path,
                        const prefab_asset_names& names)
{
    std::string                     error;
    const std::optional<scene_data> scene = load_scene_file(path, names, error);
    if (!scene) {
        set_status(error, true);
        return;
    }
    load_scene(w, *scene);
    m_scene_path     = path;
    m_selected       = entt::null;
    m_level_replaced = true;
    m_history.reset(w);
    set_status("Opened " + path.filename().string());
}

void scene_editor::new_scene(world& w)
{
    // Keeps the bounds, so the camera still frames the same stretch.
    scene_data empty;
    empty.bounds = w.bounds;
    load_scene(w, empty);
    m_scene_path.clear();
    m_selected       = entt::null;
    m_level_replaced = true;
    m_history.reset(w);
    set_status("New scene");
}

void scene_editor::ask_to_save(pending_action action)
{
    m_pending      = action;
    m_open_unsaved = true;
}

void scene_editor::finish_pending(world& w, const prefab_asset_names& names)
{
    const pending_action action =
        std::exchange(m_pending, pending_action::none);
    switch (action) {
        case pending_action::none:
            return;
        case pending_action::new_scene:
            new_scene(w);
            return;
        case pending_action::open_scene:
            open(w, m_pending_path, names);
            return;
        case pending_action::quit:
            m_quit = true;
            return;
    }
}

// ---- UI ---------------------------------------------------------------------

void scene_editor::draw_menu_bar(world& w, camera& cam,
                                 const prefab_asset_names& names,
                                 scene_command&            command)
{
    if (!ImGui::BeginMainMenuBar())
        return;

    if (ImGui::BeginMenu("File")) {
        ImGui::BeginDisabled(!m_editing);
        if (ImGui::MenuItem("New scene", "Ctrl+N")) {
            if (m_history.modified())
                ask_to_save(pending_action::new_scene);
            else
                new_scene(w);
        }
        if (ImGui::BeginMenu("Open")) {
            if (ImGui::IsWindowAppearing())
                rescan_scene_files();
            if (m_scene_files.empty())
                ImGui::TextDisabled("No scenes in %s yet",
                                    m_scene_dir.filename().string().c_str());
            for (const fs::path& file : m_scene_files) {
                if (!ImGui::MenuItem(file.stem().string().c_str(), nullptr,
                                     file == m_scene_path))
                    continue;
                if (m_history.modified()) {
                    m_pending_path = file;
                    ask_to_save(pending_action::open_scene);
                } else {
                    open(w, file, names);
                }
            }
            ImGui::EndMenu();
        }
        if (ImGui::MenuItem("Save", "Ctrl+S"))
            save(w, names);
        if (ImGui::MenuItem("Save as...", "Ctrl+Shift+S"))
            m_open_save_as = true;
        ImGui::EndDisabled();
        if (!m_editing)
            ImGui::TextDisabled("Stop (F5) to open or save");
        ImGui::Separator();
        if (ImGui::MenuItem("Quit", "Esc") && request_quit())
            m_quit = true;
        ImGui::EndMenu();
    }

    if (ImGui::BeginMenu("Edit")) {
        const bool selection = m_selected != entt::null;
        ImGui::BeginDisabled(!m_editing);
        if (ImGui::MenuItem("Undo", "Ctrl+Z", false, m_history.can_undo()))
            command = scene_command::undo;
        if (ImGui::MenuItem("Redo", "Ctrl+Y", false, m_history.can_redo()))
            command = scene_command::redo;
        ImGui::Separator();
        if (ImGui::MenuItem("Duplicate", "Ctrl+D", false, selection))
            command = scene_command::duplicate;
        if (ImGui::MenuItem("Copy", "Ctrl+C", false, selection))
            command = scene_command::copy;
        if (ImGui::MenuItem("Paste", "Ctrl+V", false, m_has_clipboard))
            command = scene_command::paste;
        if (ImGui::MenuItem("Delete", "Del", false, selection))
            command = scene_command::remove;
        if (ImGui::MenuItem("Deselect", "Esc", false, selection))
            command = scene_command::deselect;
        if (ImGui::MenuItem("Frame selected", "double-click", false, selection))
            command = scene_command::frame;
        ImGui::Separator();
        if (ImGui::MenuItem("Move tool", "T", m_tool == gizmo_tool::move))
            m_tool = gizmo_tool::move;
        if (ImGui::MenuItem("Resize tool", "R", m_tool == gizmo_tool::resize))
            m_tool = gizmo_tool::resize;
        ImGui::MenuItem("Snap to grid", "G", &m_snap);
        ImGui::SetNextItemWidth(120.0f);
        ImGui::DragFloat("Grid step", &m_snap_step, 0.5f, 1.0f, 256.0f, "%.0f",
                         ImGuiSliderFlags_AlwaysClamp);
        ImGui::EndDisabled();
        ImGui::EndMenu();
    }

    if (ImGui::BeginMenu("Create")) {
        ImGui::BeginDisabled(!m_editing);
        // At the middle of the view, against whatever is there.
        const ImVec2 display = ImGui::GetIO().DisplaySize;
        auto         at      = [&](const float3& size) {
            return placement(w, cam, display.x * 0.5f, display.y * 0.5f, size);
        };
        if (ImGui::MenuItem("Box")) {
            place(w,
                  make_box_prefab(NEW_BOX_SIZE, {1.0f, 1.0f, 1.0f, 1.0f},
                                  /*solid=*/true, surface_material::pixel_art),
                  at(NEW_BOX_SIZE), "a box");
        }
        if (ImGui::MenuItem("Point light"))
            place(w, make_light_prefab(light{}), at({}), "a light");
        if (ImGui::BeginMenu("Particle emitter")) {
            for (size_t i = 0; i < names.particle_effects.size(); ++i) {
                const std::string& effect = names.particle_effects[i];
                if (!effect.empty() && ImGui::MenuItem(effect.c_str()))
                    place(w,
                          make_particle_emitter_prefab(
                              particle_effect_handle{static_cast<uint32_t>(i)}),
                          at({}), effect.c_str());
            }
            ImGui::EndMenu();
        }
        if (ImGui::MenuItem("Force field")) {
            prefab p{};
            prefab_set<transform>(p).size = {};
            prefab_set<particle_force_field>(p);
            place(w, p, at({}), "a force field");
        }
        if (ImGui::MenuItem("Empty entity")) {
            prefab p{};
            prefab_set<transform>(p).size = {};
            place(w, p, at({}), "an empty entity");
        }
        ImGui::EndDisabled();
        ImGui::EndMenu();
    }

    if (ImGui::BeginMenu("View")) {
        bool& shown = m_editing ? m_show_in_edit : m_show_in_play;
        ImGui::MenuItem("Editor windows", "F3", &shown);
        ImGui::TextDisabled("Tools: F1   Profiler: F2");
        ImGui::Separator();
        ImGui::MenuItem("Keyboard shortcuts", nullptr, &m_show_help);
        ImGui::EndMenu();
    }

    // Right of the menus: which scene, whether it has unsaved edits, the
    // tool, and the last thing that happened.
    const std::string scene_name =
        m_scene_path.empty() ? "untitled" : m_scene_path.stem().string();
    ImGui::Separator();
    ImGui::TextColored(m_history.modified() ? DIRTY_COLOR : OK_COLOR, "%s%s",
                       scene_name.c_str(), m_history.modified() ? " *" : "");
    ImGui::TextDisabled("%s%s", m_tool == gizmo_tool::move ? "Move" : "Resize",
                        m_snap ? ", snap" : "");
    if (!m_status.empty() &&
        ImGui::GetTime() - m_status_time < STATUS_SECONDS) {
        ImGui::Separator();
        ImGui::TextColored(m_status_is_error ? ERROR_COLOR : OK_COLOR, "%s",
                           m_status.c_str());
    }
    ImGui::EndMainMenuBar();
}

scene_command scene_editor::read_shortcuts(world&                    w,
                                           const prefab_asset_names& names)
{
    const ImGuiIO& io = ImGui::GetIO();
    const bool     blocked =
        io.WantTextInput ||
        ImGui::IsPopupOpen(
            "", ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel);

    // Undo and redo repeat while held, so they read the chord's down state
    // every frame rather than its press; anything that blocks them restarts
    // the repeat.
    const bool ctrl_only  = io.KeyMods == ImGuiMod_Ctrl;
    const bool ctrl_shift = io.KeyMods == (ImGuiMod_Ctrl | ImGuiMod_Shift);
    const bool can_step   = m_editing && !blocked;
    const bool undo_fired = key_repeat_update(
        m_undo_repeat, can_step && ctrl_only && ImGui::IsKeyDown(ImGuiKey_Z),
        io.DeltaTime);
    const bool redo_fired = key_repeat_update(
        m_redo_repeat,
        can_step && ((ctrl_only && ImGui::IsKeyDown(ImGuiKey_Y)) ||
                     (ctrl_shift && ImGui::IsKeyDown(ImGuiKey_Z))),
        io.DeltaTime);

    if (blocked)
        return scene_command::none;

    if (ImGui::IsKeyPressed(ImGuiKey_F3, false)) {
        bool& shown = m_editing ? m_show_in_edit : m_show_in_play;
        shown       = !shown;
    }
    if (!m_editing) {
        if (pressed(ImGuiMod_Ctrl | ImGuiKey_S))
            set_status("Stop (F5) to save the scene", true);
        return scene_command::none;
    }

    if (pressed(ImGuiMod_Ctrl | ImGuiKey_S))
        save(w, names);
    if (pressed(ImGuiMod_Ctrl | ImGuiMod_Shift | ImGuiKey_S))
        m_open_save_as = true;
    if (pressed(ImGuiMod_Ctrl | ImGuiKey_N)) {
        if (m_history.modified())
            ask_to_save(pending_action::new_scene);
        else
            new_scene(w);
    }
    if (pressed(ImGuiKey_T))
        m_tool = gizmo_tool::move;
    if (pressed(ImGuiKey_R))
        m_tool = gizmo_tool::resize;
    if (pressed(ImGuiKey_G)) {
        m_snap = !m_snap;
        set_status(m_snap ? "Grid snap on" : "Grid snap off");
    }

    if (pressed(ImGuiKey_Delete))
        return scene_command::remove;
    if (pressed(ImGuiMod_Ctrl | ImGuiKey_D))
        return scene_command::duplicate;
    if (pressed(ImGuiMod_Ctrl | ImGuiKey_C))
        return scene_command::copy;
    if (pressed(ImGuiMod_Ctrl | ImGuiKey_V))
        return scene_command::paste;
    if (undo_fired)
        return scene_command::undo;
    if (redo_fired)
        return scene_command::redo;
    return scene_command::none;
}

void scene_editor::draw_viewport(world& w, const camera& cam,
                                 bool light_hovered)
{
    const ImGuiIO& io      = ImGui::GetIO();
    const ImVec2   display = io.DisplaySize;
    if (display.x <= 0.0f || display.y <= 0.0f)
        return;

    const bool usable = !camera_captures_input(cam);
    const bool over_scene =
        !ImGui::IsWindowHovered(
            ImGuiHoveredFlags_AnyWindow |
            ImGuiHoveredFlags_AllowWhenBlockedByActiveItem) &&
        ImGui::IsMousePosValid();

    const entt::entity marker_hovered =
        draw_markers(w, cam, display, io.MousePos);

    if (m_selected != entt::null) {
        if (auto* t = w.registry.try_get<transform>(m_selected)) {
            draw_box(cam, display, t->position, t->size, SELECTION_COLOR);
            // Ctrl while dragging inverts grid snapping.
            const bool snap = m_snap != io.KeyCtrl;
            draw_gizmo(cam, usable, m_tool == gizmo_tool::resize,
                       snap ? m_snap_step : 0.0f, *t,
                       w.registry.try_get<previous_transform>(m_selected));
        }
    }

    // A prefab dragged from the Prefabs window: an outline where it would
    // land, and on release over the scene, the prefab itself.
    if (const ImGuiPayload* payload = ImGui::GetDragDropPayload();
        payload && payload->IsDataType(PREFAB_PAYLOAD) && over_scene) {
        const char*         name   = static_cast<const char*>(payload->Data);
        const prefab_handle handle = find_prefab(w.prefabs, name);
        const prefab*       p      = get_prefab(w.prefabs, handle);
        if (p) {
            const float3 size =
                prefab_has<transform>(*p) ? p->transform_value.size : float3{};
            const float3 at =
                placement(w, cam, io.MousePos.x, io.MousePos.y, size);
            draw_box(cam, display, at, size, GHOST_COLOR);
            if (ImGui::IsMouseReleased(ImGuiMouseButton_Left)) {
                const entt::entity placed = spawn_prefab(w, handle, at);
                m_selected                = placed;
                set_status(std::string("Placed ") + name);
            }
        } else if (ImGui::IsMouseReleased(ImGuiMouseButton_Left)) {
            set_status(std::string(name) + " is not loaded: save it first",
                       true);
        }
    }

    // A click on the scene itself - not on a window, a light icon or the
    // gizmo - selects what is under it, or clears the selection. Checked
    // after the gizmo, so ImGuizmo already knows whether it is hovered.
    if (usable && !light_hovered &&
        ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !io.WantCaptureMouse &&
        !ImGuizmo::IsOver() && !ImGuizmo::IsUsing()) {
        if (marker_hovered != entt::null) {
            m_selected = marker_hovered;
        } else {
            box_hit hit;
            m_selected = raycast(
                w, screen_ray(cam, display, io.MousePos.x, io.MousePos.y), hit);
        }
    }
}

void scene_editor::draw_dialogs(world& w, const prefab_asset_names& names)
{
    if (std::exchange(m_open_save_as, false)) {
        const std::string current =
            m_scene_path.empty() ? "level" : m_scene_path.stem().string();
        std::snprintf(m_save_as_name, sizeof(m_save_as_name), "%s",
                      current.c_str());
        ImGui::OpenPopup("Save scene as");
    }
    if (std::exchange(m_open_unsaved, false))
        ImGui::OpenPopup("Unsaved changes");

    const ImVec2 centre = ImGui::GetMainViewport()->GetCenter();
    ImGui::SetNextWindowPos(centre, ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    if (ImGui::BeginPopupModal("Save scene as", nullptr,
                               ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::Text("Name, saved in %s:", m_scene_dir.string().c_str());
        if (ImGui::IsWindowAppearing())
            ImGui::SetKeyboardFocusHere();
        const bool enter =
            ImGui::InputText("##name", m_save_as_name, sizeof(m_save_as_name),
                             ImGuiInputTextFlags_EnterReturnsTrue |
                                 ImGuiInputTextFlags_AutoSelectAll);
        const fs::path  path = m_scene_dir / (std::string(m_save_as_name) +
                                              std::string(SCENE_EXTENSION));
        std::error_code ec;
        const bool      valid = valid_file_name(m_save_as_name);
        if (!valid)
            ImGui::TextColored(ERROR_COLOR, "A name without slashes");
        else if (fs::exists(path, ec) && path != m_scene_path)
            ImGui::TextColored(DIRTY_COLOR, "%s exists and will be replaced",
                               path.filename().string().c_str());
        ImGui::BeginDisabled(!valid);
        const bool save_pressed = ImGui::Button("Save") || (enter && valid);
        ImGui::EndDisabled();
        ImGui::SameLine();
        const bool cancel = ImGui::Button("Cancel");
        if (save_pressed && save_to(w, path, names)) {
            ImGui::CloseCurrentPopup();
            finish_pending(w, names);
        } else if (cancel) {
            ImGui::CloseCurrentPopup();
            m_pending = pending_action::none;
        }
        ImGui::EndPopup();
    }

    ImGui::SetNextWindowPos(centre, ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    if (ImGui::BeginPopupModal("Unsaved changes", nullptr,
                               ImGuiWindowFlags_AlwaysAutoResize)) {
        const std::string scene_name = m_scene_path.empty()
                                           ? "the level"
                                           : m_scene_path.filename().string();
        ImGui::Text("Save the changes to %s first?", scene_name.c_str());
        if (ImGui::Button("Save")) {
            ImGui::CloseCurrentPopup();
            if (m_scene_path.empty())
                m_open_save_as = true;  // finishes the action once saved
            else if (save_to(w, m_scene_path, names))
                finish_pending(w, names);
        }
        ImGui::SameLine();
        if (ImGui::Button("Don't save")) {
            ImGui::CloseCurrentPopup();
            finish_pending(w, names);
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancel")) {
            ImGui::CloseCurrentPopup();
            m_pending = pending_action::none;
        }
        ImGui::EndPopup();
    }

    if (m_show_help) {
        ImGui::SetNextWindowPos(centre, ImGuiCond_FirstUseEver,
                                ImVec2(0.5f, 0.5f));
        if (ImGui::Begin("Keyboard shortcuts", &m_show_help,
                         ImGuiWindowFlags_AlwaysAutoResize)) {
            static constexpr const char* SHORTCUTS[][2] = {
                {"F5 / Shift+F5", "Play or stop / reset to the start"},
                {"Space", "Pause while playing"},
                {"F1 / F2 / F3", "Tools / profiler / editor windows"},
                {"W A S D Q E", "Fly the camera (Shift: faster)"},
                {"Right mouse", "Look around"},
                {"F", "Free camera on or off"},
                {"Y", "Reload shaders"},
                {"Click", "Select (empty space: deselect)"},
                {"Double-click", "Frame, in the hierarchy"},
                {"T / R", "Move / resize tool"},
                {"G", "Grid snap (Ctrl while dragging: invert)"},
                {"Del", "Delete the selection"},
                {"Ctrl+D", "Duplicate"},
                {"Ctrl+C / Ctrl+V", "Copy / paste under the mouse"},
                {"Ctrl+Z / Ctrl+Y", "Undo / redo (hold to repeat)"},
                {"Ctrl+S / Ctrl+Shift+S", "Save scene / save as"},
                {"Ctrl+N", "New scene"},
                {"Esc", "Deselect, else quit"},
            };
            if (ImGui::BeginTable(
                    "##keys", 2,
                    ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingFixedFit)) {
                for (const auto& row : SHORTCUTS) {
                    ImGui::TableNextRow();
                    ImGui::TableNextColumn();
                    ImGui::TextColored(DIRTY_COLOR, "%s", row[0]);
                    ImGui::TableNextColumn();
                    ImGui::TextUnformatted(row[1]);
                }
                ImGui::EndTable();
            }
            ImGui::TextDisabled(
                "Drag prefabs from the Prefabs window into the scene;\n"
                "drag an entity from the Hierarchy onto it to make one.");
        }
        ImGui::End();
    }
}

void scene_editor::draw(world& w, camera& cam, const prefab_asset_names& names,
                        bool light_hovered)
{
    const ImGuiIO& io = ImGui::GetIO();
    m_ui_owns_escape =
        io.WantTextInput || ImGui::GetDragDropPayload() ||
        ImGui::IsPopupOpen(
            "", ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel);

    // Gameplay, an undo or a deleted entity may have taken the selection.
    if (m_selected != entt::null && !w.registry.valid(m_selected))
        m_selected = entt::null;

    scene_command command = read_shortcuts(w, names);
    if (windows_visible())
        draw_menu_bar(w, cam, names, command);
    // In Play the selection is kept, for the inspector, but not drawn.
    if (m_editing)
        draw_viewport(w, cam, light_hovered);

    if (windows_visible()) {
        m_dropped_prefab.clear();
        const scene_command picked =
            m_hierarchy.draw(w, m_selected, names, m_dropped_prefab);
        if (picked != scene_command::none)
            command = picked;
        const scene_command asked = m_inspector.draw(
            w, m_selected, names, m_prefab_dir, m_prefabs_changed);
        if (asked != scene_command::none)
            command = asked;

        if (!m_dropped_prefab.empty() && m_editing) {
            const prefab_handle handle =
                find_prefab(w.prefabs, m_dropped_prefab);
            if (const prefab* p = get_prefab(w.prefabs, handle)) {
                const float3 size = prefab_has<transform>(*p)
                                        ? p->transform_value.size
                                        : float3{};
                const float3 at   = placement(w, cam, io.DisplaySize.x * 0.5f,
                                              io.DisplaySize.y * 0.5f, size);
                m_selected        = spawn_prefab(w, handle, at);
                set_status("Placed " + m_dropped_prefab);
            }
        }
    }

    draw_dialogs(w, names);

    // Commands that change the level only run in Edit mode; framing and
    // selecting work while playing too.
    if (m_editing || command == scene_command::frame ||
        command == scene_command::deselect || command == scene_command::copy)
        run(w, cam, command);

    // Everything above may have edited the world; so may any other panel
    // this frame. Recorded once nothing is held mid-drag. IsUsingAny, not
    // IsUsing: the latter only answers for the gizmo ID on ImGuizmo's stack,
    // which is popped by now, so every frame of a drag became its own step.
    if (m_editing)
        m_history.track(w,
                        !ImGui::IsAnyItemActive() && !ImGuizmo::IsUsingAny());
}

}  // namespace lumi
