// Scene files and the editor building blocks under them: capturing an
// entity as a prefab, applying one back, the world hash that notices edits,
// undo history, the scene text format and the scenes shipped in assets/.
#include <doctest.h>

#include <filesystem>
#include <string>
#include <vector>

#include "sim/edit_history.hpp"
#include "sim/scene_io.hpp"
#include "sim/world_snapshot.hpp"
#include "test_world.hpp"

using namespace lumi;

namespace {

// One texture ("hero") and one particle effect ("sparks"), and the prefabs
// registered in `w`.
prefab_asset_names test_names(const world& w)
{
    static const std::string TEXTURE_NAMES[] = {"hero"};
    static const std::string EFFECT_NAMES[]  = {"sparks"};
    return {TEXTURE_NAMES, {}, EFFECT_NAMES, w.prefabs.names};
}

// A small level touching every kind of block a scene file has: a floor, a
// player with a sprite, a standalone light, an emitter, and a box spawned
// from a registered prefab.
void make_scene_world(world& w)
{
    test::make_level(w, {120.0f, 0.0f, -12.0f});
    w.environment.sun.azimuth_degrees = 12.5f;
    w.environment.sun.cast_shadows    = false;
    w.environment.sky.zenith          = {0.1f, 0.2f, 0.3f};

    const auto player = w.registry.view<player_tag>().front();
    set_sprite(w, player, sprite{.texture = texture_handle{0}, .flip_x = true});

    spawn_light(w, {400.0f, 120.0f, 80.0f}, light{.range = 250.0f});
    spawn_particle_emitter(w, {300.0f, 10.0f, 0.0f}, particle_effect_handle{0});

    const prefab_handle crate =
        add_prefab(w.prefabs, "props/crate",
                   make_box_prefab({40, 40, 40}, {0.55f, 0.4f, 0.25f, 1}));
    spawn_prefab(w, crate, {500.0f, 0.0f, -12.0f});
}

}  // namespace

TEST_CASE("spawning by handle links the entity to its prefab")
{
    world               w;
    const prefab_handle box =
        add_prefab(w.prefabs, "box", make_box_prefab({1, 1, 1}, {1, 1, 1, 1}));
    const entt::entity linked = spawn_prefab(w, box, {0, 0, 0});
    const entt::entity loose =
        spawn_prefab(w, make_box_prefab({1, 1, 1}, {1, 1, 1, 1}), {0, 0, 0});

    REQUIRE(w.registry.all_of<prefab_link>(linked));
    CHECK(w.registry.get<prefab_link>(linked).prefab == box);
    CHECK_FALSE(w.registry.all_of<prefab_link>(loose));
}

TEST_CASE("a captured entity spawns an identical copy")
{
    world      w;
    const auto player = test::make_level(w, {100.0f, 200.0f, -12.0f});
    w.registry.get<player_movement>(player).jump_speed = 333.0f;

    const prefab       p    = capture_entity(w, player);
    const entt::entity copy = spawn_prefab(w, p, {300.0f, 200.0f, -12.0f});

    CHECK(capture_entity(w, copy).present == p.present);
    CHECK(w.registry.all_of<player_tag, collider, kinematic>(copy));
    CHECK(w.registry.get<player_movement>(copy).jump_speed == 333.0f);
    CHECK(w.registry.get<transform>(copy).position.x == 300.0f);
    CHECK(w.registry.get<transform>(copy).size.y ==
          w.registry.get<transform>(player).size.y);
}

TEST_CASE("apply_prefab adds, replaces and removes components")
{
    world              w;
    const entt::entity e =
        spawn_box(w, {5, 6, 7}, {10, 10, 10}, {1, 1, 1, 1}, /*solid=*/true);

    prefab p = capture_entity(w, e);
    prefab_clear<collider>(p);
    prefab_set<light>(p).range      = 42.0f;
    prefab_set<box_sprite>(p).color = {0, 1, 0, 1};
    apply_prefab(w, e, p);

    CHECK_FALSE(w.registry.all_of<collider>(e));
    REQUIRE(w.registry.all_of<light>(e));
    CHECK(w.registry.get<light>(e).range == 42.0f);
    CHECK(w.registry.get<box_sprite>(e).color.y == 1.0f);
    // Captured, so the position came along unchanged.
    CHECK(w.registry.get<transform>(e).position.y == 6.0f);
}

