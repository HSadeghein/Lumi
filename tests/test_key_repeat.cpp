// Accelerating repeat of held shortcuts (core/key_repeat.hpp): Ctrl+Z held
// in the scene editor.
#include <doctest.h>

#include <vector>

#include "core/key_repeat.hpp"

using namespace lumi;

namespace {

constexpr float FRAME = 1.0f / 60.0f;

// The frame numbers a key held for `frames` frames fires on.
std::vector<int> fires_while_held(int frames, const key_repeat_curve& curve)
{
    key_repeat       state;
    std::vector<int> fired;
    for (int f = 0; f < frames; ++f)
        if (key_repeat_update(state, true, FRAME, curve))
            fired.push_back(f);
    return fired;
}

}  // namespace

TEST_CASE("a held key fires once, waits, then repeats ever faster")
{
    const key_repeat_curve curve;
    const std::vector<int> fired = fires_while_held(240, curve);
    REQUIRE(fired.size() > 6);
    CHECK(fired[0] == 0);
    // Nothing during the first delay.
    CHECK(fired[1] * FRAME >= curve.delay - FRAME);
    CHECK(fired[1] * FRAME < curve.delay + FRAME);
    // Gaps shrink, then settle at the fastest rate.
    for (size_t i = 3; i < fired.size(); ++i)
        CHECK(fired[i] - fired[i - 1] <= fired[i - 1] - fired[i - 2] + 1);
    const int last_gap = fired.back() - fired[fired.size() - 2];
    CHECK(last_gap * FRAME <= curve.min_interval + FRAME);
    CHECK(fired[2] - fired[1] > last_gap);
}

TEST_CASE("a tap fires once; releasing starts over")
{
    key_repeat state;
    CHECK(key_repeat_update(state, true, FRAME));
    CHECK_FALSE(key_repeat_update(state, true, FRAME));
    CHECK_FALSE(key_repeat_update(state, false, FRAME));
    CHECK(key_repeat_update(state, true, FRAME));
}

TEST_CASE("a long frame fires once, not once per missed repeat")
{
    key_repeat state;
    CHECK(key_repeat_update(state, true, FRAME));
    CHECK(key_repeat_update(state, true, 5.0f));
    // Caught up: the next fire is ahead, at the fastest rate.
    CHECK_FALSE(key_repeat_update(state, true, 0.0f));
    CHECK(state.next > state.held);
}
