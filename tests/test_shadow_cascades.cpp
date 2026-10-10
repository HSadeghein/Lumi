#include <doctest.h>

#include <cmath>

#include "core/shadow_cascades.hpp"

using namespace lumi;

namespace {

// The demo level's extent: floor, ledges and the backdrop row behind them.
constexpr bounds3  SCENE{{0.0f, -140.0f, -360.0f}, {2400.0f, 400.0f, 100.0f}};
constexpr uint32_t RESOLUTION = 2048;

float3 transform(const float4x4& m, const float3& p)
{
    const float* a = m.m;
    const float  w = a[3] * p.x + a[7] * p.y + a[11] * p.z + a[15];
    return {(a[0] * p.x + a[4] * p.y + a[8] * p.z + a[12]) / w,
            (a[1] * p.x + a[5] * p.y + a[9] * p.z + a[13]) / w,
            (a[2] * p.x + a[6] * p.y + a[10] * p.z + a[14]) / w};
}

// The fixed game camera as render/camera.cpp places it: orthographic, tilted
// 25 degrees down, centred on `target_x`.
shadow_fit_input game_camera_fit(float target_x)
{
    const float  pitch = 25.0f * 3.14159265f / 180.0f;
    const float3 target{target_x, 150.0f, 0.0f};
    const float3 eye{target_x, 150.0f + std::sin(pitch) * 600.0f,
                     std::cos(pitch) * 600.0f};

    shadow_fit_input fit;
    fit.view = float4x4::look_at(eye, target, {0.0f, 1.0f, 0.0f});
    const float half_height = 720.0f / std::cos(pitch);
    fit.view_projection =
        float4x4::orthographic(-1024.0f, 1024.0f, -half_height, half_height,
                               1.0f, 2000.0f) *
        fit.view;
    fit.near_plane      = 1.0f;
    fit.far_plane       = 2000.0f;
    fit.light_direction = float3{-0.5f, -0.64f, -0.58f}.normalized();
    fit.scene           = SCENE;
    fit.cascade_count   = 3;
    fit.resolution      = RESOLUTION;
    return fit;
}

bool inside_cascade(const shadow_cascade& cascade, const float3& p)
{
    const float3 clip = transform(cascade.view_projection, p);
    return std::abs(clip.x) <= 1.0f && std::abs(clip.y) <= 1.0f &&
           clip.z >= 0.0f && clip.z <= 1.0f;
}

}  // namespace

TEST_CASE("every visible point of the scene lands in some cascade")
{
    const shadow_fit_input   fit = game_camera_fit(1000.0f);
    const shadow_cascade_set set = fit_shadow_cascades(fit);
    REQUIRE(set.count == 3);

    // A grid through the scene box; only points the camera sees must be
    // covered.
    constexpr int STEPS   = 12;
    const float3  extent  = SCENE.max - SCENE.min;
    int           checked = 0;
    for (int i = 0; i <= STEPS; ++i)
        for (int j = 0; j <= STEPS; ++j)
            for (int k = 0; k <= STEPS; ++k) {
                const float3 p =
                    SCENE.min + float3{extent.x * static_cast<float>(i),
                                       extent.y * static_cast<float>(j),
                                       extent.z * static_cast<float>(k)} *
                                    (1.0f / STEPS);
                const float3 clip = transform(fit.view_projection, p);
                if (std::abs(clip.x) > 1.0f || std::abs(clip.y) > 1.0f)
                    continue;
                // The cascade the composite pass picks: the slice the point's
                // view depth falls in (see sun_shadow in shadow_constants.h).
                const float depth = -transform(fit.view, p).z;
                uint32_t    c     = 0;
                while (c + 1 < set.count && depth > set.cascades[c].split_far)
                    ++c;
                CHECK(inside_cascade(set.cascades[c], p));
                ++checked;
            }
    CHECK(checked > 100);
}

TEST_CASE("cascade splits follow the scene, not the camera's whole range")
{
    const shadow_cascade_set set =
        fit_shadow_cascades(game_camera_fit(1000.0f));
    REQUIRE(set.count == 3);
    // The camera's planes are 1 and 2000; the scene sits far inside them.
    CHECK(set.cascades[0].split_near > 100.0f);
    CHECK(set.cascades[2].split_far < 1600.0f);
    for (uint32_t c = 1; c < set.count; ++c)
        CHECK(set.cascades[c].split_near ==
              doctest::Approx(set.cascades[c - 1].split_far));
}

TEST_CASE("panning the camera moves cascades by whole texels")
{
    // A fraction of a texel's pan: a cascade that moved with it would slide
    // its texel grid over the world and every shadow edge would shimmer.
    const shadow_cascade_set a = fit_shadow_cascades(game_camera_fit(1000.0f));
    const shadow_cascade_set b = fit_shadow_cascades(game_camera_fit(1013.37f));
    REQUIRE(a.count == b.count);
    for (uint32_t c = 0; c < a.count; ++c) {
        const light_footprint& fa    = a.cascades[c].footprint;
        const light_footprint& fb    = b.cascades[c].footprint;
        const float            width = fa.max_x - fa.min_x;
        CHECK(width == doctest::Approx(fb.max_x - fb.min_x));
        CHECK(a.cascades[c].texel_world_size ==
              doctest::Approx(b.cascades[c].texel_world_size));

        const float texel = width / static_cast<float>(RESOLUTION);
        const float steps = (fb.min_x - fa.min_x) / texel;
        CHECK(steps == doctest::Approx(std::round(steps)).epsilon(1e-3));
    }
}

TEST_CASE("casters are culled to the cascades their shadow can reach")
{
    const shadow_cascade_set set =
        fit_shadow_cascades(game_camera_fit(1000.0f));
    REQUIRE(set.count > 0);

    const bounds3 in_view{{900.0f, 0.0f, -12.0f}, {1000.0f, 50.0f, 36.0f}};
    const bounds3 far_away{{9000.0f, 0.0f, -12.0f}, {9100.0f, 50.0f, 36.0f}};
    const light_footprint near_print =
        light_space_footprint(set.light_view, in_view);
    const light_footprint far_print =
        light_space_footprint(set.light_view, far_away);

    bool near_drawn = false;
    for (uint32_t c = 0; c < set.count; ++c) {
        near_drawn =
            near_drawn || footprint_overlaps(set.cascades[c], near_print);
        CHECK_FALSE(footprint_overlaps(set.cascades[c], far_print));
    }
    CHECK(near_drawn);
}

TEST_CASE("nothing to shadow fits no cascades")
{
    shadow_fit_input fit = game_camera_fit(1000.0f);
    fit.cascade_count    = 0;
    CHECK(fit_shadow_cascades(fit).count == 0);

    // A scene entirely behind the camera has no view depth to cover.
    fit       = game_camera_fit(1000.0f);
    fit.scene = {{0.0f, 0.0f, 3000.0f}, {10.0f, 10.0f, 3010.0f}};
    CHECK(fit_shadow_cascades(fit).count == 0);

    fit                 = game_camera_fit(1000.0f);
    fit.light_direction = {};
    CHECK(fit_shadow_cascades(fit).count == 0);
}
