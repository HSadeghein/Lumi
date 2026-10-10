#include "core/particle_effect.hpp"

#include <algorithm>
#include <cmath>

#include "core/smoke_domain.hpp"

namespace lumi {

namespace {

float4 lerp4(const float4& a, const float4& b, float f)
{
    return a + (b - a) * f;
}

// Fires of `burst` whose time falls in [from, to), cycle-local seconds.
uint32_t burst_fires(const particle_burst& burst, float from, float to)
{
    if (to <= from)
        return 0;
    if (burst.interval <= 0.0f || burst.cycles == 1)
        return burst.time >= from && burst.time < to ? 1u : 0u;

    // Fire k happens at time + k * interval; count the k landing in range.
    const auto first =
        static_cast<int64_t>(std::ceil((from - burst.time) / burst.interval));
    const auto last =
        static_cast<int64_t>(std::ceil((to - burst.time) / burst.interval)) - 1;
    int64_t lo = std::max<int64_t>(first, 0);
    int64_t hi = last;
    if (burst.cycles > 0)
        hi = std::min<int64_t>(hi, static_cast<int64_t>(burst.cycles) - 1);
    return hi >= lo ? static_cast<uint32_t>(hi - lo + 1) : 0u;
}

uint32_t bursts_in(const particle_emission& emission, float from, float to)
{
    uint32_t       count  = 0;
    const uint32_t bursts = std::min(emission.burst_count, PARTICLE_MAX_BURSTS);
    for (uint32_t i = 0; i < bursts; ++i)
        count += burst_fires(emission.bursts[i], from, to) *
                 emission.bursts[i].count;
    return count;
}

}  // namespace

float4 sample_particle_curve(const particle_curve& curve, float t)
{
    const uint32_t count = std::min(curve.key_count, PARTICLE_CURVE_MAX_KEYS);
    if (count == 0)
        return {1.0f, 1.0f, 1.0f, 1.0f};
    if (t <= curve.keys[0].t)
        return curve.keys[0].value;
    for (uint32_t i = 1; i < count; ++i) {
        const particle_curve_key& a = curve.keys[i - 1];
        const particle_curve_key& b = curve.keys[i];
        if (t <= b.t) {
            const float span = b.t - a.t;
            return span > 0.0f ? lerp4(a.value, b.value, (t - a.t) / span)
                               : b.value;
        }
    }
    return curve.keys[count - 1].value;
}

float evaluate_particle_track(const particle_track& track, float t, float r1,
                              float r2)
{
    const float scale = std::lerp(track.min, track.max, r1);
    const float a     = sample_particle_curve(track.curve, t).x;
    const float shape =
        track.random_between_curves
            ? std::lerp(a, sample_particle_curve(track.curve_b, t).x, r2)
            : a;
    return scale * shape;
}

bool add_particle_curve_key(particle_curve& curve, float t)
{
    if (curve.key_count >= PARTICLE_CURVE_MAX_KEYS)
        return false;
    const float4 value = sample_particle_curve(curve, t);
    uint32_t     at    = 0;
    while (at < curve.key_count && curve.keys[at].t <= t)
        ++at;
    for (uint32_t i = curve.key_count; i > at; --i)
        curve.keys[i] = curve.keys[i - 1];
    curve.keys[at] = {t, value};
    ++curve.key_count;
    return true;
}

void remove_particle_curve_key(particle_curve& curve, uint32_t index)
{
    if (index >= curve.key_count)
        return;
    for (uint32_t i = index + 1; i < curve.key_count; ++i)
        curve.keys[i - 1] = curve.keys[i];
    --curve.key_count;
}

void sort_particle_curve(particle_curve& curve)
{
    const uint32_t count = std::min(curve.key_count, PARTICLE_CURVE_MAX_KEYS);
    std::stable_sort(curve.keys, curve.keys + count,
                     [](const particle_curve_key& a,
                        const particle_curve_key& b) { return a.t < b.t; });
}

uint32_t advance_particle_emission(const particle_emission& emission,
                                   float rate_scale, float dt,
                                   particle_emitter_clock& clock)
{
    const float t0 = clock.time;
    const float t1 = t0 + dt;
    clock.time     = t1;
    if (dt <= 0.0f || rate_scale <= 0.0f)
        return 0;

    // Seconds of this step the emitter was running, and the bursts it
    // crossed, in cycle-local time.
    float    active = dt;
    uint32_t bursts = 0;
    if (emission.duration <= 0.0f) {
        bursts = bursts_in(emission, t0, t1);
    } else if (!emission.looping) {
        active = std::max(0.0f, std::min(t1, emission.duration) - t0);
        bursts = bursts_in(emission, t0, std::min(t1, emission.duration));
    } else {
        const float c0 = std::fmod(t0, emission.duration);
        const float c1 = c0 + dt;
        bursts = bursts_in(emission, c0, std::min(c1, emission.duration));
        // A step that crosses the end of the cycle continues in the next.
        if (c1 > emission.duration)
            bursts += bursts_in(emission, 0.0f, c1 - emission.duration);
        // Wrapped, so a long-running emitter keeps its float precision.
        clock.time = std::fmod(t1, emission.duration);
    }

    clock.carry += std::max(emission.rate, 0.0f) * rate_scale * active;
    const float whole = std::floor(clock.carry);
    clock.carry -= whole;

    const auto scaled_bursts = static_cast<uint32_t>(
        std::lround(static_cast<float>(bursts) * rate_scale));
    return static_cast<uint32_t>(whole) + scaled_bursts;
}

float particle_effect_max_lifetime(const particle_effect& effect)
{
    return std::max({effect.lifetime.x, effect.lifetime.y, 0.0f});
}

float particle_effect_smoke_tail(const particle_effect& effect)
{
    if (effect.blend != particle_blend::volume)
        return 0.0f;
    // Section 5 of docs/volumetric_smoke.md: smoke is gone for good once
    // it has fallen to 1/1000 of what was injected.
    constexpr float GONE = 1.0f / 1000.0f;
    return smoke_fade_seconds(std::max(effect.volume.half_life, 0.01f), GONE);
}

}  // namespace lumi
