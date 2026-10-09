// Play mode's undo: a snapshot taken at Play restores the world at Stop.
#include <doctest.h>

#include "sim/world_snapshot.hpp"
#include "test_world.hpp"

using namespace lumi;

TEST_CASE("restore_world undoes what play did to existing entities")
{
    world          w;
    const auto     player = test::make_level(w, {100.0f, 200.0f, 0.0f});
    world_snapshot snapshot;
    capture_world(w, snapshot);

    test::run_steps(w, 90);
    REQUIRE(w.registry.get<transform>(player).position.y < 200.0f);

    restore_world(w, snapshot);

    // Entities keep their ids when the registry allows it; otherwise find the
    // player by its tag.
    const auto restored = w.registry.view<player_tag>().front();
    REQUIRE((restored != entt::null));
    const transform& t = w.registry.get<transform>(restored);
    CHECK(t.position.x == 100.0f);
    CHECK(t.position.y == 200.0f);
    CHECK(w.registry.get<velocity>(restored).linear.y == 0.0f);
}

TEST_CASE("restore_world removes entities spawned during play")
{
    world w;
    test::make_level(w, {100.0f, 0.0f, 0.0f});
    const size_t   before = w.registry.view<transform>().size();
    world_snapshot snapshot;
    capture_world(w, snapshot);

    spawn_box(w, {0.0f, 0.0f, 0.0f}, {10.0f, 10.0f, 10.0f}, {1, 1, 1, 1});
    REQUIRE(w.registry.view<transform>().size() == before + 1);

    restore_world(w, snapshot);
    CHECK(w.registry.view<transform>().size() == before);
}

TEST_CASE("restore_world brings back entities destroyed during play")
{
    world      w;
    const auto level_box = spawn_box(w, {0, 0, 0}, {10, 10, 10}, {1, 1, 1, 1});
    world_snapshot snapshot;
    capture_world(w, snapshot);

    w.registry.destroy(level_box);
    REQUIRE(w.registry.view<transform>().empty());

    restore_world(w, snapshot);
    CHECK(w.registry.view<transform>().size() == 1);
}

TEST_CASE("restore_world keeps tags and clears the destroy queue")
{
    world          w;
    const auto     player = test::make_level(w, {100.0f, 0.0f, 0.0f});
    world_snapshot snapshot;
    capture_world(w, snapshot);

    queue_destroy(w, player);
    REQUIRE(w.pending_destroy_count == 1);

    restore_world(w, snapshot);
    CHECK(w.pending_destroy_count == 0);
    CHECK(w.registry.view<player_tag>().size() == 1);
}
