// The CPU half of the volumetric smoke: where the domain sits and how it
// shifts, the lighting maths the kernels share (phase, octaves, powder, the
// bounce), the brush fixed point, the effect fields, and what the simulation
// hands the renderer - obstacles, impulses, shot tunnels. The GPU half is
// checked by screenshots; see docs/volumetric_smoke.md, section 13.
#include <doctest.h>

#include <optional>
#include <string>
#include <vector>

#include "assets/particle_effect_io.hpp"
#include "core/particle_effect.hpp"
#include "core/smoke_domain.hpp"
#include "shared/smoke_constants.h"
#include "shared/smoke_math.h"
#include "sim/extract_render_list.hpp"
#include "test_world.hpp"

namespace {

constexpr uint32_t DIMS[3] = {192, 112, 32};

// The average of `f(cos theta)` over the whole sphere: cos theta is uniform
// in [-1, 1] for uniformly distributed directions.
template <typename F>
float sphere_average(F f)
{
    constexpr int STEPS = 20000;
    double        sum   = 0.0;
    for (int i = 0; i < STEPS; ++i) {
        const float mu = -1.0f + (static_cast<float>(i) + 0.5f) * 2.0f /
                                     static_cast<float>(STEPS);
        sum += f(mu);
    }
    return static_cast<float>(sum / STEPS);
}

}  // namespace

TEST_CASE("the smoke domain centres on the target, snapped to whole cells")
{
    const lumi::smoke_domain d =
        lumi::place_smoke_domain({1003.0f, 147.0f, 55.0f}, 0.0f, 10.0f, DIMS);
    CHECK(d.cell_size == 10.0f);
    // 1003 - 960 = 43 -> cell 4; 147 - 560 = -413 -> cell -41; z centred on 0.
    CHECK(d.cell_x == 4);
    CHECK(d.cell_y == -41);
    CHECK(d.cell_z == -16);
    CHECK(d.origin.x == 40.0f);
    CHECK(d.origin.y == -410.0f);
    CHECK(d.origin.z == -160.0f);
    const lumi::float3 extent = lumi::smoke_domain_extent(d);
    CHECK(extent.x == 1920.0f);
    CHECK(extent.z == 320.0f);
}

TEST_CASE("a pan shifts the smoke domain by whole cells")
{
    const lumi::smoke_domain a =
        lumi::place_smoke_domain({1000.0f, 150.0f, 0.0f}, 0.0f, 10.0f, DIMS);
    const lumi::smoke_domain b =
        lumi::place_smoke_domain({1036.0f, 129.0f, 0.0f}, 0.0f, 10.0f, DIMS);
    const lumi::float3 shift = lumi::smoke_domain_shift(a, b);
    CHECK(shift.x == 4.0f);
    CHECK(shift.y == -2.0f);
    CHECK(shift.z == 0.0f);
    CHECK(lumi::smoke_domains_compatible(a, b));

    // Cell i of b holds the same world as cell i + shift of a.
    const float world_b = b.origin.x + 7.0f * b.cell_size;
    const float world_a = a.origin.x + (7.0f + shift.x) * a.cell_size;
    CHECK(world_a == world_b);

    const lumi::smoke_domain c =
        lumi::place_smoke_domain({1000.0f, 150.0f, 0.0f}, 0.0f, 12.0f, DIMS);
    CHECK_FALSE(lumi::smoke_domains_compatible(a, c));
}

TEST_CASE("the smoke grid is as wide as the view plus a margin each side")
{
    // 2052 + 2 * 256 = 2564 units: 256.4 cells of 10, rounded up.
    CHECK(lumi::smoke_cells_across(2052.0f, 256.0f, 10.0f, 384) == 257);
    // Exactly whole cells need no extra one.
    CHECK(lumi::smoke_cells_across(1920.0f, 0.0f, 10.0f, 384) == 192);
    // Finer cells need more of them, up to the cap.
    CHECK(lumi::smoke_cells_across(2052.0f, 256.0f, 4.0f, 384) == 384);
    // A zero-width view still gets its margins, and never zero cells.
    CHECK(lumi::smoke_cells_across(0.0f, 256.0f, 10.0f, 384) == 52);
    CHECK(lumi::smoke_cells_across(0.0f, 0.0f, 10.0f, 384) == 1);
}

