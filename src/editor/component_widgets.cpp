#include "editor/component_widgets.hpp"

#include <cstdio>
#include <string>
#include <string_view>

#include <imgui.h>

namespace lumi {

namespace {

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

// The part of a prefab name after its last folder: "ledge" for
// "scenery/ledge".
std::string_view leaf_name(std::string_view name)
{
    const size_t slash = name.rfind('/');
    return slash == std::string_view::npos ? name : name.substr(slash + 1);
}

}  // namespace

editor_area get_editor_area()
{
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    const float          bar      = ImGui::GetFrameHeight();
    return {viewport->Pos.x, viewport->Pos.y + bar, viewport->Size.x,
            viewport->Size.y - bar};
}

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
        case field_type::prefab:
            return asset_combo(field.name,
                               reinterpret_cast<prefab_handle*>(data)->index,
                               names.prefabs);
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

bool draw_components(prefab& p, const prefab_asset_names& names,
                     uint64_t hidden)
{
    bool changed = false;
    for (uint32_t i = 0; i < COMPONENT_COUNT; ++i) {
        const auto id = static_cast<component_id>(i);
        if (!(p.present & component_bit(id)) || (hidden & component_bit(id)))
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

    ImGui::SetNextItemWidth(-FLT_MIN);
    if (ImGui::BeginCombo("##add", "Add component...")) {
        for (uint32_t i = 0; i < COMPONENT_COUNT; ++i) {
            const auto id = static_cast<component_id>(i);
            if ((p.present & component_bit(id)) || (hidden & component_bit(id)))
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

entity_kind classify_entity(const world& w, entt::entity entity)
{
    const entt::registry& r = w.registry;
    if (r.all_of<player_tag>(entity))
        return entity_kind::player;
    if (r.any_of<box_sprite, mesh_sprite, sprite>(entity))
        return entity_kind::box;
    if (r.all_of<particle_emitter>(entity))
        return entity_kind::particle_emitter;
    if (r.all_of<light>(entity))
        return entity_kind::light;
    if (r.all_of<particle_force_field>(entity))
        return entity_kind::force_field;
    return entity_kind::other;
}

void entity_base_name(const world& w, entt::entity entity,
                      const prefab_asset_names& names, char* out, size_t size)
{
    std::string_view name;
    if (const auto* link = w.registry.try_get<prefab_link>(entity);
        link && link->prefab.index < names.prefabs.size())
        name = leaf_name(names.prefabs[link->prefab.index]);
    else if (const auto* emitter = w.registry.try_get<particle_emitter>(entity);
             emitter && emitter->effect.index < names.particle_effects.size())
        name = names.particle_effects[emitter->effect.index];
    else
        name = ENTITY_KIND_NAMES[static_cast<uint32_t>(
            classify_entity(w, entity))];
    std::snprintf(out, size, "%.*s", static_cast<int>(name.size()),
                  name.data());
}

void entity_label(const world& w, entt::entity entity,
                  const prefab_asset_names& names, char* out, size_t size)
{
    char base[64];
    entity_base_name(w, entity, names, base, sizeof(base));
    std::snprintf(out, size, "%s #%u", base,
                  static_cast<unsigned>(entt::to_entity(entity)));
}

}  // namespace lumi
