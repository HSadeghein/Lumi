#pragma once

#include <cstdint>
#include <iterator>
#include <type_traits>

#include "core/handles.hpp"
#include "core/light_type.hpp"
#include "core/math.hpp"
#include "core/particle_effect.hpp"
#include "core/surface_material.hpp"

namespace lumi {

// The simulation's vocabulary. Plain data, no behaviour: a system is a free
// function that reads and writes these, and an entity's behaviour is simply
// which of them it happens to have. A new kind of object is a new combination
// of components (plus, sometimes, one new component), not a new class.

// World-space placement. `position` is the min corner of the entity's box,
// matching how the renderer places a box_draw, and `size` is its full extent.
struct transform {
    float3 position{};
    float3 size{1.0f, 1.0f, 1.0f};
};

// Position one step ago. Written at the top of every simulation step so the
// extraction pass can interpolate between it and `transform` by the frame's
// leftover time. Never read by gameplay.
struct previous_transform {
    float3 position{};
};

// Units per second, in world space.
struct velocity {
    float3 linear{};
};

// Marks an entity as something that can be collided with. `solid` entities
// block movement; a non-solid one is a trigger waiting for a reaction system.
struct collider {
    bool solid = true;
};

// Vertical state maintained by the collision system and read by player
// control.
struct kinematic {
    bool grounded = false;
};

// Marks the player-controlled entity, and is what the camera focus and the
// extraction pass look for.
struct player_tag {};

// Tunables for the player-controlled entity. Kept per-entity so a second
// player — or an NPC reusing the same control system — is just another spawn
// with different numbers.
struct player_movement {
    float move_speed = 260.0f;
    float jump_speed = 520.0f;
    float gravity    = 1400.0f;
};

// Makes the entity a light source. The light sits at the centre of the
// entity's transform box plus `offset`, so it can ride on anything with a
// transform: a standalone light is an entity with a zero-size transform and
// this (see spawn_light), a torch is this on the player with the offset
// pointing at its hand. Which fields matter depends on `type`; see
// core/light_type.hpp for what adding a type involves.
struct light {
    light_type type = light_type::point;
    // sRGB colour as picked (see shared/color_space.h), scaled by intensity.
    float3 color{1.0f, 1.0f, 1.0f};
    float  intensity = 1.0f;
    // Distance at which the light has faded to zero, in world units.
    float  range = 300.0f;
    float3 offset{};
};

// Draws the entity as a procedural box in this colour, with this surface.
struct box_sprite {
    float4           color{1.0f, 1.0f, 1.0f, 1.0f};
    surface_material material = surface_material::lit;
};

// Draws the entity as an uploaded mesh fitted into its transform box. Takes
// precedence over box_sprite when both are present; the box_sprite's colour is
// then what the renderer falls back to if it cannot draw the mesh.
struct mesh_sprite {
    mesh_handle mesh{};
};

// Draws the entity as one frame of a sprite sheet: a camera-facing quad
// standing on the bottom-centre of its transform box. Takes precedence over
// mesh_sprite and box_sprite; the box_sprite's colour is the fallback, as it
// is for a mesh. The sheet is a grid of equally sized frames, and
// `column`/`row` pick one - sprite_animation_system rewrites them every step
// when the entity is animated.
struct sprite {
    texture_handle texture{};
    // One frame's size as a fraction of the sheet: frame width / sheet width,
    // frame height / sheet height.
    float2 frame_uv_size{1.0f, 1.0f};
    // Quad size in world units, independent of the transform box.
    float2   size{1.0f, 1.0f};
    uint32_t column = 0;
    uint32_t row    = 0;
    // Mirrors the frame horizontally. Sheets are authored facing right.
    bool   flip_x = false;
    float4 tint{1.0f, 1.0f, 1.0f, 1.0f};
};

// One animation on a sprite sheet: `frame_count` frames laid out left to right
// in `row`, starting at `first_column`. A single-frame clip is a held pose.
struct sprite_clip {
    uint32_t row          = 0;
    uint32_t first_column = 0;
    uint32_t frame_count  = 1;
    float    fps          = 10.0f;
    // A clip that does not loop holds its last frame.
    bool loop = true;
};

// Plays `clip` on the entity's sprite. `time` is seconds since the clip
// started; changing the clip is the caller's job, and should reset it.
struct sprite_animation {
    sprite_clip clip{};
    float       time = 0.0f;
};

// The clips player_animation_system picks between from the entity's movement.
// The airborne poses are separate clips rather than one jump animation played
// over time, because a jump's length depends on where it lands: the pose
// follows vertical speed instead.
struct player_animation_set {
    sprite_clip idle{};
    sprite_clip run{};
    sprite_clip rise{};
    sprite_clip apex{};
    sprite_clip fall{};
    // Vertical speed, in units per second, below which an airborne player
    // shows the apex pose instead of rising or falling.
    float apex_speed = 150.0f;
};

// Makes the entity emit GPU particles of `effect` from the centre of its
// transform box plus `offset`, so an emitter can ride on anything: a torch is
// this on a static entity, a trail this on the player. When and how many is
// the effect's emission (in world::particle_emissions); particle_emitter_system
// queues the spawns and the renderer does everything after.
struct particle_emitter {
    particle_effect_handle effect{};
    bool                   enabled = true;
    // Multiplies the effect's rate and bursts: 0.5 is half as dense.
    float  rate_scale = 1.0f;
    float3 offset{};
    // Mixed with the entity, so two emitters of one effect differ.
    uint32_t seed = 0;
    // Runtime state, reset when spawned: where the emitter is in its cycle,
    // and how many particles it has spawned - each particle's serial, which
    // is what makes its random numbers repeat exactly on every run.
    particle_emitter_clock clock{};
    uint32_t               spawned = 0;
};

// Pushes the particles of every effect that listens to `layer` (an effect's
// force_field_mask bit). Attractors and vortices act around the centre of
// the entity's transform box within `radius`; wind and kill act inside the
// box itself.
struct particle_force_field {
    force_field_type type     = force_field_type::attractor;
    bool             enabled  = true;
    float            strength = 200.0f;
    float            radius   = 150.0f;
    // Wind direction or vortex axis.
    float3   direction{0.0f, 1.0f, 0.0f};
    uint32_t layer = 0;
};

// How the entity's box takes part in the volumetric smoke
// (docs/volumetric_smoke.md, section 9). Optional: without it a solid
// collider blocks smoke and anything else is invisible to it. Read by
// extract_smoke, which hands the renderer one smoke_obstacle_draw per entity.
struct smoke_interaction {
    // Smoke cannot enter the box. Off: the entity only carves, if anything.
    bool blocks = true;
    // Multiplies the entity's velocity, imposed on the fluid in its cells:
    // 0 blocks without pushing.
    float push = 1.0f;
    // > 0: the box, grown by this many world units, is also cut out of the
    // smoke as drawn - a crisp silhouette the coarse grid cannot hold.
    float carve_padding = 0.0f;
    // The carve also cuts the smoke between the entity and the camera, so it
    // stays visible inside smoke. Off: thick smoke hides it, as it should
    // hide anyone in a smoke screen.
    bool reveal = false;
};

// Which prefab the entity was spawned from: what the editor's hierarchy
// groups it under and what a scene file names it by. spawn_prefab sets it
// when spawning by handle. Informational only - no system reads it, and the
// entity's own components stay the truth: editing the prefab later does not
// change entities already spawned from it.
struct prefab_link {
    prefab_handle prefab{};
};

// Every component type, exactly once. A new component is added here as well
// as defined above: the checks below run over this list, and tools that need
// to walk all components (tests, an entity inspector, a prefab loader) expand
// it instead of keeping their own copy that would drift.
// clang-format off
#define LUMI_COMPONENT_LIST(X) \
    X(transform)               \
    X(previous_transform)      \
    X(velocity)                \
    X(collider)                \
    X(kinematic)               \
    X(player_tag)              \
    X(player_movement)         \
    X(light)                   \
    X(box_sprite)              \
    X(mesh_sprite)             \
    X(sprite)                  \
    X(sprite_animation)        \
    X(player_animation_set)    \
    X(particle_emitter)        \
    X(particle_force_field)    \
    X(smoke_interaction)       \
    X(prefab_link)
// clang-format on

// Components are plain values: copied with memcpy, no owned memory, no
// constructor logic. That is what keeps EnTT's pools contiguous and makes
// snapshots, replays and prefabs a matter of copying bytes.
#define LUMI_CHECK_COMPONENT(T)                                                \
    static_assert(                                                             \
        std::is_trivially_copyable_v<T> && std::is_default_constructible_v<T>, \
        #T                                                                     \
        " is a component and must be plain data: no owning members, no "       \
        "user-written copy/destructor");
LUMI_COMPONENT_LIST(LUMI_CHECK_COMPONENT)
#undef LUMI_CHECK_COMPONENT

// Each component's position in LUMI_COMPONENT_LIST: a stable small integer
// for presence masks (see prefab.hpp) and anything else that needs to name a
// component type at runtime.
enum class component_id : uint32_t {
#define LUMI_COMPONENT_ID(T) T,
    LUMI_COMPONENT_LIST(LUMI_COMPONENT_ID)
#undef LUMI_COMPONENT_ID
};

// Every component_id in list order, and how many there are.
constexpr component_id ALL_COMPONENT_IDS[] = {
#define LUMI_COMPONENT_ID_ENTRY(T) component_id::T,
    LUMI_COMPONENT_LIST(LUMI_COMPONENT_ID_ENTRY)
#undef LUMI_COMPONENT_ID_ENTRY
};
constexpr uint32_t COMPONENT_COUNT = std::size(ALL_COMPONENT_IDS);

// Presence masks are one uint64_t; past 64 components they need widening.
static_assert(COMPONENT_COUNT <= 64, "component masks are 64 bits wide");

// The component_id of type T, for code that has the type rather than the id.
// Only defined for listed components: anything else fails to compile.
template <typename T>
constexpr component_id COMPONENT_ID_OF = component_id{COMPONENT_COUNT};
#define LUMI_COMPONENT_ID_OF(T) \
    template <>                 \
    inline constexpr component_id COMPONENT_ID_OF<T> = component_id::T;
LUMI_COMPONENT_LIST(LUMI_COMPONENT_ID_OF)
#undef LUMI_COMPONENT_ID_OF

// T's bit in a component presence mask.
template <typename T>
inline constexpr uint64_t COMPONENT_BIT = [] {
    static_assert(COMPONENT_ID_OF<T> != component_id{COMPONENT_COUNT},
                  "not a component: add it to LUMI_COMPONENT_LIST");
    return uint64_t{1} << static_cast<uint32_t>(COMPONENT_ID_OF<T>);
}();

}  // namespace lumi