TEST_CASE("boxes are culled against the smoke domain")
{
    const lumi::smoke_domain d =
        lumi::place_smoke_domain({0.0f, 0.0f, 0.0f}, 0.0f, 10.0f, DIMS);
    CHECK(lumi::smoke_domain_overlaps(d, {-10.0f, -10.0f, -10.0f},
                                      {10.0f, 10.0f, 10.0f}));
    CHECK_FALSE(lumi::smoke_domain_overlaps(d, {0.0f, 0.0f, -400.0f},
                                            {10.0f, 10.0f, -300.0f}));
    CHECK_FALSE(lumi::smoke_domain_overlaps(d, {5000.0f, 0.0f, 0.0f},
                                            {5100.0f, 10.0f, 10.0f}));
}

TEST_CASE("smoke fades to a thousandth in about ten half-lives")
{
    CHECK(lumi::smoke_fade_seconds(2.0f, 0.5f) == doctest::Approx(2.0f));
    CHECK(lumi::smoke_fade_seconds(1.0f, 1.0f / 1000.0f) ==
          doctest::Approx(9.966f).epsilon(0.001));
    CHECK(lumi::smoke_fade_seconds(0.0f, 0.5f) == 0.0f);

    lumi::particle_effect effect;
    CHECK(lumi::particle_effect_smoke_tail(effect) == 0.0f);
    effect.blend            = lumi::particle_blend::volume;
    effect.volume.half_life = 3.0f;
    CHECK(lumi::particle_effect_smoke_tail(effect) ==
          doctest::Approx(29.9f).epsilon(0.01));
}

TEST_CASE("each phase lobe averages to one over the sphere")
{
    for (const float g : {-0.5f, 0.0f, 0.3f, 0.6f, 0.85f}) {
        CAPTURE(g);
        CHECK(sphere_average([g](float mu) { return smoke_hg(mu, g); }) ==
              doctest::Approx(1.0f).epsilon(0.01));
    }
    CHECK(sphere_average([](float mu) {
              return smoke_phase(mu, 0.6f, -0.3f, 0.2f);
          }) == doctest::Approx(1.0f).epsilon(0.01));
    // Forward scattering is brightest looking towards the light.
    CHECK(smoke_hg(1.0f, 0.6f) > smoke_hg(-1.0f, 0.6f));
    CHECK(smoke_hg(0.3f, 0.0f) == doctest::Approx(1.0f));
}

TEST_CASE("the scattering octaves add light without creating energy")
{
    const float one =
        smoke_sun_scatter(0.2f, 0.4f, 0.6f, -0.3f, 0.2f, 1u, 0.5f, 0.5f, 0.5f);
    const float three =
        smoke_sun_scatter(0.2f, 0.4f, 0.6f, -0.3f, 0.2f, 3u, 0.5f, 0.5f, 0.5f);
    CHECK(one == doctest::Approx(0.2f * smoke_phase(0.4f, 0.6f, -0.3f, 0.2f)));
    // The softer octaves let light through where one scattering would not.
    CHECK(three > one);
    // Never more than the octaves' total energy with no extinction at all.
    const float open =
        smoke_sun_scatter(1.0f, 0.4f, 0.0f, 0.0f, 0.0f, 3u, 0.5f, 0.5f, 0.5f);
    CHECK(open == doctest::Approx(1.0f + 0.5f + 0.25f));
    // Fully opaque towards the sun: still dark in every octave but the
    // softest, and never negative.
    CHECK(smoke_sun_scatter(0.0f, 0.4f, 0.6f, -0.3f, 0.2f, 3u, 0.5f, 0.5f,
                            0.5f) >= 0.0f);
}

TEST_CASE("powder only darkens, and only where the light has not gone deep")
{
    CHECK(smoke_powder(0.0f, 1.0f) == doctest::Approx(0.0f));
    CHECK(smoke_powder(10.0f, 1.0f) == doctest::Approx(1.0f));
    CHECK(smoke_powder(0.0f, 0.0f) == doctest::Approx(1.0f));
    for (int step = 0; step < 20; ++step) {
        const float p = smoke_powder(static_cast<float>(step) * 0.25f, 0.5f);
        CHECK(p >= 0.0f);
        CHECK(p <= 1.0f);
    }
}