TEST_CASE("the world hash follows edits and ignores runtime state")
{
    world w;
    make_scene_world(w);
    const uint64_t before = hash_world(w);
    CHECK(hash_world(w) == before);

    SUBCASE("moving an entity changes it")
    {
        const auto player = w.registry.view<player_tag>().front();
        w.registry.get<transform>(player).position.x += 1.0f;
        CHECK(hash_world(w) != before);
    }
    SUBCASE("an authored field changes it")
    {
        for (auto [entity, l] : w.registry.view<light>().each())
            l.intensity = 3.0f;
        CHECK(hash_world(w) != before);
    }
    SUBCASE("removing a tag changes it")
    {
        const auto player = w.registry.view<player_tag>().front();
        w.registry.remove<player_tag>(player);
        CHECK(hash_world(w) != before);
    }
    SUBCASE("the environment changes it")
    {
        w.environment.sun.cast_shadows = true;
        CHECK(hash_world(w) != before);
    }
    SUBCASE("runtime state does not")
    {
        for (auto [entity, previous] :
             w.registry.view<previous_transform>().each())
            previous.position.x += 50.0f;
        for (auto [entity, emitter] :
             w.registry.view<particle_emitter>().each()) {
            emitter.spawned += 10;
            emitter.clock.time += 1.0f;
        }
        CHECK(hash_world(w) == before);
    }
}

TEST_CASE("a scene survives a round trip through its file format")
{
    world w;
    make_scene_world(w);
    const prefab_asset_names names = test_names(w);

    const std::string text = write_scene_text(capture_scene(w), names);
    std::string       error;
    const std::optional<scene_data> read = read_scene_text(text, names, error);
    INFO(error);
    REQUIRE(read.has_value());

    world loaded;
    loaded.prefabs = w.prefabs;
    load_scene(loaded, *read);

    CHECK(hash_world(loaded) == hash_world(w));
    CHECK(loaded.registry.view<transform>().size() ==
          w.registry.view<transform>().size());
    // Saving what was loaded writes the same file.
    CHECK(write_scene_text(capture_scene(loaded), names) == text);

    const auto crate  = find_prefab(loaded.prefabs, "props/crate");
    size_t     linked = 0;
    for (const auto& [entity, link] :
         loaded.registry.view<prefab_link>().each())
        linked += link.prefab == crate ? 1 : 0;
    CHECK(linked == 1);
}

TEST_CASE("a loaded scene plays like the level it was saved from")
{
    world w;
    test::make_level(w, {120.0f, 200.0f, -12.0f});
    world loaded;
    load_scene(loaded, capture_scene(w));

    test::run_steps(w, 60);
    test::run_steps(loaded, 60);
    CHECK(hash_world(loaded) == hash_world(w));
}

TEST_CASE("a scene naming a missing prefab still loads, unlinked")
{
    world             w;
    const std::string text =
        "entity\n    position = 1 2 3\nprefab_link\n    prefab = gone\n"
        "transform\n    size = 4 4 4\n";
    std::string                     error;
    const std::optional<scene_data> read =
        read_scene_text(text, test_names(w), error);
    INFO(error);
    REQUIRE(read.has_value());
    const scene_data& scene = *read;
    REQUIRE(scene.entities.size() == 1);
    CHECK(scene.entities[0].position.z == 3.0f);
    CHECK_FALSE(scene.entities[0].components.prefab_link_value.prefab.valid());
}

TEST_CASE("scene file errors name the line and the problem")
{
    world w;
    auto  error_of = [&](std::string_view text) {
        std::string error;
        CHECK_FALSE(read_scene_text(text, test_names(w), error).has_value());
        return error;
    };
    CHECK(error_of("transform\n").find("before any entity") !=
          std::string::npos);
    CHECK(error_of("entity\nlevle\n").find("line 2") != std::string::npos);
    CHECK(error_of("level\n  min_y = 0\n").find("no field") !=
          std::string::npos);
    CHECK(error_of("position = 1 2 3\n").find("before any block") !=
          std::string::npos);
    CHECK(error_of("entity\n  position = 1 2\n").find("entity.position") !=
          std::string::npos);
}

