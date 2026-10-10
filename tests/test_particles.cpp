// The CPU half of the GPU particles: curve and track evaluation, the spawn
// counts the simulation decides, the batches it queues and extraction hands
// the renderer, the shared random numbers and fixed point the kernels use,
// and the .particle file format. The GPU half is checked by the smoke run's
// screenshot; see docs/particles.md.
#include <doctest.h>

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "assets/assets.hpp"
#include "assets/particle_effect_io.hpp"
#include "core/particle_effect.hpp"
#include "shared/particle_math.h"
#include "sim/extract_render_list.hpp"
#include "test_world.hpp"

namespace {

lumi::particle_curve make_curve(
    std::initializer_list<std::pair<float, float>> keys)
{
    lumi::particle_curve curve;
    for (const auto& [t, v] : keys)
        curve.keys[curve.key_count++] = {t, {v, v, v, v}};
    return curve;
}

// Steps the emitter clock `steps` times and sums the spawns.
uint32_t spawned_over(const lumi::particle_emission& emission, int steps,
                      float rate_scale = 1.0f)
{
    lumi::particle_emitter_clock clock;
    uint32_t                     total = 0;
    for (int i = 0; i < steps; ++i)
        total += lumi::advance_particle_emission(emission, rate_scale,
                                                 test::STEP, clock);
    return total;
}

entt::entity spawn_emitter(lumi::world& w, const lumi::float3& position,
                           uint32_t effect)
{
    const entt::entity e = w.registry.create();
    w.registry.emplace<lumi::transform>(e, position, lumi::float3{});
    w.registry.emplace<lumi::previous_transform>(e, position);
    lumi::particle_emitter emitter;
    emitter.effect = lumi::particle_effect_handle{effect};
    w.registry.emplace<lumi::particle_emitter>(e, emitter);
    return e;
}

// `text` parsed as an effect file; fails the test (and returns the default
// effect) when it does not parse.
lumi::particle_effect parse_effect(std::string_view                   text,
                                   const lumi::particle_effect_names& names)
{
    std::string                                error;
    const std::optional<lumi::particle_effect> effect =
        lumi::read_particle_effect_text(text, names, error);
    if (!effect) {
        FAIL_CHECK(error);
        return {};
    }
    return *effect;
}

}  // namespace

TEST_CASE("a curve with no keys is the constant 1")
{
    const lumi::particle_curve curve;
    CHECK(lumi::sample_particle_curve(curve, 0.0f).x == 1.0f);
    CHECK(lumi::sample_particle_curve(curve, 0.7f).w == 1.0f);
}

TEST_CASE("a curve interpolates between keys and holds past the ends")
{
    const lumi::particle_curve curve =
        make_curve({{0.25f, 0.0f}, {0.75f, 1.0f}});
    CHECK(lumi::sample_particle_curve(curve, 0.0f).x == 0.0f);
    CHECK(lumi::sample_particle_curve(curve, 0.5f).x == doctest::Approx(0.5f));
    CHECK(lumi::sample_particle_curve(curve, 1.0f).x == 1.0f);
}

TEST_CASE("curve keys stay sorted when added and removed")
{
    lumi::particle_curve curve = make_curve({{0.0f, 0.0f}, {1.0f, 1.0f}});
    REQUIRE(lumi::add_particle_curve_key(curve, 0.5f));
    REQUIRE(curve.key_count == 3);
    CHECK(curve.keys[1].t == 0.5f);
    // A new key takes the value the curve already had there.
    CHECK(curve.keys[1].value.x == doctest::Approx(0.5f));
    lumi::remove_particle_curve_key(curve, 0);
    CHECK(curve.key_count == 2);
    CHECK(curve.keys[0].t == 0.5f);
}

TEST_CASE("a track is a random range times a curve chosen between two")
{
    lumi::particle_track track;
    track.min                   = 2.0f;
    track.max                   = 4.0f;
    track.curve                 = make_curve({{0.0f, 1.0f}, {1.0f, 0.0f}});
    track.curve_b               = make_curve({{0.0f, 1.0f}, {1.0f, 1.0f}});
    track.random_between_curves = true;

    // r1 picks 3 in [2, 4]; at t = 0.5 the curves are 0.5 and 1, r2 halfway.
    CHECK(lumi::evaluate_particle_track(track, 0.5f, 0.5f, 0.5f) ==
          doctest::Approx(3.0f * 0.75f));
    // The kernels' formula agrees with the CPU one.
    CHECK(particle_track_value(2.0f, 4.0f, 0.5f, 1.0f, float2{0.5f, 0.5f}) ==
          doctest::Approx(3.0f * 0.75f));
    CHECK(lumi::evaluate_particle_track(lumi::constant_track(7.0f), 0.3f, 0.9f,
                                        0.1f) == 7.0f);
}

