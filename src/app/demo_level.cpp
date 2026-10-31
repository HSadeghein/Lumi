
#include "app/demo_level.hpp"

#include <string>

#include <SDL3/SDL.h>

#include "assets/particle_effect_io.hpp"
#include "core/log.hpp"
#include "platform/platform.hpp"

namespace lumi {

namespace {

// The starting level, expressed as spawn calls rather than as a struct the
// renderer knows how to read. All of it is simulation data; the renderer only
// finds out about it through extract_render_list.
constexpr world_bounds LEVEL_BOUNDS{0.0f, 2400.0f};
constexpr float3       FLOOR_POSITION{0.0f, -80.0f, -100.0f};
constexpr float3       FLOOR_SIZE{2400.0f, 80.0f, 200.0f};
constexpr float4       FLOOR_COLOR{0.31373f, 0.31373f, 0.31373f, 1.0f};
constexpr float3       PLAYER_POSITION{120.0f, 336.0f, -12.0f};
// Sized to the hero sprite's body rather than its whole 64x64 frame: the
// frame has empty margins, and collision should follow the character.
constexpr float3 PLAYER_SIZE{32.0f, 56.0f, 48.0f};
constexpr float4 PLAYER_COLOR{0.86275f, 0.31373f, 0.31373f, 1.0f};

// The hero sheet made by scripts/gen_hero_sprite.py: 32x32 frames, one
// animation per row, facing right. Its hero.json records the same layout; the
// clips are spelled out here rather than parsed from it, since this is the
// only sheet the game has. Walk (row 1) and attack (row 4) are on the sheet
// but nothing plays them yet.
constexpr const char* HERO_TEXTURE_NAME = "hero";
constexpr const char* HERO_TEXTURE_PATH = "art/sprites/hero.png";
constexpr float       HERO_FRAME_PIXELS = 32.0f;
// World units per sheet pixel. The fixed camera maps one world unit to one
// screen pixel, so this is an exact 2x and the art stays pixel-crisp.
constexpr float HERO_PIXEL_SCALE = 2.0f;

constexpr player_animation_set HERO_ANIMATIONS{
    .idle = {.row = 0, .first_column = 0, .frame_count = 4, .fps = 6.0f},
    .run  = {.row = 2, .first_column = 0, .frame_count = 8, .fps = 14.0f},
    // Jump row: 0 crouch, 1 rise, 2 tuck, 3 fall. The crouch has no
    // wind-up to play in, since a jump leaves the ground on the press.
    .rise = {.row = 3, .first_column = 1, .frame_count = 1},
    .apex = {.row = 3, .first_column = 2, .frame_count = 1},
    .fall = {.row = 3, .first_column = 3, .frame_count = 1},
};

// Scenery palette. Deliberately dark and desaturated so it reads as background,
// and far enough from the floor's grey that panning is unmistakable.
constexpr float4 BACKDROP_COLOR_DARK{0.13725f, 0.15294f, 0.21961f, 1.0f};
constexpr float4 BACKDROP_COLOR_LIGHT{0.20392f, 0.23529f, 0.31373f, 1.0f};
constexpr float4 PLATFORM_COLOR{0.44314f, 0.40784f, 0.35294f, 1.0f};

// A warm lamp hanging over the first platforms, in front of the play plane so
// it lights the faces the camera sees. Move it with its gizmo in the Lights
// window; add more from there.
constexpr float3 LAMP_POSITION{420.0f, 140.0f, 80.0f};
constexpr light  LAMP_LIGHT{
    .type      = light_type::point,
    .color     = {1.0f, 0.72f, 0.42f},
    .intensity = 1.6f,
    .range     = 380.0f,
};

// A static piece of scenery. `position` is the box's min corner, matching
// transform/spawn_box, and `size` its full extent.
struct scenery_box {
    float3 position;
    float3 size;
    float4 color;
};

// Why the level has scenery at all: the camera tracks the player 1:1 once they
// clear the level's left edge, and the floor is one flat, untextured slab.
// With no landmarks the viewport renders pixel-identical frames while it pans,
// so the player looks stuck even though their position keeps increasing. These
// are the landmarks that make the camera's motion legible.
//
// Backdrop: buildings well behind the play plane (z = -300, beyond the floor's
// -100..100). Non-solid, so the collision system never sees them.
//
// Note the projection is orthographic, so depth does NOT change how fast
// something slides across the screen - there is no true parallax here, and a
// building at z = -300 tracks the player at exactly the same rate as a platform
// at z = -12. What sells the depth is vertical: the camera's 25 degree tilt maps
// a more distant object to a higher screen position, so this row reads as a
// skyline sitting above the floor's horizon.
//
// The bases are sunk to y = -140 rather than rested on y = 0. Measured against
// the real projection, a base at y = 0 lands ~55 px ABOVE the floor's back
// horizon and the buildings look like they are floating in the sky; at -140 the
// base falls below that horizon and the floor occludes it, so the landscape
// reads as rooted. Heights are held to ~300 so the tops stay on screen (the
// tallest reaches roughly a third of the way down from the top edge).
constexpr scenery_box BACKDROP_BOXES[] = {
    {{110.0f, -140.0f, -300.0f}, {150.0f, 170.0f, 60.0f}, BACKDROP_COLOR_DARK},
    {{320.0f, -140.0f, -300.0f}, {120.0f, 260.0f, 60.0f}, BACKDROP_COLOR_LIGHT},
    {{500.0f, -140.0f, -300.0f}, {170.0f, 130.0f, 60.0f}, BACKDROP_COLOR_DARK},
    {{730.0f, -140.0f, -300.0f}, {140.0f, 215.0f, 60.0f}, BACKDROP_COLOR_LIGHT},
    {{950.0f, -140.0f, -300.0f}, {130.0f, 300.0f, 60.0f}, BACKDROP_COLOR_DARK},
    {{1180.0f, -140.0f, -300.0f},
     {180.0f, 150.0f, 60.0f},
     BACKDROP_COLOR_LIGHT},
    {{1420.0f, -140.0f, -300.0f}, {150.0f, 240.0f, 60.0f}, BACKDROP_COLOR_DARK},
    {{1640.0f, -140.0f, -300.0f},
     {130.0f, 185.0f, 60.0f},
     BACKDROP_COLOR_LIGHT},
    {{1860.0f, -140.0f, -300.0f}, {160.0f, 275.0f, 60.0f}, BACKDROP_COLOR_DARK},
    {{2100.0f, -140.0f, -300.0f},
     {170.0f, 160.0f, 60.0f},
     BACKDROP_COLOR_LIGHT},
    {{2320.0f, -140.0f, -300.0f}, {140.0f, 230.0f, 60.0f}, BACKDROP_COLOR_DARK},
};

// Foreground: solid ledges on the play plane, which the player can stand on and
// has to climb over. Every top is kept under the jump apex
// (jump_speed^2 / 2*gravity = 520^2 / 2800 = ~97 units) so none of them can
// corner the player - a solid box taller than a jump would be an impassable
// wall, since collision resolves x and there is no way around it.
constexpr scenery_box PLATFORM_BOXES[] = {
    {{300.0f, 0.0f, -12.0f}, {110.0f, 48.0f, 48.0f}, PLATFORM_COLOR},
    {{520.0f, 0.0f, -12.0f}, {110.0f, 72.0f, 48.0f}, PLATFORM_COLOR},
    {{880.0f, 0.0f, -12.0f}, {140.0f, 56.0f, 48.0f}, PLATFORM_COLOR},
    {{1250.0f, 0.0f, -12.0f}, {120.0f, 64.0f, 48.0f}, PLATFORM_COLOR},
    {{1600.0f, 0.0f, -12.0f}, {140.0f, 48.0f, 48.0f}, PLATFORM_COLOR},
    {{1950.0f, 0.0f, -12.0f}, {160.0f, 72.0f, 48.0f}, PLATFORM_COLOR},
};

// GPU particle showcase, one of each kind of effect (assets/particles). An
// emitter is placed at a point, like a light; its effect file says the rest.
struct demo_emitter {
    const char* effect;
    float3      position;
};
constexpr demo_emitter DEMO_EMITTERS[] = {
    // A torch on the first ledge: flame, embers and volumetric smoke.
    {"torch_flame", {355.0f, 56.0f, 12.0f}},
    {"torch_embers", {355.0f, 60.0f, 12.0f}},
    {"torch_smoke_volume", {355.0f, 76.0f, 12.0f}},
    // The smoke chamber (docs/volumetric_smoke.md, section 13): a canister
    // on the floor between the first two ledges, so its cloud fills the gap,
    // spills over the ledges, glows with the torch and the lamp and drifts
    // in the vent's draught below.
    {"smoke_grenade", {465.0f, 8.0f, 0.0f}},
    // Sparks off the floor between the ledges, bouncing on it.
    {"sparks", {740.0f, 0.0f, 12.0f}},
    // Fireflies over the gap after the third ledge.
    {"fireflies", {1130.0f, 110.0f, 0.0f}},
    // Debris thrown up off the fourth ledge, lit and shadowed.
    {"debris", {1310.0f, 70.0f, 12.0f}},
    // A ring of wisps held in orbit by the force fields below.
    {"wisps", {1780.0f, 190.0f, 12.0f}},
};

// The wisps' fields, on force-field layer 1 (their effect listens to it): a
// vortex spins them, an attractor keeps them from drifting off.
constexpr float3               WISP_CENTRE{1780.0f, 190.0f, 12.0f};
constexpr particle_force_field WISP_VORTEX{
    .type      = force_field_type::vortex,
    .strength  = 900.0f,
    .radius    = 220.0f,
    .direction = {0.0f, 0.0f, 1.0f},
    .layer     = 1,
};
constexpr particle_force_field WISP_ATTRACTOR{
    .type     = force_field_type::attractor,
    .strength = 700.0f,
    .radius   = 260.0f,
    .layer    = 1,
};

// A draught along the floor past the second ledge, on force-field layer 2,
// which only the smoke listens to (smoke_settings::field_mask): it drifts
// the canister's cloud towards the sparks.
constexpr float3               VENT_POSITION{640.0f, 0.0f, -60.0f};
constexpr float3               VENT_SIZE{260.0f, 70.0f, 120.0f};
constexpr particle_force_field VENT_WIND{
    .type      = force_field_type::wind,
    .strength  = 40.0f,
    .direction = {1.0f, 0.15f, 0.0f},
    .layer     = 2,
};

// The level's entity types, registered once and spawned by handle.
struct demo_prefabs {
    prefab_handle floor;
    prefab_handle building;
    prefab_handle ledge;
    prefab_handle lamp;
    prefab_handle hero;
};

// The hero: the engine's player prefab plus the sprite sheet and its
// animations. Without the sheet it stays a coloured box.
prefab make_hero_prefab(assets& asset_store)
{
    prefab hero = make_player_prefab(PLAYER_SIZE, PLAYER_COLOR);

    // Resolved against the executable's directory rather than the working
    // directory, since CMake stages art/ next to the binary and the game may
    // be launched from anywhere.
    const std::string    hero_path = get_base_path() + HERO_TEXTURE_PATH;
    const texture_handle hero_texture =
        asset_store.load_texture(HERO_TEXTURE_NAME, hero_path);
    const texture_data* sheet = asset_store.get_texture(hero_texture);
    if (!sheet) {
        log_warn("Could not load hero sprite '{}'; falling back to a box",
                 hero_path.c_str());
        return hero;
    }

    sprite& frame       = prefab_set<sprite>(hero);
    frame.texture       = hero_texture;
    frame.frame_uv_size = {
        HERO_FRAME_PIXELS / static_cast<float>(sheet->width()),
        HERO_FRAME_PIXELS / static_cast<float>(sheet->height())};
    frame.size = {HERO_FRAME_PIXELS * HERO_PIXEL_SCALE,
                  HERO_FRAME_PIXELS * HERO_PIXEL_SCALE};
    prefab_set<player_animation_set>(hero)  = HERO_ANIMATIONS;
    prefab_set<sprite_animation>(hero).clip = HERO_ANIMATIONS.idle;
    return hero;
}

void register_demo_prefabs(prefab_library& library, assets& asset_store)
{
    // All of the level's scenery is drawn in the pixel-art style, so it sits
    // on the same pixel grid as the hero sprite. Building and ledge sizes and
    // colours are per instance (see spawn_scenery); these are the defaults.
    constexpr surface_material SCENERY = surface_material::pixel_art;
    add_prefab(
        library, "floor",
        make_box_prefab(FLOOR_SIZE, FLOOR_COLOR, /*solid=*/true, SCENERY));
    add_prefab(
        library, "building",
        make_box_prefab({}, BACKDROP_COLOR_DARK, /*solid=*/false, SCENERY));
    add_prefab(library, "ledge",
               make_box_prefab({}, PLATFORM_COLOR, /*solid=*/true, SCENERY));
    add_prefab(library, "lamp", make_light_prefab(LAMP_LIGHT));
    add_prefab(library, "hero", make_hero_prefab(asset_store));
}

demo_prefabs find_demo_prefabs(const prefab_library& library)
{
    return {
        .floor    = find_prefab(library, "floor"),
        .building = find_prefab(library, "building"),
        .ledge    = find_prefab(library, "ledge"),
        .lamp     = find_prefab(library, "lamp"),
        .hero     = find_prefab(library, "hero"),
    };
}

// Spawns one piece of scenery from `kind`, sized and coloured per instance.
void spawn_scenery(world& w, prefab_handle kind, const scenery_box& box)
{
    const entt::entity entity = spawn_prefab(w, kind, box.position);
    w.registry.get<transform>(entity).size   = box.size;
    w.registry.get<box_sprite>(entity).color = box.color;
}

}  // namespace

void load_demo_content(world& w, assets& asset_store)
{
    register_demo_prefabs(w.prefabs, asset_store);

    // After the textures (an effect may name one).
    const size_t effects =
        load_particle_effects(asset_store, get_particle_dir());
    log_info("Loaded {} particle effect(s) from '{}'", effects,
             get_particle_dir().c_str());
}

void spawn_demo_level(world& w, const assets& asset_store)
{
    w.bounds = LEVEL_BOUNDS;

    const demo_prefabs kinds = find_demo_prefabs(w.prefabs);
    spawn_prefab(w, kinds.floor, FLOOR_POSITION);
    for (const scenery_box& box : BACKDROP_BOXES)
        spawn_scenery(w, kinds.building, box);
    for (const scenery_box& box : PLATFORM_BOXES)
        spawn_scenery(w, kinds.ledge, box);
    spawn_prefab(w, kinds.lamp, LAMP_POSITION);
    spawn_prefab(w, kinds.hero, PLAYER_POSITION);

    // Effects that did not load are skipped, not spawned as empty emitters.
    for (const demo_emitter& emitter : DEMO_EMITTERS) {
        const particle_effect_handle effect =
            asset_store.find_particle_effect(emitter.effect);
        if (effect.valid())
            spawn_particle_emitter(w, emitter.position, effect);
        else
            log_warn("No particle effect '{}'", emitter.effect);
    }
    for (const particle_force_field& field : {WISP_VORTEX, WISP_ATTRACTOR}) {
        const entt::entity entity = w.registry.create();
        w.registry.emplace<transform>(entity, WISP_CENTRE, float3{});
        w.registry.emplace<particle_force_field>(entity, field);
    }
    const entt::entity vent = w.registry.create();
    w.registry.emplace<transform>(vent, VENT_POSITION, VENT_SIZE);
    w.registry.emplace<particle_force_field>(vent, VENT_WIND);
}

}  // namespace lumi
