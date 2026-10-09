#include <doctest.h>

#include <string>

#include "assets/palette_data.hpp"
#include "shared/color_space.h"

using namespace lumi;

TEST_CASE("palette .hex parsing reads Lospec's format")
{
    const auto parsed =
        palette_data::parse_hex("; comment\n#ff0000\n00FF00\r\n\n  0000ff  \n");
    REQUIRE(parsed.has_value());
    const palette_data palette = parsed.value_or(palette_data{});
    REQUIRE(palette.count() == 3);
    CHECK(palette.color(0).x == 1.0f);
    CHECK(palette.color(0).y == 0.0f);
    CHECK(palette.color(1).y == 1.0f);
    CHECK(palette.color(2).z == 1.0f);
}

TEST_CASE("palette .hex parsing rejects bad input")
{
    CHECK_FALSE(palette_data::parse_hex(""));
    CHECK_FALSE(palette_data::parse_hex("; only a comment\n"));
    CHECK_FALSE(palette_data::parse_hex("ff00\n"));
    CHECK_FALSE(palette_data::parse_hex("gg0000\n"));

    std::string too_many;
    for (uint32_t i = 0; i <= MAX_PALETTE_COLORS; ++i)
        too_many += "123456\n";
    CHECK_FALSE(palette_data::parse_hex(too_many));
}

TEST_CASE("OKLab puts greys on the L axis and orders lightness")
{
    const float3 white = linear_to_oklab({1.0f, 1.0f, 1.0f});
    CHECK(white.x == doctest::Approx(1.0f).epsilon(1e-3));
    CHECK(white.y == doctest::Approx(0.0f).epsilon(1e-3));
    CHECK(white.z == doctest::Approx(0.0f).epsilon(1e-3));

    const float3 black = linear_to_oklab({0.0f, 0.0f, 0.0f});
    CHECK(black.x == doctest::Approx(0.0f));

    const float3 grey = linear_to_oklab({0.18f, 0.18f, 0.18f});
    CHECK(grey.x > black.x);
    CHECK(grey.x < white.x);
    CHECK(grey.y == doctest::Approx(0.0f).epsilon(1e-3));

    // Red sits on the +a (red) side, blue on the -b (blue) side.
    CHECK(linear_to_oklab({1.0f, 0.0f, 0.0f}).y > 0.1f);
    CHECK(linear_to_oklab({0.0f, 0.0f, 1.0f}).z < -0.1f);
}