TEST_CASE("particle random numbers repeat, stay in range and differ by stream")
{
    const uint32_t seed = particle_seed(1234u, 56u);
    CHECK(particle_seed(1234u, 56u) == seed);
    CHECK(particle_seed(1234u, 57u) != seed);

    float sum = 0.0f;
    for (uint32_t stream = 0; stream < 1000; ++stream) {
        const float r = particle_random(seed, stream);
        CHECK(r >= 0.0f);
        CHECK(r < 1.0f);
        sum += r;
    }
    // Roughly uniform: the mean of 1000 draws is near a half.
    CHECK(sum / 1000.0f == doctest::Approx(0.5f).epsilon(0.1));
    CHECK(particle_random(seed, 0u) != particle_random(seed, 1u));
}

TEST_CASE("light fixed point sums are the same in any order")
{
    const float values[] = {0.37f, 2.5f, 0.004f, 11.25f, 0.5f};
    uint32_t    forward  = 0;
    uint32_t    backward = 0;
    for (int i = 0; i < 5; ++i) {
        forward +=
            particle_light_fixed(values[i], PARTICLE_LIGHT_RADIANCE_SCALE);
        backward +=
            particle_light_fixed(values[4 - i], PARTICLE_LIGHT_RADIANCE_SCALE);
    }
    CHECK(forward == backward);
    CHECK(particle_light_fixed(1.0f, PARTICLE_LIGHT_RADIANCE_SCALE) == 256u);
    CHECK(particle_light_fixed(-3.0f, PARTICLE_LIGHT_RADIANCE_SCALE) == 0u);
}

TEST_CASE("a steady rate spawns exactly rate x seconds")
{
    lumi::particle_emission emission;
    emission.rate = 30.0f;
    CHECK(spawned_over(emission, 60) == 30);
    CHECK(spawned_over(emission, 120) == 60);
    // Half density at half the rate scale.
    CHECK(spawned_over(emission, 60, 0.5f) == 15);
}

TEST_CASE("bursts fire at their time, their cycles, their interval")
{
    lumi::particle_emission emission;
    emission.rate        = 0.0f;
    emission.burst_count = 1;
    emission.bursts[0]   = {
        .time = 0.0f, .count = 10, .cycles = 3, .interval = 0.25f};
    // Three fires over the first second, then no more.
    CHECK(spawned_over(emission, 60) == 30);
    CHECK(spawned_over(emission, 120) == 30);
}

TEST_CASE("a looping cycle repeats its bursts; a one-shot stops")
{
    lumi::particle_emission emission;
    emission.rate        = 0.0f;
    emission.duration    = 0.5f;
    emission.burst_count = 1;
    emission.bursts[0]   = {.time = 0.1f, .count = 4, .cycles = 1};

    emission.looping = true;
    CHECK(spawned_over(emission, 60) == 8);  // two cycles in a second

    emission.looping = false;
    CHECK(spawned_over(emission, 60) == 4);
}

TEST_CASE("emitters queue one batch per step with consecutive serials")
{
    lumi::world w;
    w.particle_emissions[0].rate = 120.0f;  // 2 per step
    spawn_emitter(w, {10.0f, 20.0f, 0.0f}, 0);

    test::run_steps(w, 3);
    REQUIRE(w.particle_spawn_count == 3);
    CHECK(w.particle_steps == 3);
    for (uint32_t i = 0; i < 3; ++i) {
        CHECK(w.particle_spawns[i].count == 2);
        CHECK(w.particle_spawns[i].serial == 2 * i);
        CHECK(w.particle_spawns[i].step == i);
    }

    lumi::render_list list;
    lumi::extract_particles(w, 1.0f, list);
    REQUIRE(list.particle_spawns.size() == 3);
    // The first step's batch has lived two more steps by the frame's end.
    CHECK(list.particle_spawns[0].seconds_to_frame_end ==
          doctest::Approx(2.0f * test::STEP));
    CHECK(list.particle_spawns[2].seconds_to_frame_end == 0.0f);
    CHECK(list.particle_seconds == doctest::Approx(3.0f * test::STEP));

    lumi::clear_particle_spawns(w);
    CHECK(w.particle_spawn_count == 0);
    CHECK(w.particle_seconds == 0.0f);
}

TEST_CASE("a moving emitter's batch spans its path through the step")
{
    lumi::world w;
    // Moving entities are kept inside the bounds, which default to nothing.
    w.bounds                     = {0.0f, 1000.0f};
    w.particle_emissions[0].rate = 60.0f;
    const entt::entity e         = spawn_emitter(w, {0.0f, 0.0f, 0.0f}, 0);
    w.registry.emplace<lumi::velocity>(e, lumi::float3{60.0f, 0.0f, 0.0f});

    test::run_steps(w, 1);
    REQUIRE(w.particle_spawn_count == 1);
    CHECK(w.particle_spawns[0].from.x == 0.0f);
    CHECK(w.particle_spawns[0].to.x == doctest::Approx(1.0f));

    lumi::render_list list;
    lumi::extract_particles(w, 1.0f, list);
    CHECK(list.particle_spawns[0].velocity.x == doctest::Approx(60.0f));
}

