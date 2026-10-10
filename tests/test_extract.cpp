#include <doctest.h>

#include "sim/extract_render_list.hpp"
#include "test_world.hpp"

using namespace lumi;

TEST_CASE("extraction emits one box per drawable and focuses the player")
{
    world w;
    test::make_level(w, {120.0f, 0.0f, -12.0f});

    render_list list;
    extract_render_list(w.registry, w.bounds, w.environment, 1.0f, list);

    CHECK(list.boxes.size() == 2);  // floor + player
    CHECK(list.sprites.empty());
    CHECK(list.meshes.empty());
    CHECK(list.focus.target.x ==
          doctest::Approx(120.0f + test::PLAYER_SIZE.x * 0.5f));
    CHECK(list.focus.pan_max_x == 2400.0f);
}

TEST_CASE("extraction interpolates between the last two steps")
{
    world              w;
    const entt::entity e =
        spawn_box(w, {10.0f, 0.0f, 0.0f}, {1, 1, 1}, {1, 1, 1, 1}, false);
    w.registry.get<previous_transform>(e).position = {0.0f, 0.0f, 0.0f};

    render_list list;
    extract_render_list(w.registry, w.bounds, w.environment, 0.25f, list);

    REQUIRE(list.boxes.size() == 1);
    CHECK(list.boxes[0].min.x == doctest::Approx(2.5f));
}

TEST_CASE("a sprite with a texture is drawn as a sprite, not a box")
{
    world              w;
    const entt::entity e = spawn_box(w, {0, 0, 0}, {1, 1, 1}, {0.5f, 0, 0, 1});
    sprite             s{};
    s.texture = texture_handle{0};
    set_sprite(w, e, s);

    render_list list;
    extract_render_list(w.registry, w.bounds, w.environment, 1.0f, list);

    CHECK(list.boxes.empty());
    REQUIRE(list.sprites.size() == 1);
    CHECK(list.sprites[0].fallback_color.x == 0.5f);
}

TEST_CASE("re-extracting lighting replaces the lights instead of adding")
{
    world w;
    spawn_light(w, {0, 0, 0}, light{});
    spawn_light(w, {10, 0, 0}, light{});

    render_list list;
    extract_render_list(w.registry, w.bounds, w.environment, 1.0f, list);
    REQUIRE(list.lights.size() == 2);

    // What the app does after the light editor has run.
    extract_lighting(w.registry, w.environment, 1.0f, list);
    CHECK(list.lights.size() == 2);
}

TEST_CASE("the sun's angles become the direction its light travels")
{
    sun_light sun;
    sun.elevation_degrees = 90.0f;
    float3 d              = sun_direction(sun);
    CHECK(d.y == doctest::Approx(-1.0f));

    // On the horizon in front of the play plane (+z): the light travels -z.
    sun.azimuth_degrees   = 0.0f;
    sun.elevation_degrees = 0.0f;
    d                     = sun_direction(sun);
    CHECK(d.z == doctest::Approx(-1.0f));
    CHECK(d.x == doctest::Approx(0.0f));

    // Standing to the right (+x), half way up: travels left and down.
    sun.azimuth_degrees   = 90.0f;
    sun.elevation_degrees = 45.0f;
    d                     = sun_direction(sun);
    CHECK(d.x < 0.0f);
    CHECK(d.y < 0.0f);
    CHECK(d.length() == doctest::Approx(1.0f));
}

TEST_CASE("extraction carries the sun and sky into the render list")
{
    world w;
    w.environment.sun.intensity    = 2.5f;
    w.environment.sun.cast_shadows = false;
    w.environment.sky.zenith       = {0.1f, 0.2f, 0.3f};

    render_list list;
    extract_render_list(w.registry, w.bounds, w.environment, 1.0f, list);

    CHECK(list.environment.sun_intensity == 2.5f);
    CHECK_FALSE(list.environment.sun_casts_shadow);
    CHECK(list.environment.sky_zenith.z == 0.3f);
    CHECK(list.environment.sun_direction.x ==
          doctest::Approx(sun_direction(w.environment.sun).x));
}

TEST_CASE("removing the light from a standalone light destroys it")
{
    world              w;
    const entt::entity lamp   = spawn_light(w, {0, 0, 0}, light{});
    const entt::entity player = test::make_level(w, {0, 0, 0});
    set_light(w, player, light{});

    remove_light(w, lamp);
    remove_light(w, player);

    CHECK_FALSE(w.registry.valid(lamp));
    CHECK(w.registry.valid(player));
    CHECK_FALSE(w.registry.all_of<light>(player));
}
