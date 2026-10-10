#pragma once

#include <cstdint>
#include <span>
#include <string_view>

#include "sim/components.hpp"

namespace lumi {

// What one component field holds, so code that knows nothing about a
// particular component - the prefab file reader and writer, the editor's
// prefab inspector - can still read, write and edit it.
//
// Adding a value touches these places, and nothing else:
//   1. a value here, and the type it stands for in FIELD_TYPE_OF
//      (component_fields.cpp) if one C++ type maps to it;
//   2. reading and writing it in sim/prefab_io.cpp;
//   3. an editing widget in editor/prefab_browser.cpp.
enum class field_type : uint32_t {
    f32,
    float2,
    float3,
    float4,
    // float3 / float4 holding an sRGB colour: edited with a colour picker.
    color3,
    color4,
    boolean,
    u32,
    light_type,
    surface_material,
    // An asset handle, written to files by the asset's name.
    texture,
    mesh,
    sprite_clip,
    particle_effect,
    force_field_type,
};

// One authored field of a component: where it is and how to read it.
struct field_info {
    const char* name   = "";
    field_type  type   = field_type::f32;
    uint32_t    offset = 0;
};

// One component's name and authored fields. Runtime state - a transform's
// position, which spawning sets; kinematic's grounded flag; an animation's
// clock - is left out: a prefab cannot meaningfully hold it, so files and the
// inspector never show it.
struct component_info {
    const char*                 name = "";
    std::span<const field_info> fields{};
};

// Every component's info, indexed by component_id. A component added to
// LUMI_COMPONENT_LIST without a field table fails to compile.
[[nodiscard]] const component_info& get_component_info(component_id id);

// The component named `name`, or COMPONENT_COUNT when there is none.
[[nodiscard]] component_id find_component(std::string_view name);

}  // namespace lumi
