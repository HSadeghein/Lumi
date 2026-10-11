#include "core/profiler.hpp"

#include <algorithm>
#include <cstring>

namespace lumi {

profiler::profiler()
    : m_track_history(
          static_cast<size_t>(PROFILER_MAX_TRACKS) * PROFILER_HISTORY, 0.0f)
{}

void profiler::begin_frame()
{
    m_building       = {};
    m_building.index = m_cpu_frame_index++;
    m_stack_depth    = 0;
    m_frame_start    = clock::now();
}

double profiler::elapsed_ms() const
{
    return std::chrono::duration<double, std::milli>(clock::now() -
                                                     m_frame_start)
        .count();
}

void profiler::begin_zone(const char* name)
{
    if (m_stack_depth >= PROFILER_MAX_DEPTH ||
        m_building.zone_count >= PROFILER_MAX_ZONES) {
        // Still pushed, so the matching end_zone pops the right level; an
        // index past the zones marks it as dropped.
        if (m_stack_depth < PROFILER_MAX_DEPTH)
            m_stack[m_stack_depth] = PROFILER_MAX_ZONES;
        ++m_stack_depth;
        ++m_building.dropped;
        return;
    }
    const uint32_t index   = m_building.zone_count++;
    profiler_zone& zone    = m_building.zones[index];
    zone.name              = name;
    zone.depth             = m_stack_depth;
    zone.begin_ms          = elapsed_ms();
    zone.end_ms            = zone.begin_ms;
    m_stack[m_stack_depth] = index;
    ++m_stack_depth;
}

void profiler::end_zone()
{
    if (m_stack_depth == 0)
        return;
    --m_stack_depth;
    if (m_stack_depth >= PROFILER_MAX_DEPTH)
        return;
    const uint32_t index = m_stack[m_stack_depth];
    if (index < m_building.zone_count)
        m_building.zones[index].end_ms = elapsed_ms();
}

void profiler::add_zone(const char* name, uint32_t depth, double begin_ms,
                        double end_ms)
{
    if (m_building.zone_count >= PROFILER_MAX_ZONES) {
        ++m_building.dropped;
        return;
    }
    m_building.zones[m_building.zone_count++] = {name, depth, 0, begin_ms,
                                                 end_ms};
}

void profiler::end_frame()
{
    while (m_stack_depth > 0)
        end_zone();
    m_building.duration_ms = elapsed_ms();
    commit(profiler_timeline::cpu, m_building);
}

void profiler::add_gpu_frame(const profiler_frame& frame)
{
    commit(profiler_timeline::gpu, frame);
}

uint32_t profiler::find_track(profiler_timeline timeline, const char* name,
                              uint32_t depth)
{
    // Pointers first: zone names are literals, so after the first frame a
    // name is almost always the very pointer stored.
    for (uint32_t i = 0; i < m_track_count; ++i)
        if (m_tracks[i].name == name && m_tracks[i].timeline == timeline)
            return i;
    for (uint32_t i = 0; i < m_track_count; ++i)
        if (m_tracks[i].timeline == timeline &&
            std::strcmp(m_tracks[i].name, name) == 0)
            return i;
    if (m_track_count >= PROFILER_MAX_TRACKS)
        return PROFILER_MAX_TRACKS - 1;

    const uint32_t index = m_track_count++;
    m_tracks[index]      = {name, timeline, depth};
    // A new track has no past: its history reads as zero.
    std::fill_n(m_track_history.begin() +
                    static_cast<ptrdiff_t>(index) * PROFILER_HISTORY,
                PROFILER_HISTORY, 0.0f);
    return index;
}

void profiler::commit(profiler_timeline timeline, const profiler_frame& frame)
{
    if (m_paused)
        return;
    const uint32_t t = static_cast<uint32_t>(timeline);

    profiler_frame& latest = m_latest[t];
    latest.index           = frame.index;
    latest.duration_ms     = frame.duration_ms;
    latest.zone_count      = std::min(frame.zone_count, PROFILER_MAX_ZONES);
    latest.dropped         = frame.dropped;

    std::fill_n(m_scratch, m_track_count, 0.0f);
    for (uint32_t i = 0; i < latest.zone_count; ++i) {
        profiler_zone zone = frame.zones[i];
        zone.track         = find_track(timeline, zone.name, zone.depth);
        latest.zones[i]    = zone;
        m_scratch[zone.track] +=
            static_cast<float>(std::max(zone.end_ms - zone.begin_ms, 0.0));
    }

    const uint32_t cursor      = m_cursor[t];
    m_frame_history[t][cursor] = static_cast<float>(frame.duration_ms);
    for (uint32_t i = 0; i < m_track_count; ++i)
        if (m_tracks[i].timeline == timeline)
            m_track_history[static_cast<size_t>(i) * PROFILER_HISTORY +
                            cursor] = m_scratch[i];

    m_cursor[t] = (cursor + 1) % PROFILER_HISTORY;
    m_count[t]  = std::min(m_count[t] + 1, PROFILER_HISTORY);
}

uint32_t profiler::slot(profiler_timeline timeline, uint32_t age) const
{
    const uint32_t t = static_cast<uint32_t>(timeline);
    return (m_cursor[t] + PROFILER_HISTORY - 1 - (age % PROFILER_HISTORY)) %
           PROFILER_HISTORY;
}

float profiler::frame_ms(profiler_timeline timeline, uint32_t age) const
{
    const uint32_t t = static_cast<uint32_t>(timeline);
    if (age >= m_count[t])
        return 0.0f;
    return m_frame_history[t][slot(timeline, age)];
}

float profiler::track_ms(uint32_t track, uint32_t age) const
{
    if (track >= m_track_count)
        return 0.0f;
    const profiler_timeline timeline = m_tracks[track].timeline;
    if (age >= m_count[static_cast<uint32_t>(timeline)])
        return 0.0f;
    return m_track_history[static_cast<size_t>(track) * PROFILER_HISTORY +
                           slot(timeline, age)];
}

namespace {

// Stats over values(0) .. values(count - 1), newest first.
template <typename F>
profiler_stats summarize(uint32_t count, F&& values)
{
    profiler_stats stats{};
    if (count == 0)
        return stats;
    stats.last    = values(0);
    stats.minimum = stats.last;
    stats.maximum = stats.last;
    double sum    = 0.0;
    for (uint32_t age = 0; age < count; ++age) {
        const float value = values(age);
        sum += value;
        stats.minimum = std::min(stats.minimum, value);
        stats.maximum = std::max(stats.maximum, value);
    }
    stats.average = static_cast<float>(sum / count);
    return stats;
}

}  // namespace

profiler_stats profiler::frame_stats(profiler_timeline timeline,
                                     uint32_t          window) const
{
    const uint32_t count =
        std::min(window, m_count[static_cast<uint32_t>(timeline)]);
    return summarize(count,
                     [&](uint32_t age) { return frame_ms(timeline, age); });
}

profiler_stats profiler::track_stats(uint32_t track, uint32_t window) const
{
    if (track >= m_track_count)
        return {};
    const uint32_t count = std::min(
        window, m_count[static_cast<uint32_t>(m_tracks[track].timeline)]);
    return summarize(count, [&](uint32_t age) { return track_ms(track, age); });
}

}  // namespace lumi
