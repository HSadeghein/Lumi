#include <doctest.h>

#include <algorithm>
#include <string>

#include "test_world.hpp"

using namespace lumi;

TEST_CASE("a dropped player lands on the floor and is grounded")
{
    world              w;
    const entt::entity player = test::make_level(w, {120.0f, 336.0f, -12.0f});

    test::run_steps(w, 120);

    const auto& t = w.registry.get<transform>(player);
    CHECK(t.position.y == doctest::Approx(0.0f).epsilon(0.001));
    CHECK(w.registry.get<kinematic>(player).grounded);
    CHECK(w.registry.get<velocity>(player).linear.y == 0.0f);
}

TEST_CASE("a jump peaks near jump_speed^2 / (2 * gravity)")
{
    world              w;
    const entt::entity player = test::make_level(w, {120.0f, 0.0f, -12.0f});
    test::run_steps(w, 2);  // settle onto the floor
    REQUIRE(w.registry.get<kinematic>(player).grounded);

    const input::action_frame jump = test::jumping();
    simulate(w, jump, test::STEP);

    float apex = 0.0f;
    for (int i = 0; i < 120; ++i) {
        test::run_steps(w, 1);
        apex = std::max(apex, w.registry.get<transform>(player).position.y);
    }

    const player_movement& movement = w.registry.get<player_movement>(player);
    const float            ideal =
        movement.jump_speed * movement.jump_speed / (2.0f * movement.gravity);
    // Semi-implicit Euler at 60 Hz lands slightly under the analytic apex.
    CHECK(apex < ideal);
    CHECK(apex > ideal * 0.9f);
    CHECK(w.registry.get<kinematic>(player).grounded);  // and came back down
}

TEST_CASE("jump is ignored while airborne")
{
    world              w;
    const entt::entity player = test::make_level(w, {120.0f, 300.0f, -12.0f});

    const input::action_frame jump = test::jumping();
    simulate(w, jump, test::STEP);

    CHECK(w.registry.get<velocity>(player).linear.y < 0.0f);
}

TEST_CASE("movement input sets horizontal speed")
{
    world              w;
    const entt::entity player = test::make_level(w, {120.0f, 0.0f, -12.0f});

    const input::action_frame right = test::moving(1.0f);
    test::run_steps(w, 60, right);

    const float speed = w.registry.get<player_movement>(player).move_speed;
    CHECK(w.registry.get<transform>(player).position.x ==
          doctest::Approx(120.0f + speed).epsilon(0.01));
}

TEST_CASE("the player is kept inside the level's horizontal bounds")
{
    world              w;
    const entt::entity player = test::make_level(w, {5.0f, 0.0f, -12.0f});

    const input::action_frame left = test::moving(-1.0f);
    test::run_steps(w, 30, left);
    CHECK(w.registry.get<transform>(player).position.x == 0.0f);

    w.registry.get<transform>(player).position.x = 2390.0f;
    const input::action_frame right              = test::moving(1.0f);
    test::run_steps(w, 30, right);
    CHECK(w.registry.get<transform>(player).position.x ==
          2400.0f - test::PLAYER_SIZE.x);
}

TEST_CASE("a solid ledge blocks horizontal movement")
{
    world              w;
    const entt::entity player = test::make_level(w, {100.0f, 0.0f, -12.0f});
    // Taller than a jump, directly to the player's right.
    spawn_box(w, {200.0f, 0.0f, -12.0f}, {50.0f, 200.0f, 48.0f}, {1, 1, 1, 1});

    const input::action_frame right = test::moving(1.0f);
    test::run_steps(w, 120, right);

    CHECK(w.registry.get<transform>(player).position.x ==
          doctest::Approx(200.0f - test::PLAYER_SIZE.x));
}

TEST_CASE("snapshot_previous records the pre-step position")
{
    world              w;
    const entt::entity player = test::make_level(w, {120.0f, 300.0f, -12.0f});

    test::run_steps(w, 1);
    const float before = w.registry.get<transform>(player).position.y;
    test::run_steps(w, 1);

    CHECK(w.registry.get<previous_transform>(player).position.y == before);
    CHECK(w.registry.get<transform>(player).position.y < before);
}

TEST_CASE("queued destruction happens at the end of the step")
{
    world              w;
    const entt::entity box =
        spawn_box(w, {0, 0, 0}, {1, 1, 1}, {1, 1, 1, 1}, /*solid=*/false);

    REQUIRE(queue_destroy(w, box));
    REQUIRE(queue_destroy(w, box));  // twice is harmless
    CHECK(w.registry.valid(box));

    test::run_steps(w, 1);
    CHECK_FALSE(w.registry.valid(box));
    CHECK(w.pending_destroy_count == 0);
}

TEST_CASE("the destroy queue refuses entries past its capacity")
{
    world w;
    for (uint32_t i = 0; i < MAX_PENDING_DESTROYS; ++i)
        REQUIRE(queue_destroy(w, w.registry.create()));
    CHECK_FALSE(queue_destroy(w, w.registry.create()));
}

TEST_CASE("sprite animation loops through its clip")
{
    world              w;
    const entt::entity e = w.registry.create();
    w.registry.emplace<sprite>(e);
    sprite_clip clip{
        .row = 2, .first_column = 1, .frame_count = 4, .fps = 10.0f};
    w.registry.emplace<sprite_animation>(e, sprite_animation{clip});

    test::run_steps(w, 6);  // 0.1 s: one frame in
    CHECK(w.registry.get<sprite>(e).column == 2);
    CHECK(w.registry.get<sprite>(e).row == 2);

    test::run_steps(w, 24);  // 0.5 s total: wrapped round to frame 1
    CHECK(w.registry.get<sprite>(e).column == 2);
}

TEST_CASE("the schedule lists every system once, snapshot first")
{
    const auto schedule = sim_schedule();
    REQUIRE(!schedule.empty());
    CHECK(std::string(schedule[0].name) == "snapshot_previous");
    for (size_t i = 0; i < schedule.size(); ++i)
        for (size_t j = i + 1; j < schedule.size(); ++j)
            CHECK(schedule[i].run != schedule[j].run);
}
