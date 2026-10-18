#include "editor/entity_inspector.hpp"

#include <string_view>
#include <system_error>
#include <utility>

#include <imgui.h>

#include "editor/component_widgets.hpp"

namespace lumi {

namespace fs = std::filesystem;

namespace {

// The inspector's default place: the right edge, this wide and this fraction
// of the screen's height tall.
constexpr float WINDOW_WIDTH  = 340.0f;
constexpr float WINDOW_HEIGHT = 0.8f;

constexpr ImVec4 ERROR_COLOR{1.0f, 0.45f, 0.4f, 1.0f};
constexpr ImVec4 OK_COLOR{0.55f, 0.85f, 0.55f, 1.0f};

// A prefab name the user typed, which may name folders ("props/crate") but
// must stay inside the prefab root.
bool valid_prefab_name(std::string_view name)
{
    if (name.empty() || name.front() == '/' || name.back() == '/')
        return false;
    if (name.find("..") != std::string_view::npos)
        return false;
    for (const char c : name)
        if (c == '\\' || c == ':')
            return false;
    return true;
}

fs::path prefab_file(const fs::path& root, std::string_view name)
{
    return root / (std::string(name) + std::string(PREFAB_EXTENSION));
}

// The entity's components as a prefab to save: without the link, which says
// where an entity came from rather than what it is.
prefab prefab_of_entity(const world& w, entt::entity entity)
{
    prefab p = capture_entity(w, entity);
    prefab_clear<prefab_link>(p);
    return p;
}

void tooltip(const char* text)
{
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort))
        ImGui::SetTooltip("%s", text);
}

}  // namespace

void entity_inspector::set_status(std::string message, bool is_error)
{
    m_status          = std::move(message);
    m_status_is_error = is_error;
}

void entity_inspector::draw_prefab_controls(world& w, entt::entity selected,
                                            const prefab_asset_names& names,
                                            const fs::path& prefab_root,
                                            bool&           prefabs_changed)
{
    const auto*         link   = w.registry.try_get<prefab_link>(selected);
    const prefab_handle handle = link ? link->prefab : prefab_handle{};
    const prefab*       source = get_prefab(w.prefabs, handle);

    if (source && handle.index < names.prefabs.size()) {
        const std::string& name = names.prefabs[handle.index];
        ImGui::Text("Prefab: %s", name.c_str());

        if (ImGui::Button("Revert to prefab")) {
            // The prefab's components, where the entity stands now.
            prefab p = *source;
            if (const auto* t = w.registry.try_get<transform>(selected)) {
                p.transform_value.position          = t->position;
                p.previous_transform_value.position = t->position;
            }
            prefab_set<prefab_link>(p).prefab = handle;
            apply_prefab(w, selected, p);
            set_status("Reverted to " + name, false);
        }
        tooltip("Every component back to the prefab's, keeping the position.");
        ImGui::SameLine();
        if (ImGui::Button("Apply to prefab")) {
            const prefab   p    = prefab_of_entity(w, selected);
            const fs::path path = prefab_file(prefab_root, name);
            std::string    error;
            if (save_prefab_file(path, p, names, error)) {
                add_prefab(w.prefabs, name, p);
                prefabs_changed = true;
                set_status("Wrote " + name + PREFAB_EXTENSION.data(), false);
            } else {
                set_status(error, true);
            }
        }
        tooltip(
            "Writes this entity's components into the prefab's file. Entities "
            "already placed keep their own values.");
    } else {
        ImGui::TextDisabled("Not from a prefab");
    }

    ImGui::SetNextItemWidth(-ImGui::CalcTextSize("Save as prefab").x -
                            ImGui::GetStyle().FramePadding.x * 2.0f -
                            ImGui::GetStyle().ItemSpacing.x);
    const bool enter = ImGui::InputTextWithHint(
        "##new_prefab", "folder/name", m_new_prefab, sizeof(m_new_prefab),
        ImGuiInputTextFlags_EnterReturnsTrue);
    ImGui::SameLine();
    if (ImGui::Button("Save as prefab") || enter) {
        const std::string_view name = m_new_prefab;
        const fs::path         path = prefab_file(prefab_root, name);
        std::error_code        ec;
        std::string            error;
        if (!valid_prefab_name(name)) {
            set_status("Type a name like crate or props/crate first.", true);
        } else if (fs::exists(path, ec)) {
            set_status(std::string(name) +
                           " exists: link to it and use Apply instead.",
                       true);
        } else if (const prefab p = prefab_of_entity(w, selected);
                   !save_prefab_file(path, p, names, error)) {
            set_status(error, true);
        } else {
            const prefab_handle created = add_prefab(w.prefabs, name, p);
            if (created.valid())
                w.registry.emplace_or_replace<prefab_link>(
                    selected, prefab_link{created});
            prefabs_changed = true;
            set_status("Saved prefab " + std::string(name), false);
            m_new_prefab[0] = '\0';
        }
    }
    tooltip("Saves this entity as a new prefab file and links it to it.");
}

scene_command entity_inspector::draw(world& w, entt::entity selected,
                                     const prefab_asset_names&    names,
                                     const std::filesystem::path& prefab_root,
                                     bool& prefabs_changed)
{
    scene_command command = scene_command::none;

    const editor_area area = get_editor_area();
    ImGui::SetNextWindowPos(ImVec2(area.x + area.width - WINDOW_WIDTH, area.y),
                            ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize(ImVec2(WINDOW_WIDTH, area.height * WINDOW_HEIGHT),
                             ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowBgAlpha(0.9f);
    if (!ImGui::Begin("Inspector")) {
        ImGui::End();
        return command;
    }

    if (selected == entt::null || !w.registry.valid(selected)) {
        ImGui::TextDisabled("Nothing selected.");
        ImGui::TextWrapped(
            "Click an object in the scene or in the Hierarchy, or drag a "
            "prefab in from the Prefabs window.");
        ImGui::End();
        return command;
    }
    if (m_status_entity != selected) {
        m_status.clear();
        m_status_entity = selected;
    }

    char label[96];
    entity_label(w, selected, names, label, sizeof(label));
    ImGui::SeparatorText(label);
    if (ImGui::Button("Frame"))
        command = scene_command::frame;
    ImGui::SameLine();
    if (ImGui::Button("Duplicate"))
        command = scene_command::duplicate;
    ImGui::SameLine();
    if (ImGui::Button("Delete"))
        command = scene_command::remove;

    ImGui::PushItemWidth(-120.0f);
    draw_prefab_controls(w, selected, names, prefab_root, prefabs_changed);
    if (!m_status.empty())
        ImGui::TextColored(m_status_is_error ? ERROR_COLOR : OK_COLOR, "%s",
                           m_status.c_str());

    ImGui::SeparatorText("Components");
    // Edited as a prefab, then written back, so adding and removing work
    // exactly as they do for prefabs. Captured this frame, so the runtime
    // state written back is what the entity already has.
    prefab p       = capture_entity(w, selected);
    bool   changed = false;
    if (prefab_has<transform>(p)) {
        float3& position = p.transform_value.position;
        if (ImGui::DragFloat3("position", &position.x, 1.0f)) {
            // Moved, not travelled: no interpolation streak.
            p.previous_transform_value.position = position;
            changed                             = true;
        }
    }
    changed |=
        draw_components(p, names, component_bit(component_id::prefab_link));
    if (changed)
        apply_prefab(w, selected, p);
    ImGui::PopItemWidth();

    ImGui::End();
    return command;
}

}  // namespace lumi