TEST_CASE("edit history records an edit once the editor is idle")
{
    world w;
    make_scene_world(w);
    edit_history history;
    history.reset(w);
    const auto player = w.registry.view<player_tag>().front();

    // Mid-drag nothing is recorded; letting go records the drag as one step.
    w.registry.get<transform>(player).position.x = 200.0f;
    CHECK_FALSE(history.track(w, /*idle=*/false));
    w.registry.get<transform>(player).position.x = 250.0f;
    CHECK(history.track(w, /*idle=*/true));
    CHECK_FALSE(history.track(w, /*idle=*/true));
    CHECK(history.can_undo());
    CHECK(history.modified());

    REQUIRE(history.undo(w));
    const auto restored = w.registry.view<player_tag>().front();
    CHECK(w.registry.get<transform>(restored).position.x == 120.0f);
    CHECK_FALSE(history.modified());
    CHECK(history.can_redo());

    REQUIRE(history.redo(w));
    CHECK(w.registry.get<transform>(w.registry.view<player_tag>().front())
              .position.x == 250.0f);
    CHECK(history.modified());
}

TEST_CASE("edit history: deleting undoes, rebasing is not an edit")
{
    world w;
    make_scene_world(w);
    edit_history history;
    history.reset(w);
    const size_t lights = w.registry.view<light>().size();

    w.registry.destroy(w.registry.view<light>().front());
    CHECK(history.track(w, true));
    REQUIRE(history.undo(w));
    CHECK(w.registry.view<light>().size() == lights);

    // Playing moves things; taking that in is neither a step nor unsaved.
    test::run_steps(w, 30);
    history.rebase(w);
    CHECK_FALSE(history.track(w, true));
    CHECK_FALSE(history.modified());
}

TEST_CASE("edit history: an edit after undoing past the save stays unsaved")
{
    world w;
    make_scene_world(w);
    edit_history history;
    history.reset(w);
    const auto player = w.registry.view<player_tag>().front();

    w.registry.get<transform>(player).position.y = 10.0f;
    history.track(w, true);
    history.mark_saved();
    REQUIRE(history.undo(w));
    CHECK(history.modified());

    // A different edit: the saved state can no longer be reached by redo.
    const auto again = w.registry.view<player_tag>().front();
    w.registry.get<transform>(again).position.y = 20.0f;
    history.track(w, true);
    CHECK_FALSE(history.can_redo());
    REQUIRE(history.undo(w));
    CHECK(history.modified());
}

TEST_CASE("every scene shipped in assets/scenes loads")
{
    namespace fs        = std::filesystem;
    const fs::path root = LUMI_SCENE_SOURCE_DIR;
    REQUIRE(fs::is_directory(root));

    // Named like the game names them: the hero sheet, and each effect file.
    static const std::string TEXTURE_NAMES[] = {"hero"};
    std::vector<std::string> effects;
    for (const auto& item : fs::directory_iterator(LUMI_PARTICLE_SOURCE_DIR))
        if (item.path().extension() == ".particle")
            effects.push_back(item.path().stem().string());
    world w;
    load_prefab_folder(w.prefabs, LUMI_PREFAB_SOURCE_DIR,
                       {TEXTURE_NAMES, {}, effects, {}});
    const prefab_asset_names names{TEXTURE_NAMES, {}, effects, w.prefabs.names};

    for (const auto& item : fs::directory_iterator(root)) {
        if (item.path().extension() != SCENE_EXTENSION)
            continue;
        std::string                     error;
        const std::optional<scene_data> scene =
            load_scene_file(item.path(), names, error);
        INFO(error);
        REQUIRE(scene.has_value());
        const scene_data& loaded = *scene;
        load_scene(w, loaded);
        CHECK(w.registry.view<transform>().size() == loaded.entities.size());
    }
}