TEST_CASE("bounced light dies out, faster in soot")
{
    // A row of smoke cells lit only at one end, bounced the way
    // smoke/light/bounce.hlsl does: each cell gets its own light plus a
    // share of its neighbours'.
    constexpr int CELLS = 32;
    const auto    run   = [](float albedo, int bounces) {
        std::vector<float> source(CELLS, 0.0f);
        source[0]                = 1.0f;
        std::vector<float> light = source;
        const float        share = smoke_bounce_share(1.5f, albedo);
        for (int b = 0; b < bounces; ++b) {
            std::vector<float> next(CELLS);
            for (int i = 0; i < CELLS; ++i) {
                float gathered = 0.0f;
                if (i > 0)
                    gathered += light[i - 1];
                if (i + 1 < CELLS)
                    gathered += light[i + 1];
                next[i] = source[i] + share * gathered;
            }
            light = next;
        }
        return light;
    };

    const std::vector<float> clean = run(0.9f, 8);
    const std::vector<float> soot  = run(0.15f, 8);
    // Each cell further from the light gets less of it.
    for (int i = 1; i < 8; ++i)
        CHECK(clean[i] < clean[i - 1]);
    // Light reaches into clean smoke, soot swallows it.
    CHECK(clean[1] > soot[1]);
    CHECK(clean[3] > 0.0f);
    // Converged: more bounces barely change anything.
    const std::vector<float> more = run(0.9f, 64);
    CHECK(more[1] == doctest::Approx(clean[1]).epsilon(0.01));
    // Absorbing smoke scatters nothing on.
    CHECK(run(0.0f, 8)[1] == 0.0f);
    CHECK(smoke_bounce_share(100.0f, 1.0f) < 1.0f / 6.0f + 1e-6f);
}

TEST_CASE("detail erodes thin smoke and leaves the core")
{
    // The core keeps its density whatever the noise says.
    CHECK(smoke_detail_density(2.0f, 1.0f, 0.8f, 0.0f) ==
          doctest::Approx(2.0f));
    // A thin edge is eaten where the noise is high.
    CHECK(smoke_detail_density(0.2f, 1.0f, 0.8f, 0.0f) <
          smoke_detail_density(0.2f, 0.0f, 0.8f, 0.0f));
    // Below the edge there is nothing: a crisp boundary.
    CHECK(smoke_detail_density(0.1f, 0.0f, 0.0f, 0.15f) == 0.0f);
    CHECK(smoke_detail_density(0.0f, 0.5f, 0.5f, 0.0f) == 0.0f);
}

TEST_CASE("soot lowers the albedo in proportion to its share")
{
    CHECK(smoke_albedo(1.0f, 0.0f, 0.9f, 0.15f) == doctest::Approx(0.9f));
    CHECK(smoke_albedo(1.0f, 1.0f, 0.9f, 0.15f) == doctest::Approx(0.15f));
    CHECK(smoke_albedo(2.0f, 1.0f, 0.9f, 0.15f) == doctest::Approx(0.525f));
    CHECK(smoke_albedo(0.0f, 0.0f, 0.9f, 0.15f) == doctest::Approx(0.9f));
}

TEST_CASE("brush fixed-point sums are the same in any order, signs included")
{
    const float values[] = {0.37f, -12.5f, 4.0f, -0.001f, -25.0f, -3.3f};
    uint32_t    forward  = 0;
    uint32_t    backward = 0;
    for (const float v : values)
        forward += static_cast<uint32_t>(
            smoke_brush_fixed(v, SMOKE_BRUSH_MOMENTUM_SCALE));
    for (int i = 5; i >= 0; --i)
        backward += static_cast<uint32_t>(
            smoke_brush_fixed(values[i], SMOKE_BRUSH_MOMENTUM_SCALE));
    CHECK(forward == backward);
    // Read back as two's complement, the sum keeps its sign.
    CHECK(static_cast<int32_t>(forward) < 0);
    CHECK(smoke_brush_fixed(-1.0f, 4096.0f) == -4096);
}

