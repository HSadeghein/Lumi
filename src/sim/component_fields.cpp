#include "sim/component_fields.hpp"

#include <cstddef>
#include <string_view>
#include <type_traits>

#include "sim/world.hpp"

namespace lumi {

namespace {

// The field_type for a member of C++ type T. Colours are float3/float4 too,
// so they are marked by hand with LUMI_COLOR_FIELD instead.
template <typename T>
constexpr field_type FIELD_TYPE_OF = [] {
    if constexpr (std::is_same_v<T, float>)
        return field_type::f32;
    else if constexpr (std::is_same_v<T, float2>)
        return field_type::float2;
    else if constexpr (std::is_same_v<T, float3>)
        return field_type::float3;
    else if constexpr (std::is_same_v<T, float4>)
        return field_type::float4;
    else if constexpr (std::is_same_v<T, bool>)
        return field_type::boolean;
    else if constexpr (std::is_same_v<T, uint32_t>)
        return field_type::u32;
    else if constexpr (std::is_same_v<T, light_type>)
        return field_type::light_type;
    else if constexpr (std::is_same_v<T, surface_material>)
        return field_type::surface_material;
    else if constexpr (std::is_same_v<T, texture_handle>)
        return field_type::texture;
    else if constexpr (std::is_same_v<T, mesh_handle>)
        return field_type::mesh;
    else if constexpr (std::is_same_v<T, sprite_clip>)
        return field_type::sprite_clip;
    else if constexpr (std::is_same_v<T, particle_effect_handle>)
        return field_type::particle_effect;
    else if constexpr (std::is_same_v<T, force_field_type>)
        return field_type::force_field_type;
    else if constexpr (std::is_same_v<T, prefab_handle>)
        return field_type::prefab;
    else
        static_assert(sizeof(T) == 0, "add this type to field_type");
}();

// The type is read off the member itself, so a field table cannot disagree
// with the struct it describes.
#define LUMI_FIELD(T, member)                          \
    field_info                                         \
    {                                                  \
        #member, FIELD_TYPE_OF<decltype(T::member)>,   \
            static_cast<uint32_t>(offsetof(T, member)) \
    }
#define LUMI_COLOR_FIELD(T, member)                                           \
    field_info                                                                \
    {                                                                         \
        #member,                                                              \
            std::is_same_v<decltype(T::member), float3> ? field_type::color3  \
                                                        : field_type::color4, \
            static_cast<uint32_t>(offsetof(T, member))                        \
    }

// One field table per component, found by overload on the component type.
// Runtime state is left out on purpose; see component_info.
using no_fields = std::span<const field_info>;

// No position: spawning places the entity.
constexpr field_info TRANSFORM_FIELDS[] = {LUMI_FIELD(transform, size)};
constexpr no_fields  fields_of(const transform*)
{
    return TRANSFORM_FIELDS;
}
constexpr no_fields fields_of(const previous_transform*)
{
    return {};
}
constexpr field_info VELOCITY_FIELDS[] = {LUMI_FIELD(velocity, linear)};
constexpr no_fields  fields_of(const velocity*)
{
    return VELOCITY_FIELDS;
}
constexpr field_info COLLIDER_FIELDS[] = {LUMI_FIELD(collider, solid)};
constexpr no_fields  fields_of(const collider*)
{
    return COLLIDER_FIELDS;
}
constexpr no_fields fields_of(const kinematic*)
{
    return {};
}
constexpr no_fields fields_of(const player_tag*)
{
    return {};
}
constexpr field_info PLAYER_MOVEMENT_FIELDS[] = {
    LUMI_FIELD(player_movement, move_speed),
    LUMI_FIELD(player_movement, jump_speed),
    LUMI_FIELD(player_movement, gravity),
};
constexpr no_fields fields_of(const player_movement*)
{
    return PLAYER_MOVEMENT_FIELDS;
}
constexpr field_info LIGHT_FIELDS[] = {
    LUMI_FIELD(light, type),      LUMI_COLOR_FIELD(light, color),
    LUMI_FIELD(light, intensity), LUMI_FIELD(light, range),
    LUMI_FIELD(light, offset),
};
constexpr no_fields fields_of(const light*)
{
    return LIGHT_FIELDS;
}
constexpr field_info BOX_SPRITE_FIELDS[] = {
    LUMI_COLOR_FIELD(box_sprite, color),
    LUMI_FIELD(box_sprite, material),
};
constexpr no_fields fields_of(const box_sprite*)
{
    return BOX_SPRITE_FIELDS;
}
constexpr field_info MESH_SPRITE_FIELDS[] = {LUMI_FIELD(mesh_sprite, mesh)};
constexpr no_fields  fields_of(const mesh_sprite*)
{
    return MESH_SPRITE_FIELDS;
}
constexpr field_info SPRITE_FIELDS[] = {
    LUMI_FIELD(sprite, texture),    LUMI_FIELD(sprite, frame_uv_size),
    LUMI_FIELD(sprite, size),       LUMI_FIELD(sprite, column),
    LUMI_FIELD(sprite, row),        LUMI_FIELD(sprite, flip_x),
    LUMI_COLOR_FIELD(sprite, tint),
};
constexpr no_fields fields_of(const sprite*)
{
    return SPRITE_FIELDS;
}
// No time: the clip always starts from the beginning when spawned.
constexpr field_info SPRITE_ANIMATION_FIELDS[] = {
    LUMI_FIELD(sprite_animation, clip)};
constexpr no_fields fields_of(const sprite_animation*)
{
    return SPRITE_ANIMATION_FIELDS;
}
constexpr field_info PLAYER_ANIMATION_SET_FIELDS[] = {
    LUMI_FIELD(player_animation_set, idle),
    LUMI_FIELD(player_animation_set, run),
    LUMI_FIELD(player_animation_set, rise),
    LUMI_FIELD(player_animation_set, apex),
    LUMI_FIELD(player_animation_set, fall),
    LUMI_FIELD(player_animation_set, apex_speed),
};
constexpr no_fields fields_of(const player_animation_set*)
{
    return PLAYER_ANIMATION_SET_FIELDS;
}

// No clock or spawn count: spawning starts the emitter from zero.
constexpr field_info PARTICLE_EMITTER_FIELDS[] = {
    LUMI_FIELD(particle_emitter, effect),
    LUMI_FIELD(particle_emitter, enabled),
    LUMI_FIELD(particle_emitter, rate_scale),
    LUMI_FIELD(particle_emitter, offset),
    LUMI_FIELD(particle_emitter, seed),
};
constexpr no_fields fields_of(const particle_emitter*)
{
    return PARTICLE_EMITTER_FIELDS;
}
constexpr field_info PARTICLE_FORCE_FIELD_FIELDS[] = {
    LUMI_FIELD(particle_force_field, type),
    LUMI_FIELD(particle_force_field, enabled),
    LUMI_FIELD(particle_force_field, strength),
    LUMI_FIELD(particle_force_field, radius),
    LUMI_FIELD(particle_force_field, direction),
    LUMI_FIELD(particle_force_field, layer),
};
constexpr no_fields fields_of(const particle_force_field*)
{
    return PARTICLE_FORCE_FIELD_FIELDS;
}
constexpr field_info SMOKE_INTERACTION_FIELDS[] = {
    LUMI_FIELD(smoke_interaction, blocks),
    LUMI_FIELD(smoke_interaction, push),
    LUMI_FIELD(smoke_interaction, carve_padding),
    LUMI_FIELD(smoke_interaction, reveal),
};
constexpr no_fields fields_of(const smoke_interaction*)
{
    return SMOKE_INTERACTION_FIELDS;
}

constexpr field_info PREFAB_LINK_FIELDS[] = {LUMI_FIELD(prefab_link, prefab)};
constexpr no_fields  fields_of(const prefab_link*)
{
    return PREFAB_LINK_FIELDS;
}

constexpr field_info WORLD_BOUNDS_FIELDS[] = {
    LUMI_FIELD(world_bounds, min_x),
    LUMI_FIELD(world_bounds, max_x),
};

// A field of a struct nested in world_environment, named `name`.
#define LUMI_ENVIRONMENT_FIELD(name, part, T, member, type)           \
    field_info                                                        \
    {                                                                 \
        name, type,                                                   \
            static_cast<uint32_t>(offsetof(world_environment, part) + \
                                  offsetof(T, member))                \
    }
constexpr field_info WORLD_ENVIRONMENT_FIELDS[] = {
    LUMI_ENVIRONMENT_FIELD("ambient_sky", ambient, ambient_light, sky,
                           field_type::color3),
    LUMI_ENVIRONMENT_FIELD("ambient_ground", ambient, ambient_light, ground,
                           field_type::color3),
    LUMI_ENVIRONMENT_FIELD("sun_color", sun, sun_light, color,
                           field_type::color3),
    LUMI_ENVIRONMENT_FIELD("sun_intensity", sun, sun_light, intensity,
                           field_type::f32),
    LUMI_ENVIRONMENT_FIELD("sun_azimuth_degrees", sun, sun_light,
                           azimuth_degrees, field_type::f32),
    LUMI_ENVIRONMENT_FIELD("sun_elevation_degrees", sun, sun_light,
                           elevation_degrees, field_type::f32),
    LUMI_ENVIRONMENT_FIELD("sun_cast_shadows", sun, sun_light, cast_shadows,
                           field_type::boolean),
    LUMI_ENVIRONMENT_FIELD("sky_zenith", sky, sky_colors, zenith,
                           field_type::color3),
    LUMI_ENVIRONMENT_FIELD("sky_horizon", sky, sky_colors, horizon,
                           field_type::color3),
    LUMI_ENVIRONMENT_FIELD("sky_ground", sky, sky_colors, ground,
                           field_type::color3),
};
#undef LUMI_ENVIRONMENT_FIELD

#undef LUMI_FIELD
#undef LUMI_COLOR_FIELD

constexpr component_info COMPONENT_INFOS[] = {
#define LUMI_COMPONENT_INFO(T) {#T, fields_of(static_cast<const T*>(nullptr))},
    LUMI_COMPONENT_LIST(LUMI_COMPONENT_INFO)
#undef LUMI_COMPONENT_INFO
};
static_assert(std::size(COMPONENT_INFOS) == COMPONENT_COUNT);

}  // namespace

const component_info& get_component_info(component_id id)
{
    return COMPONENT_INFOS[static_cast<uint32_t>(id)];
}

std::span<const field_info> world_bounds_fields()
{
    return WORLD_BOUNDS_FIELDS;
}

std::span<const field_info> world_environment_fields()
{
    return WORLD_ENVIRONMENT_FIELDS;
}

uint32_t field_value_size(field_type type)
{
    switch (type) {
        case field_type::f32:
            return sizeof(float);
        case field_type::float2:
            return sizeof(float2);
        case field_type::float3:
        case field_type::color3:
            return sizeof(float3);
        case field_type::float4:
        case field_type::color4:
            return sizeof(float4);
        case field_type::boolean:
            return sizeof(bool);
        case field_type::u32:
        case field_type::light_type:
        case field_type::surface_material:
        case field_type::texture:
        case field_type::mesh:
        case field_type::particle_effect:
        case field_type::force_field_type:
        case field_type::prefab:
            return sizeof(uint32_t);
        case field_type::sprite_clip:
            // Up to and including `loop`, the last member; the rest is
            // padding.
            return static_cast<uint32_t>(offsetof(sprite_clip, loop) +
                                         sizeof(bool));
    }
    return 0;
}

component_id find_component(std::string_view name)
{
    for (uint32_t i = 0; i < COMPONENT_COUNT; ++i)
        if (name == COMPONENT_INFOS[i].name)
            return static_cast<component_id>(i);
    return static_cast<component_id>(COMPONENT_COUNT);
}

}  // namespace lumi
