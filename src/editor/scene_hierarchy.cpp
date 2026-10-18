#include "editor/scene_hierarchy.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <string_view>

#include <imgui.h>

#include "editor/component_widgets.hpp"
#include "sim/component_fields.hpp"

namespace lumi {

namespace {

// Group keys, which are also the order groups are listed in: the player,
// then one group per prefab (by handle), then one per entity_kind.
constexpr uint32_t PLAYER_GROUP = 0;
constexpr uint32_t PREFAB_GROUP = 1;
constexpr uint32_t KIND_GROUP   = PREFAB_GROUP + MAX_PREFABS;
// A group this small starts open.
constexpr size_t OPEN_GROUP_SIZE = 12;

// The hierarchy window's default place: the top of the left column, this
// wide and this fraction of the screen's height tall (the Prefabs palette
// fills the rest).
constexpr float WINDOW_WIDTH  = 270.0f;
constexpr float WINDOW_HEIGHT = 0.62f;

constexpr ImVec4 GROUP_COLOR{0.65f, 0.75f, 0.95f, 1.0f};

uint32_t group_of(const world& w, entt::entity entity,
                  const prefab_asset_names& names)
{
    const entity_kind kind = classify_entity(w, entity);
    if (kind == entity_kind::player)
        return PLAYER_GROUP;
    if (const auto* link = w.registry.try_get<prefab_link>(entity);
        link && link->prefab.index < names.prefabs.size())
        return PREFAB_GROUP + link->prefab.index;
    return KIND_GROUP + static_cast<uint32_t>(kind);
}

const char* group_name(uint32_t group, const prefab_asset_names& names)
{
    if (group == PLAYER_GROUP)
        return ENTITY_KIND_GROUP_NAMES[static_cast<uint32_t>(
            entity_kind::player)];
    if (group < KIND_GROUP)
        return names.prefabs[group - PREFAB_GROUP].c_str();
    return ENTITY_KIND_GROUP_NAMES[group - KIND_GROUP];
}

// Whether `text` contains `filter`, ignoring case. An empty filter matches.
bool matches(std::string_view text, std::string_view filter)
{
    if (filter.empty())
        return true;
    auto same = [](char a, char b) {
        return std::tolower(static_cast<unsigned char>(a)) ==
               std::tolower(static_cast<unsigned char>(b));
    };
    return std::search(text.begin(), text.end(), filter.begin(), filter.end(),
                       same) != text.end();
}

// An entity's components, each opening into its field values.
void draw_components(const world& w, entt::entity entity,
                     const prefab_asset_names& names, std::string& text)
{
    const prefab p = capture_entity(w, entity);
    for (uint32_t i = 0; i < COMPONENT_COUNT; ++i) {
        const auto id = static_cast<component_id>(i);
        if (!(p.present & component_bit(id)))
            continue;
        const component_info& info         = get_component_info(id);
        const bool            is_transform = id == component_id::transform;
        // Tags and runtime-only components have nothing to open.
        if (info.fields.empty() && !is_transform) {
            ImGui::TreeNodeEx(info.name,
                              ImGuiTreeNodeFlags_Leaf |
                                  ImGuiTreeNodeFlags_NoTreePushOnOpen |
                                  ImGuiTreeNodeFlags_SpanAvailWidth);
            continue;
        }
        if (!ImGui::TreeNodeEx(info.name, ImGuiTreeNodeFlags_SpanAvailWidth))
            continue;
        const std::byte* slot = prefab_slot_bytes(p, id);
        if (is_transform) {
            const float3& position = p.transform_value.position;
            ImGui::TextDisabled("position = %g %g %g", position.x, position.y,
                                position.z);
        }
        for (const field_info& field : info.fields) {
            text.clear();
            write_field_value(text, field.type, slot + field.offset, names);
            ImGui::TextDisabled("%s = %s", field.name, text.c_str());
        }
        ImGui::TreePop();
    }
}

}  // namespace

void scene_hierarchy::collect(const world& w, const prefab_asset_names& names)
{
    m_rows.clear();
    const std::string_view filter = m_filter;
    char                   label[96];
    for (const auto [entity] : w.registry.storage<entt::entity>()->each()) {
        const uint32_t group = group_of(w, entity, names);
        if (!filter.empty()) {
            entity_label(w, entity, names, label, sizeof(label));
            if (!matches(label, filter) &&
                !matches(group_name(group, names), filter))
                continue;
        }
        m_rows.push_back({group, entity});
    }
    std::sort(m_rows.begin(), m_rows.end(), [](const row& a, const row& b) {
        if (a.group != b.group)
            return a.group < b.group;
        return entt::to_entity(a.entity) < entt::to_entity(b.entity);
    });
}

scene_command scene_hierarchy::draw(const world& w, entt::entity& selected,
                                    const prefab_asset_names& names,
                                    std::string&              dropped_prefab)
{
    scene_command command = scene_command::none;

    const editor_area area = get_editor_area();
    ImGui::SetNextWindowPos(ImVec2(area.x, area.y), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize(ImVec2(WINDOW_WIDTH, area.height * WINDOW_HEIGHT),
                             ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowBgAlpha(0.9f);
    if (!ImGui::Begin("Hierarchy")) {
        ImGui::End();
        return command;
    }

    ImGui::SetNextItemWidth(-FLT_MIN);
    ImGui::InputTextWithHint("##filter", "Filter by name", m_filter,
                             sizeof(m_filter));
    collect(w, names);
    const bool filtering = m_filter[0] != '\0';

    if (selected == entt::null)
        m_revealed = entt::null;
    const bool reveal = selected != entt::null && selected != m_revealed;

    ImGui::BeginChild("##entities");
    char label[96];
    for (size_t first = 0; first < m_rows.size();) {
        const uint32_t group           = m_rows[first].group;
        size_t         end             = first;
        bool           holds_selection = false;
        while (end < m_rows.size() && m_rows[end].group == group) {
            holds_selection |= m_rows[end].entity == selected;
            ++end;
        }

        ImGui::PushID(static_cast<int>(group));
        if (filtering || (reveal && holds_selection))
            ImGui::SetNextItemOpen(true);
        else
            ImGui::SetNextItemOpen(end - first <= OPEN_GROUP_SIZE,
                                   ImGuiCond_Once);
        ImGui::PushStyleColor(ImGuiCol_Text, GROUP_COLOR);
        const bool open = ImGui::TreeNodeEx(
            "##group",
            ImGuiTreeNodeFlags_SpanAvailWidth |
                ImGuiTreeNodeFlags_DrawLinesToNodes,
            "%s (%zu)", group_name(group, names), end - first);
        ImGui::PopStyleColor();

        for (size_t i = first; open && i < end; ++i) {
            const entt::entity entity = m_rows[i].entity;
            entity_label(w, entity, names, label, sizeof(label));
            ImGui::PushID(static_cast<int>(entt::to_integral(entity)));

            ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_OpenOnArrow |
                                       ImGuiTreeNodeFlags_SpanAvailWidth;
            if (entity == selected)
                flags |= ImGuiTreeNodeFlags_Selected;
            const bool entity_open =
                ImGui::TreeNodeEx("##entity", flags, "%s", label);
            if (reveal && entity == selected)
                ImGui::SetScrollHereY(0.5f);
            // Picked here, so already in view: no scroll.
            if (ImGui::IsItemClicked() && !ImGui::IsItemToggledOpen())
                selected = m_revealed = entity;
            if (ImGui::IsItemHovered() &&
                ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
                selected = m_revealed = entity;
                command               = scene_command::frame;
            }
            if (ImGui::BeginPopupContextItem("##menu")) {
                selected = m_revealed = entity;
                ImGui::TextDisabled("%s", label);
                if (ImGui::MenuItem("Frame", "double-click"))
                    command = scene_command::frame;
                if (ImGui::MenuItem("Duplicate", "Ctrl+D"))
                    command = scene_command::duplicate;
                if (ImGui::MenuItem("Copy", "Ctrl+C"))
                    command = scene_command::copy;
                if (ImGui::MenuItem("Delete", "Del"))
                    command = scene_command::remove;
                ImGui::EndPopup();
            }
            if (ImGui::BeginDragDropSource()) {
                ImGui::SetDragDropPayload(ENTITY_PAYLOAD, &entity,
                                          sizeof(entity));
                ImGui::Text("%s: drop on Prefabs to make a prefab", label);
                ImGui::EndDragDropSource();
            }
            if (entity_open) {
                draw_components(w, entity, names, m_value_text);
                ImGui::TreePop();
            }
            ImGui::PopID();
        }
        if (open)
            ImGui::TreePop();
        ImGui::PopID();
        first = end;
    }
    if (m_rows.empty())
        ImGui::TextDisabled(filtering ? "Nothing matches." : "Empty scene.");
    ImGui::EndChild();
    if (reveal)
        m_revealed = selected;

    // A prefab dropped anywhere on the list is placed at the view's centre.
    if (ImGui::BeginDragDropTarget()) {
        if (const ImGuiPayload* payload =
                ImGui::AcceptDragDropPayload(PREFAB_PAYLOAD))
            dropped_prefab = static_cast<const char*>(payload->Data);
        ImGui::EndDragDropTarget();
    }
    ImGui::End();
    return command;
}

}  // namespace lumi
