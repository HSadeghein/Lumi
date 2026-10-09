// Prefabs: building one, registering it, and what spawning it produces.
#include <doctest.h>

#include "test_world.hpp"

using namespace lumi;

namespace {

// How many component pools hold `entity`: catches a spawn adding components
// the prefab does not list.
size_t component_count(const world& w, entt::entity entity)
{
    size_t count = 0;
    for (auto [id, storage] : w.registry.storage())
        if (storage.contains(entity))
            ++count;
    return count;
}

}  // namespace

TEST_CASE("prefab_set turns a component on and prefab_clear off")
{
    prefab p{};
    CHECK_FALSE(prefab_has<velocity>(p));

    prefab_set<velocity>(p).linear = {1.0f, 2.0f, 3.0f};
    CHECK(prefab_has<velocity>(p));
    CHECK(prefab_slot<velocity>(p).linear.y == 2.0f);
    CHECK_FALSE(prefab_has<transform>(p));

    prefab_clear<velocity>(p);
    CHECK_FALSE(prefab_has<velocity>(p));
}

TEST_CASE("a spawned prefab has exactly its present components")
{
    world  w;
    prefab p{};
    prefab_set<transform>(p).size   = {4.0f, 5.0f, 6.0f};
    prefab_set<box_sprite>(p).color = {0.5f, 0.25f, 0.0f, 1.0f};
    prefab_set<player_tag>(p);

    const entt::entity e = spawn_prefab(w, p, {10.0f, 20.0f, 30.0f});

    CHECK(component_count(w, e) == 3);
    REQUIRE(w.registry.all_of<transform, box_sprite, player_tag>(e));
    const transform& t = w.registry.get<transform>(e);
    CHECK(t.position.x == 10.0f);
    CHECK(t.position.z == 30.0f);
    CHECK(t.size.y == 5.0f);
    CHECK(w.registry.get<box_sprite>(e).color.y == 0.25f);
}

TEST_CASE("spawning resets runtime state the prefab carries")
{
    world  w;
    prefab p{};
    prefab_set<transform>(p);
    prefab_set<previous_transform>(p).position = {99.0f, 99.0f, 99.0f};
    prefab_set<kinematic>(p).grounded          = true;
    prefab_set<sprite_animation>(p) = {.clip = {.row = 3}, .time = 5.0f};

    const entt::entity e = spawn_prefab(w, p, {1.0f, 2.0f, 3.0f});

    CHECK(w.registry.get<previous_transform>(e).position.x == 1.0f);
    CHECK_FALSE(w.registry.get<kinematic>(e).grounded);
    // The clip is authored and kept; only its clock starts over.
    CHECK(w.registry.get<sprite_animation>(e).clip.row == 3);
    CHECK(w.registry.get<sprite_animation>(e).time == 0.0f);
}

TEST_CASE("the library finds, replaces and spawns prefabs by handle")
{
    world               w;
    const prefab_handle lamp =
        add_prefab(w.prefabs, "lamp", make_light_prefab(light{.range = 50.0f}));
    const prefab_handle box =
        add_prefab(w.prefabs, "box", make_box_prefab({1, 1, 1}, {1, 1, 1, 1}));

    CHECK(lamp.valid());
    CHECK(box.valid());
    CHECK(lamp != box);
    CHECK(find_prefab(w.prefabs, "box") == box);
    CHECK_FALSE(find_prefab(w.prefabs, "missing").valid());

    // Re-registering a name replaces in place: old handles see the new data.
    const prefab_handle again =
        add_prefab(w.prefabs, "lamp", make_light_prefab(light{.range = 80.0f}));
    CHECK(again == lamp);
    CHECK(w.prefabs.prefabs.size() == 2);

    const entt::entity e = spawn_prefab(w, lamp, {0, 0, 0});
    REQUIRE(w.registry.all_of<light>(e));
    CHECK(w.registry.get<light>(e).range == 80.0f);

    const bool none = spawn_prefab(w, prefab_handle{}, {0, 0, 0}) == entt::null;
    CHECK(none);
}

TEST_CASE("a player spawned from its prefab plays like spawn_player's")
{
    world               w;
    const prefab_handle hero = add_prefab(
        w.prefabs, "hero", make_player_prefab(test::PLAYER_SIZE, {1, 0, 0, 1}));
    w.bounds = {0.0f, 2400.0f};
    spawn_box(w, test::FLOOR_POSITION, test::FLOOR_SIZE, {1, 1, 1, 1});
    const entt::entity player = spawn_prefab(w, hero, {120.0f, 200.0f, -12.0f});

    test::run_steps(w, 120);

    CHECK(w.registry.get<kinematic>(player).grounded);
    CHECK(w.registry.get<transform>(player).position.y ==
          doctest::Approx(0.0f));
}
