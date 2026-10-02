#include <doctest.h>

#include "core/math.hpp"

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
