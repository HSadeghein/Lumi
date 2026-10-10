#include "editor/prefab_browser.hpp"

#include <algorithm>
#include <cstdio>
#include <system_error>
#include <utility>

#include <imgui.h>
// ImGuizmo expects imgui.h to be included first.
#include <ImGuizmo.h>

#include "sim/component_fields.hpp"

namespace lumi {

namespace fs = std::filesystem;

namespace {

// Gap left between the player and a prefab spawned beside it, in world units.
constexpr float SPAWN_GAP = 24.0f;
// Size given to the box a new prefab starts as.
constexpr float3 NEW_PREFAB_SIZE{32.0f, 32.0f, 32.0f};

constexpr ImVec4 ERROR_COLOR{1.0f, 0.45f, 0.4f, 1.0f};
constexpr ImVec4 OK_COLOR{0.55f, 0.85f, 0.55f, 1.0f};
constexpr ImVec4 DIRTY_COLOR{1.0f, 0.8f, 0.35f, 1.0f};

// A new prefab: a solid box, so it shows up and can be stood on the moment it
// is spawned. Everything else is added from the inspector.
prefab make_starter_prefab()
{
    prefab p{};
    prefab_set<transform>(p).size = NEW_PREFAB_SIZE;
    prefab_set<previous_transform>(p);
    prefab_set<box_sprite>(p).material = surface_material::pixel_art;
    prefab_set<collider>(p).solid      = true;
    return p;
}

// Where Spawn puts a prefab's min corner: beside the player, standing on the
// same ground, so it lands somewhere visible and reachable. Without a player,
// centred on what the camera is looking at.
float3 spawn_position(const world& w, const camera& cam, const prefab& p)
{
    const float3 size =
        prefab_has<transform>(p) ? p.transform_value.size : float3{};
    for (const auto& [entity, t] :
         w.registry.view<const player_tag, const transform>().each()) {
        return {t.position.x + t.size.x + SPAWN_GAP, t.position.y,
                t.position.z + (t.size.z - size.z) * 0.5f};
    }
    return cam.target - size * 0.5f;
}

// A file or folder name the user typed: no separators, nothing that climbs out
// of the prefab root.
bool valid_name(const char* name)
{
    if (!name[0] || std::string_view(name) == "." ||
        std::string_view(name) == "..")
        return false;
    for (const char* c = name; *c; ++c)
        if (*c == '/' || *c == '\\' || *c == ':')
            return false;
    return true;
}

// Combo over loaded asset names plus "none", writing the picked handle index.
bool asset_combo(const char* label, uint32_t& index,
                 std::span<const std::string> names)
{
    const char* preview = index < names.size() ? names[index].c_str() : "none";
    bool        changed = false;
    if (ImGui::BeginCombo(label, preview)) {
        if (ImGui::Selectable("none", index == INVALID_INDEX)) {
            index   = INVALID_INDEX;
            changed = true;
        }
        for (size_t i = 0; i < names.size(); ++i) {
            if (names[i].empty())
                continue;
            if (ImGui::Selectable(names[i].c_str(), index == i)) {
                index   = static_cast<uint32_t>(i);
                changed = true;
            }
        }
        ImGui::EndCombo();
    }
    return changed;
}

bool enum_combo(const char* label, uint32_t& value, const char* const* names,
                uint32_t count)
{
    int current = static_cast<int>(value);
    if (!ImGui::Combo(label, &current, names, static_cast<int>(count)))
        return false;
    value = static_cast<uint32_t>(current);
    return true;
}

// One field's editing widget. Returns whether the user changed it.
bool draw_field(const field_info& field, std::byte* slot,
                const prefab_asset_names& names)
{
    std::byte* data   = slot + field.offset;
    auto*      floats = reinterpret_cast<float*>(data);
    auto*      u32    = reinterpret_cast<uint32_t*>(data);

    switch (field.type) {
        case field_type::f32:
            return ImGui::DragFloat(field.name, floats, 1.0f);
        case field_type::float2:
            return ImGui::DragFloat2(field.name, floats, 1.0f);
        case field_type::float3:
            return ImGui::DragFloat3(field.name, floats, 1.0f);
        case field_type::float4:
            return ImGui::DragFloat4(field.name, floats, 0.01f);
        case field_type::color3:
            return ImGui::ColorEdit3(field.name, floats);
        case field_type::color4:
            return ImGui::ColorEdit4(field.name, floats);
        case field_type::boolean:
            return ImGui::Checkbox(field.name, reinterpret_cast<bool*>(data));
        case field_type::u32:
            return ImGui::InputScalar(field.name, ImGuiDataType_U32, u32);
        case field_type::light_type:
            return enum_combo(field.name, *u32, LIGHT_TYPE_NAMES,
                              LIGHT_TYPE_COUNT);
        case field_type::surface_material:
            return enum_combo(field.name, *u32, SURFACE_MATERIAL_NAMES,
                              SURFACE_MATERIAL_COUNT);
        case field_type::texture:
            return asset_combo(field.name,
                               reinterpret_cast<texture_handle*>(data)->index,
                               names.textures);
        case field_type::mesh:
            return asset_combo(field.name,
                               reinterpret_cast<mesh_handle*>(data)->index,
                               names.meshes);
        case field_type::particle_effect:
            return asset_combo(
                field.name,
                reinterpret_cast<particle_effect_handle*>(data)->index,
                names.particle_effects);
        case field_type::force_field_type:
            return enum_combo(field.name, *u32, FORCE_FIELD_TYPE_NAMES,
                              FORCE_FIELD_TYPE_COUNT);
        case field_type::sprite_clip: {
            auto& clip    = *reinterpret_cast<sprite_clip*>(data);
            bool  changed = false;
            if (ImGui::TreeNode(field.name)) {
                changed |=
                    ImGui::InputScalar("row", ImGuiDataType_U32, &clip.row);
                changed |= ImGui::InputScalar("first column", ImGuiDataType_U32,
                                              &clip.first_column);
                changed |= ImGui::InputScalar("frames", ImGuiDataType_U32,
                                              &clip.frame_count);
                changed |=
                    ImGui::DragFloat("fps", &clip.fps, 0.1f, 0.0f, 120.0f);
                changed |= ImGui::Checkbox("loop", &clip.loop);
                ImGui::TreePop();
            }
            return changed;
        }
    }
    return false;
}

// The draft's components: a closable header with fields for each present one,
// and a combo to add the rest. Returns whether anything changed.
bool draw_components(prefab& p, const prefab_asset_names& names)
{
    bool changed = false;
    for (uint32_t i = 0; i < COMPONENT_COUNT; ++i) {
        const auto id = static_cast<component_id>(i);
        if (!(p.present & component_bit(id)))
            continue;
        const component_info& info = get_component_info(id);

        ImGui::PushID(static_cast<int>(i));
        bool                     keep  = true;
        const ImGuiTreeNodeFlags flags = info.fields.empty()
                                             ? ImGuiTreeNodeFlags_Leaf
                                             : ImGuiTreeNodeFlags_DefaultOpen;
        if (ImGui::CollapsingHeader(info.name, &keep, flags)) {
            std::byte* slot = prefab_slot_bytes(p, id);
            for (const field_info& field : info.fields)
                changed |= draw_field(field, slot, names);
        }
        if (!keep) {
            p.present &= ~component_bit(id);
            changed = true;
        }
        ImGui::PopID();
    }

    if (ImGui::BeginCombo("##add", "Add component...")) {
        for (uint32_t i = 0; i < COMPONENT_COUNT; ++i) {
            const auto id = static_cast<component_id>(i);
            if (p.present & component_bit(id))
                continue;
            if (ImGui::Selectable(get_component_info(id).name)) {
                p.present |= component_bit(id);
                changed = true;
            }
        }
        ImGui::EndCombo();
    }
    return changed;
}

// The translate gizmo on the placed entity. Moves the whole box, keeping
// previous_transform in step so interpolation does not smear the jump.
void draw_gizmo(const camera& cam, transform& t, previous_transform* previous)
{
    const ImVec2 display = ImGui::GetIO().DisplaySize;
    ImGuizmo::SetDrawlist(ImGui::GetBackgroundDrawList());
    ImGuizmo::SetRect(0.0f, 0.0f, display.x, display.y);
    ImGuizmo::SetOrthographic(!cam.free_mode);
    ImGuizmo::Enable(!camera_captures_input(cam));

    // Grabbed at the box's centre, where it is easiest to see.
    const float3 centre = t.position + t.size * 0.5f;
    float4x4     model  = float4x4::identity();
    model.m[12]         = centre.x;
    model.m[13]         = centre.y;
    model.m[14]         = centre.z;

    ImGuizmo::PushID("prefab_browser");
    if (ImGuizmo::Manipulate(cam.view.m, cam.projection.m, ImGuizmo::TRANSLATE,
                             ImGuizmo::WORLD, model.m)) {
        t.position += float3{model.m[12], model.m[13], model.m[14]} - centre;
        if (previous)
            previous->position = t.position;
    }
    ImGuizmo::PopID();
}

}  // namespace

prefab_browser::prefab_browser(fs::path root)
    : m_root(std::move(root)), m_folder(m_root)
{}

void prefab_browser::set_status(std::string message, bool is_error)
{
    m_status          = std::move(message);
    m_status_is_error = is_error;
}

void prefab_browser::rescan()
{
    m_entries.clear();
    m_scanned = true;

    // Depth first, folders before files, each group sorted by name.
    auto scan = [&](auto& self, const fs::path& folder,
                    uint32_t depth) -> void {
        std::error_code    ec;
        std::vector<entry> folders;
        std::vector<entry> files;
        for (const auto& item : fs::directory_iterator(folder, ec)) {
            const bool is_folder = item.is_directory(ec);
            if (!is_folder && item.path().extension() != PREFAB_EXTENSION)
                continue;
            entry e;
            e.path      = item.path();
            e.label     = is_folder ? e.path.filename().string() + "/"
                                    : e.path.stem().string();
            e.id        = fs::relative(e.path, m_root, ec).generic_string();
            e.depth     = depth;
            e.is_folder = is_folder;
            (is_folder ? folders : files).push_back(std::move(e));
        }
        auto by_label = [](const entry& a, const entry& b) {
            return a.label < b.label;
        };
        std::sort(folders.begin(), folders.end(), by_label);
        std::sort(files.begin(), files.end(), by_label);
        for (entry& f : folders) {
            const fs::path path = f.path;
            m_entries.push_back(std::move(f));
            self(self, path, depth + 1);
        }
        for (entry& f : files)
            m_entries.push_back(std::move(f));
    };
    scan(scan, m_root, 0);
}

void prefab_browser::open_file(const fs::path&           path,
                               const prefab_asset_names& names)
{
    std::string                 error;
    const std::optional<prefab> loaded = load_prefab_file(path, names, error);
    m_folder                           = path.parent_path();
    if (!loaded) {
        m_file.clear();
        set_status(error, true);
        return;
    }
    m_file  = path;
    m_draft = *loaded;
    m_dirty = false;
    set_status({}, false);
}

fs::path prefab_browser::draw_tree()
{
    fs::path clicked_file;
    ImGui::BeginChild("tree", ImVec2(0.0f, 180.0f), ImGuiChildFlags_Borders);
    if (m_entries.empty())
        ImGui::TextDisabled("No prefabs yet: create one below.");

    // How many folder nodes are open (pushed) above the current entry. An
    // entry deeper than that sits inside a closed folder and is skipped.
    uint32_t open_depth = 0;
    for (const entry& e : m_entries) {
        while (e.depth < open_depth) {
            ImGui::TreePop();
            --open_depth;
        }
        if (e.depth > open_depth)
            continue;

        ImGuiTreeNodeFlags flags =
            ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_SpanAvailWidth;
        if (e.is_folder) {
            if (e.path == m_folder)
                flags |= ImGuiTreeNodeFlags_Selected;
            const bool open =
                ImGui::TreeNodeEx(e.id.c_str(), flags, "%s", e.label.c_str());
            if (ImGui::IsItemClicked() && !ImGui::IsItemToggledOpen())
                m_folder = e.path;
            if (open)
                ++open_depth;
        } else {
            flags |=
                ImGuiTreeNodeFlags_Leaf | ImGuiTreeNodeFlags_NoTreePushOnOpen;
            if (e.path == m_file)
                flags |= ImGuiTreeNodeFlags_Selected;
            ImGui::TreeNodeEx(e.id.c_str(), flags, "%s", e.label.c_str());
            if (ImGui::IsItemClicked())
                clicked_file = e.path;
        }
    }
    while (open_depth > 0) {
        ImGui::TreePop();
        --open_depth;
    }
    ImGui::EndChild();
    return clicked_file;
}

void prefab_browser::draw_create_controls(const prefab_asset_names& names)
{
    std::error_code ec;
    const fs::path  folder_rel = fs::relative(m_folder, m_root, ec);
    ImGui::TextDisabled(
        "In: prefabs/%s",
        folder_rel == "." ? "" : folder_rel.generic_string().c_str());

    ImGui::SetNextItemWidth(-FLT_MIN);
    ImGui::InputTextWithHint("##name", "name", m_new_name, sizeof(m_new_name));

    // A new prefab is opened for editing, which would drop unsaved edits.
    ImGui::BeginDisabled(m_dirty);
    const bool create_prefab = ImGui::Button("New prefab");
    ImGui::EndDisabled();
    if (create_prefab) {
        const fs::path path = m_folder / (std::string(m_new_name) +
                                          std::string(PREFAB_EXTENSION));
        std::string    error;
        if (!valid_name(m_new_name)) {
            set_status("Type a name without slashes first.", true);
        } else if (fs::exists(path, ec)) {
            set_status(path.filename().string() + " already exists.", true);
        } else if (!save_prefab_file(path, make_starter_prefab(), names,
                                     error)) {
            set_status(error, true);
        } else {
            rescan();
            open_file(path, names);
            set_status("Created " + path.filename().string(), false);
            m_new_name[0] = '\0';
        }
    }
    ImGui::SameLine();
    if (ImGui::Button("New folder")) {
        const fs::path path = m_folder / m_new_name;
        if (!valid_name(m_new_name)) {
            set_status("Type a name without slashes first.", true);
        } else if (!fs::create_directories(path, ec)) {
            set_status(ec ? ec.message()
                          : path.filename().string() + " already exists.",
                       true);
        } else {
            rescan();
            m_folder = path;
            set_status("Created folder " + path.filename().string(), false);
            m_new_name[0] = '\0';
        }
    }
    ImGui::SameLine();
    if (ImGui::Button("Refresh"))
        rescan();
}

void prefab_browser::draw_selected(world& w, const camera& cam,
                                   const prefab_asset_names& names)
{
    std::error_code   ec;
    const std::string name =
        fs::relative(m_file, m_root, ec).replace_extension().generic_string();
    ImGui::SeparatorText(name.c_str());

    if (ImGui::Button("Spawn")) {
        // The library entry is refreshed from the draft on every spawn, so
        // what appears is what the inspector shows, saved or not.
        const prefab_handle handle = add_prefab(w.prefabs, name, m_draft);
        const entt::entity  e =
            spawn_prefab(w, handle, spawn_position(w, cam, m_draft));
        if (e != entt::null && w.registry.all_of<transform>(e))
            m_placed = e;
    }
    ImGui::SameLine();
    ImGui::BeginDisabled(!m_dirty);
    if (ImGui::Button("Save")) {
        std::string error;
        if (save_prefab_file(m_file, m_draft, names, error)) {
            add_prefab(w.prefabs, name, m_draft);
            m_dirty = false;
            set_status("Saved " + m_file.filename().string(), false);
        } else {
            set_status(error, true);
        }
    }
    ImGui::SameLine();
    if (ImGui::Button("Revert"))
        open_file(m_file, names);
    ImGui::EndDisabled();
    if (m_dirty) {
        ImGui::SameLine();
        ImGui::TextColored(DIRTY_COLOR, "unsaved");
    }

    if (draw_components(m_draft, names))
        m_dirty = true;

    if (m_placed != entt::null) {
        ImGui::SeparatorText("Placed");
        transform& t = w.registry.get<transform>(m_placed);
        ImGui::Text("entity #%u",
                    static_cast<unsigned>(entt::to_integral(m_placed)));
        float3 position = t.position;
        if (ImGui::DragFloat3("position", &position.x, 1.0f)) {
            t.position = position;
            if (auto* previous =
                    w.registry.try_get<previous_transform>(m_placed))
                previous->position = position;
        }
        if (ImGui::Button("Delete entity")) {
            w.registry.destroy(m_placed);
            m_placed = entt::null;
        }
        ImGui::SameLine();
        if (ImGui::Button("Done"))
            m_placed = entt::null;
    }
}

void prefab_browser::draw(world& w, const camera& cam, bool active)
{
    // The placed entity may have been destroyed since last frame, by this
    // editor or by gameplay.
    if (m_placed != entt::null &&
        !(w.registry.valid(m_placed) && w.registry.all_of<transform>(m_placed)))
        m_placed = entt::null;

    if (active && m_placed != entt::null)
        draw_gizmo(cam, w.registry.get<transform>(m_placed),
                   w.registry.try_get<previous_transform>(m_placed));
}

void prefab_browser::draw_panel(world& w, const camera& cam,
                                const prefab_asset_names& names)
{
    if (!m_scanned)
        rescan();

    const fs::path clicked = draw_tree();
    if (!clicked.empty() && clicked != m_file) {
        // Switching would throw the edits away without a word.
        if (m_dirty)
            set_status(
                "Save or Revert " + m_file.filename().string() + " first.",
                true);
        else
            open_file(clicked, names);
    }

    draw_create_controls(names);

    if (!m_status.empty())
        ImGui::TextColored(m_status_is_error ? ERROR_COLOR : OK_COLOR, "%s",
                           m_status.c_str());

    if (!m_file.empty())
        draw_selected(w, cam, names);
}

}  // namespace lumi
