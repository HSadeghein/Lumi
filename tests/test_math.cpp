#include <doctest.h>

#include <cmath>

#include "core/grid_snap.hpp"
#include "core/math.hpp"
#include "shared/color_space.h"

using namespace lumi;

namespace {

void check_identity(const float4x4& m)
{
    for (int i = 0; i < 16; ++i)
        CHECK(m.m[i] ==
              doctest::Approx(i % 5 == 0 ? 1.0f : 0.0f).epsilon(1e-4));
}

}  // namespace

TEST_CASE("float3 arithmetic")
{
    const float3 a{1.0f, 2.0f, 3.0f};
    const float3 b{4.0f, 5.0f, 6.0f};
    CHECK(a.dot(b) == 32.0f);
    const float3 c = a.cross(b);
    CHECK(c.x == -3.0f);
    CHECK(c.y == 6.0f);
    CHECK(c.z == -3.0f);
    CHECK((a + b).z == 9.0f);
    CHECK((b - a).x == 3.0f);
    CHECK((a * 2.0f).y == 4.0f);
}

TEST_CASE("float4x4 inverse undoes the matrix")
{
    const float4x4 view = float4x4::look_at(
        {100.0f, 250.0f, 600.0f}, {120.0f, 150.0f, 0.0f}, {0.0f, 1.0f, 0.0f});
    const float4x4 projection =
        float4x4::orthographic(-600.0f, 600.0f, -400.0f, 400.0f, 1.0f, 2000.0f);
    const float4x4 view_projection = projection * view;

    check_identity(view_projection * view_projection.inverse());
    check_identity(view.inverse() * view);
}

TEST_CASE("sRGB conversion matches the standard and round-trips")
{
    CHECK(srgb_to_linear(0.0f) == 0.0f);
    CHECK(srgb_to_linear(1.0f) == doctest::Approx(1.0f));
    // Reference values from IEC 61966-2-1.
    CHECK(srgb_to_linear(0.5f) == doctest::Approx(0.214041f).epsilon(1e-5));
    CHECK(linear_to_srgb(0.18f) == doctest::Approx(0.461356f).epsilon(1e-5));
    // Both sides of the linear segment's knee.
    CHECK(srgb_to_linear(0.04f) == doctest::Approx(0.04f / 12.92f));
    CHECK(srgb_to_linear(0.05f) > srgb_to_linear(0.04045f));

    for (int i = 0; i <= 255; ++i) {
        const float c = static_cast<float>(i) / 255.0f;
        CHECK(linear_to_srgb(srgb_to_linear(c)) ==
              doctest::Approx(c).epsilon(1e-4));
    }

    // Alpha is coverage and passes through untouched.
    const float4 tint = srgb_to_linear(float4{0.5f, 0.5f, 0.5f, 0.25f});
    CHECK(tint.w == 0.25f);
}

TEST_CASE("a snapped resize grows both sides evenly and keeps the centre")
{
    // The +X handle of a box on [0, 16] dragged out, frame after frame, the
    // way the gizmo feeds it: the centre comes from last frame's result.
    constexpr float STEP     = 8.0f;
    float3          pos      = {0.0f, 0.0f, 0.0f};
    float3          size     = {16.0f, 8.0f, 8.0f};
    const float     widths[] = {18.0f, 22.0f, 24.0f, 30.0f, 40.0f, 48.0f};
    for (const float width : widths) {
        const float3      centre = pos + size * 0.5f;
        const snapped_box box =
            snap_box_about_centre(centre, {width, size.y, size.z}, STEP);
        pos  = box.position;
        size = box.size;
        CHECK(pos.x + size.x * 0.5f == 8.0f);  // never creeps sideways
        CHECK(std::fmod(pos.x, STEP) == 0.0f);
        CHECK(std::fmod(size.x, STEP) == 0.0f);
        CHECK(pos.y == 0.0f);  // untouched axes stay put
        CHECK(size.y == 8.0f);
    }
    CHECK(size.x == 48.0f);
}

TEST_CASE("a snapped resize never shrinks a box below one grid step")
{
    const snapped_box box =
        snap_box_about_centre({8.0f, 4.0f, 4.0f}, {1.0f, 1.0f, 8.0f}, 8.0f);
    CHECK(box.size.x == 8.0f);
    CHECK(box.size.y == 8.0f);
    CHECK(box.size.z == 8.0f);
    CHECK(box.position.y == 0.0f);
}