TEST_CASE("volume fields survive a round trip through the effect format")
{
    lumi::particle_effect effect;
    effect.blend                          = lumi::particle_blend::volume;
    effect.volume.density                 = {2.5f, 3.0f};
    effect.volume.density.curve.key_count = 2;
    effect.volume.density.curve.keys[0]   = {0.0f, {1.0f, 1.0f, 1.0f, 1.0f}};
    effect.volume.density.curve.keys[1]   = {1.0f, {0.0f, 0.0f, 0.0f, 0.0f}};
    effect.volume.expansion               = lumi::constant_track(2.0f);
    effect.volume.soot                    = 0.4f;
    effect.volume.half_life               = 12.0f;
    effect.volume.follow                  = 0.7f;

    const std::string text = lumi::write_particle_effect_text(effect, {});
    CHECK(text.find("blend = volume") != std::string::npos);
    CHECK(text.find("volume.density.curve") != std::string::npos);

    std::string                                error;
    const std::optional<lumi::particle_effect> parsed =
        lumi::read_particle_effect_text(text, {}, error);
    if (!parsed) {
        FAIL(error);
        return;
    }
    const lumi::particle_effect& back = *parsed;
    CHECK(back.blend == lumi::particle_blend::volume);
    CHECK(back.volume.density.min == 2.5f);
    CHECK(back.volume.density.curve.key_count == 2);
    CHECK(back.volume.expansion.max == 2.0f);
    CHECK(back.volume.soot == doctest::Approx(0.4f));
    CHECK(back.volume.half_life == 12.0f);
    CHECK(back.volume.follow == doctest::Approx(0.7f));
}

TEST_CASE("solid colliders block smoke, movers push it, scenery does not")
{
    lumi::world w;
    test::make_level(w, {120.0f, 200.0f, -12.0f});
    // Non-solid scenery, like the backdrop buildings.
    lumi::spawn_box(w, {500.0f, -140.0f, -300.0f}, {150.0f, 170.0f, 60.0f},
                    {1, 1, 1, 1}, false);
    // A pillar with no collider that should still split a cloud.
    const entt::entity pillar = lumi::spawn_box(
        w, {700.0f, 0.0f, -10.0f}, {20.0f, 100.0f, 20.0f}, {1, 1, 1, 1}, false);
    w.registry.emplace<lumi::smoke_interaction>(pillar);

    const lumi::input::action_frame right = test::moving(1.0f);
    test::run_steps(w, 30, right);

    lumi::render_list list;
    lumi::extract_smoke(w, 1.0f, list);
    // Floor, player, pillar; not the backdrop building.
    REQUIRE(list.smoke_obstacles.size() == 3);

    int movers = 0;
    for (const lumi::smoke_obstacle_draw& o : list.smoke_obstacles) {
        CHECK(o.blocks);
        CHECK(o.max.x > o.min.x);
        if (o.velocity.length_squared() > 0.0f) {
            ++movers;
            // The player: right at its run speed, with a carved silhouette
            // that stays visible inside smoke.
            CHECK(o.velocity.x > 0.0f);
            CHECK(o.carve_padding > 0.0f);
            CHECK(!o.reveal);
        }
    }
    CHECK(movers == 1);
}

TEST_CASE("smoke impulses are queued for one frame; shot tunnels close")
{
    lumi::world         w;
    lumi::smoke_impulse blast;
    blast.from = {100.0f, 50.0f, 0.0f};
    CHECK(lumi::queue_smoke_impulse(w, blast));

    lumi::smoke_impulse shot;
    shot.type     = lumi::smoke_impulse_type::shot;
    shot.from     = {0.0f, 40.0f, 0.0f};
    shot.to       = {400.0f, 40.0f, 0.0f};
    shot.radius   = 10.0f;
    shot.lifetime = 0.5f;
    CHECK(lumi::queue_smoke_impulse(w, shot));
    CHECK(w.smoke_carve_count == 1);

    lumi::render_list list;
    lumi::extract_smoke(w, 1.0f, list);
    REQUIRE(list.smoke_impulses.size() == 2);
    CHECK(list.smoke_impulses[0].type == lumi::smoke_impulse_type::blast);
    CHECK(list.smoke_impulses[0].to.x == 100.0f);
    CHECK(list.smoke_impulses[1].to.x == 400.0f);
    REQUIRE(list.smoke_carves.size() == 1);
    CHECK(list.smoke_carves[0].radius == doctest::Approx(10.0f));

    lumi::clear_smoke_impulses(w);
    list.clear();
    test::run_steps(w, 15);  // a quarter second: the tunnel is narrowing
    lumi::extract_smoke(w, 1.0f, list);
    CHECK(list.smoke_impulses.empty());
    REQUIRE(list.smoke_carves.size() == 1);
    CHECK(list.smoke_carves[0].radius < 10.0f);
    CHECK(list.smoke_carves[0].radius > 0.0f);

    test::run_steps(w, 20);  // past its lifetime: closed
    CHECK(w.smoke_carve_count == 0);

    for (uint32_t i = 0; i < lumi::MAX_SMOKE_IMPULSES; ++i)
        lumi::queue_smoke_impulse(w, blast);
    CHECK_FALSE(lumi::queue_smoke_impulse(w, blast));
}
