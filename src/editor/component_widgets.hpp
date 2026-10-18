#pragma once

#include <cstddef>
#include <cstdint>

#include <entt/entity/registry.hpp>

#include "sim/component_fields.hpp"
#include "sim/prefab.hpp"
#include "sim/prefab_io.hpp"
#include "sim/world.hpp"

namespace lumi {

// Widgets and labels shared by the editors that show components: the prefab
// inspector (prefab_browser), the entity inspector and the scene hierarchy.
// They work from the field tables in component_fields.hpp, so a new
// component or field shows up in all of them with no change here.

// Drag-and-drop payload types. A prefab payload is its library name, null
// terminated; an entity payload is one entt::entity.
inline constexpr const char* PREFAB_PAYLOAD = "LUMI_PREFAB";
inline constexpr const char* ENTITY_PAYLOAD = "LUMI_ENTITY";

// The screen area below the scene editor's menu bar, where the editor
// windows are placed when they first appear. Worked out from the menu bar's
// height rather than read from ImGui's work area, which only shrinks the
// frame after the bar is first drawn.
struct editor_area {
    float x      = 0.0f;
    float y      = 0.0f;
    float width  = 0.0f;
    float height = 0.0f;
};
[[nodiscard]] editor_area get_editor_area();

// One field's editing widget, labelled with the field's name. Returns
// whether the user changed it.
bool draw_field(const field_info& field, std::byte* slot,
                const prefab_asset_names& names);

// The present components of `p`: a closable header with each one's fields,
// then a combo that adds any other. Components whose bit is set in `hidden`
// are neither shown nor offered. Returns whether anything changed.
bool draw_components(prefab& p, const prefab_asset_names& names,
                     uint64_t hidden = 0);

// What kind of thing an entity is, from its components, for grouping and
// naming entities that came from no prefab. A new value touches this file
// (both name tables) and classify_entity in component_widgets.cpp.
enum class entity_kind : uint32_t {
    player,
    light,
    particle_emitter,
    force_field,
    box,
    other,
};
inline constexpr uint32_t    ENTITY_KIND_COUNT                    = 6;
inline constexpr const char* ENTITY_KIND_NAMES[ENTITY_KIND_COUNT] = {
    "Player", "Light", "Particle emitter", "Force field", "Box", "Entity",
};
inline constexpr const char* ENTITY_KIND_GROUP_NAMES[ENTITY_KIND_COUNT] = {
    "Player", "Lights", "Particle emitters", "Force fields", "Boxes", "Other",
};

[[nodiscard]] entity_kind classify_entity(const world& w, entt::entity entity);

// A short name for `entity` without its id: the last part of its prefab's
// name ("ledge" for scenery/ledge), an emitter's effect name, or its kind.
// Writes at most `size` bytes, always null terminated.
void entity_base_name(const world& w, entt::entity entity,
                      const prefab_asset_names& names, char* out, size_t size);

// entity_base_name followed by the entity's id: "ledge #12".
void entity_label(const world& w, entt::entity entity,
                  const prefab_asset_names& names, char* out, size_t size);

}  // namespace lumi
