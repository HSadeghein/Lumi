#pragma once

#include <algorithm>

namespace lumi {

// How a held shortcut repeats: once when it goes down, again after `delay`,
// then every interval `acceleration` times the one before, down to
// `min_interval`. Slow at first, so a single step is easy to take, and fast
// once held, so walking back through a long history is quick.
struct key_repeat_curve {
    float delay          = 0.5f;
    float first_interval = 0.25f;
    float acceleration   = 0.85f;
    float min_interval   = 1.0f / 30.0f;
};

// One shortcut's repeat state, advanced once per frame by key_repeat_update.
struct key_repeat {
    bool  down     = false;
    float held     = 0.0f;  // seconds since it went down
    float next     = 0.0f;  // `held` at which it fires next
    float interval = 0.0f;  // the gap after that fire
};

// Advances `state` by `dt` seconds with the shortcut `down`; returns whether
// it fires this frame. At most one fire per call: a long frame skips the
// fires it missed instead of replaying them all at once.
inline bool key_repeat_update(key_repeat& state, bool down, float dt,
                              const key_repeat_curve& curve = {})
{
    if (!down) {
        state = {};
        return false;
    }
    if (!state.down) {
        state = {true, 0.0f, curve.delay, curve.first_interval};
        return true;
    }
    state.held += dt;
    if (state.held < state.next)
        return false;
    // Guards against a zero interval, which would never catch up.
    const float least = std::max(curve.min_interval, 0.001f);
    while (state.next <= state.held) {
        state.next += state.interval;
        state.interval = std::max(least, state.interval * curve.acceleration);
    }
    return true;
}

}  // namespace lumi