TEST_CASE("disabled emitters and unloaded effects spawn nothing")
{
    lumi::world w;
    w.particle_emissions[0].rate                      = 600.0f;
    const entt::entity e                              = spawn_emitter(w, {}, 0);
    w.registry.get<lumi::particle_emitter>(e).enabled = false;
    spawn_emitter(w, {}, lumi::MAX_PARTICLE_EFFECTS + 1);

    test::run_steps(w, 5);
    CHECK(w.particle_spawn_count == 0);
}

TEST_CASE("force fields and emitter lights are extracted")
{
    lumi::world        w;
    const entt::entity field = w.registry.create();
    w.registry.emplace<lumi::transform>(field, lumi::float3{0, 0, 0},
                                        lumi::float3{10, 20, 30});
    lumi::particle_force_field f;
    f.type      = lumi::force_field_type::wind;
    f.direction = {2.0f, 0.0f, 0.0f};
    w.registry.emplace<lumi::particle_force_field>(field, f);

    w.particle_emissions[0].light.enabled   = true;
    w.particle_emissions[0].light.intensity = 3.0f;
    spawn_emitter(w, {100.0f, 0.0f, 0.0f}, 0);

    lumi::render_list list;
    lumi::extract_particles(w, 1.0f, list);
    REQUIRE(list.force_fields.size() == 1);
    CHECK(list.force_fields[0].type == lumi::force_field_type::wind);
    CHECK(list.force_fields[0].direction.x == doctest::Approx(1.0f));
    CHECK(list.force_fields[0].box_max.z == 30.0f);
    REQUIRE(list.lights.size() == 1);
    CHECK(list.lights[0].position.x == 100.0f);
    CHECK(list.lights[0].intensity == doctest::Approx(3.0f));
}

TEST_CASE("an effect survives a round trip through its file format")
{
    lumi::particle_effect effect;
    effect.emission.rate        = 12.5f;
    effect.emission.burst_count = 2;
    effect.emission.bursts[0]   = {0.0f, 30, 1, 0.5f};
    effect.emission.bursts[1]   = {0.25f, 5, 0, 0.1f};
    effect.shape                = lumi::particle_shape::rect_edge;
    effect.blend                = lumi::particle_blend::alpha;
    effect.size                 = {2.0f, 6.0f};
    effect.size.curve = make_curve({{0.0f, 0.0f}, {0.3f, 1.0f}, {1.0f, 0.0f}});
    effect.size.curve_b               = make_curve({{0.0f, 1.0f}});
    effect.size.random_between_curves = true;
    effect.color.gradient.key_count   = 2;
    effect.color.gradient.keys[0]     = {0.0f, {1.0f, 0.5f, 0.25f, 1.0f}};
    effect.color.gradient.keys[1]     = {1.0f, {0.0f, 0.0f, 0.0f, 0.0f}};
    effect.on_death                   = {lumi::particle_effect_handle{1}, 7};

    const std::string                 effects[] = {"self", "child"};
    const lumi::particle_effect_names names{{}, effects};
    const std::string text = lumi::write_particle_effect_text(effect, names);

    const lumi::particle_effect back = parse_effect(text, names);
    CHECK(lumi::write_particle_effect_text(back, names) == text);
    CHECK(back.emission.burst_count == 2);
    CHECK(back.size.curve.key_count == 3);
    CHECK(back.size.random_between_curves);
    CHECK(back.on_death.effect.index == 1);
    CHECK(back.on_death.count == 7);
    CHECK(back.shape == lumi::particle_shape::rect_edge);
}

TEST_CASE("a range given one value is exactly that value")
{
    const lumi::particle_effect effect =
        parse_effect("lifetime = 3\nspeed = 0\n", {});
    CHECK(effect.lifetime.x == 3.0f);
    CHECK(effect.lifetime.y == 3.0f);
    CHECK(effect.speed.y == 0.0f);
}

TEST_CASE("a bad effect file names its line")
{
    std::string error;
    CHECK_FALSE(lumi::read_particle_effect_text("lifetime = 1 2\nsize = big\n",
                                                {}, error));
    CHECK(error.find("line 2") != std::string::npos);
    CHECK_FALSE(
        lumi::read_particle_effect_text("no_such_field = 1\n", {}, error));
}

TEST_CASE("every shipped particle effect loads")
{
    const std::filesystem::path dir   = LUMI_PARTICLE_SOURCE_DIR;
    size_t                      files = 0;
    for (const auto& entry : std::filesystem::directory_iterator(dir))
        files += entry.path().extension() == lumi::PARTICLE_EFFECT_EXTENSION;

    lumi::assets store;
    CHECK(lumi::load_particle_effects(store, dir) == files);
    CHECK(store.particle_effect_count() == files);
}
