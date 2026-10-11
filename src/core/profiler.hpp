#pragma once

#include <chrono>
#include <cstdint>
#include <vector>

namespace lumi {

// Where a zone's time was spent. Each timeline keeps its own history: GPU
// frames arrive a couple of frames after the CPU recorded them, once their
// timestamps are back.
//
// Adding a value touches: PROFILER_TIMELINE_NAMES below and the profiler
// panel (editor/profiler_panel.cpp).
enum class profiler_timeline : uint32_t { cpu, gpu };
inline constexpr uint32_t    PROFILER_TIMELINE_COUNT = 2;
inline constexpr const char* PROFILER_TIMELINE_NAMES[PROFILER_TIMELINE_COUNT] =
    {"CPU", "GPU"};

// Zones one frame of one timeline may hold; more are dropped (and counted).
inline constexpr uint32_t PROFILER_MAX_ZONES = 256;
// Distinct zone names across both timelines.
inline constexpr uint32_t PROFILER_MAX_TRACKS = 256;
// Frames of history kept per timeline: four seconds at 60 Hz.
inline constexpr uint32_t PROFILER_HISTORY = 240;
// Deepest zone nesting.
inline constexpr uint32_t PROFILER_MAX_DEPTH = 16;

// One timed region of one frame. Times are milliseconds from the start of
// that frame on its own timeline.
struct profiler_zone {
    // A string literal (or anything else that outlives the profiler): zones
    // are recorded every frame, so names are never copied.
    const char* name     = nullptr;
    uint32_t    depth    = 0;
    uint32_t    track    = 0;  // filled in by the profiler
    double      begin_ms = 0.0;
    double      end_ms   = 0.0;
};

// Every zone one timeline recorded in one frame, in the order they began.
struct profiler_frame {
    uint64_t      index       = 0;
    double        duration_ms = 0.0;
    uint32_t      zone_count  = 0;
    uint32_t      dropped     = 0;  // zones past PROFILER_MAX_ZONES
    profiler_zone zones[PROFILER_MAX_ZONES]{};
};

// One zone name's time across frames: the sum of its zones in each frame
// (several zones may share a name, a sort's passes for example).
struct profiler_track {
    const char*       name     = nullptr;
    profiler_timeline timeline = profiler_timeline::cpu;
    uint32_t          depth    = 0;
};

// Summary of a series of per-frame times, in milliseconds.
struct profiler_stats {
    float last    = 0.0f;
    float average = 0.0f;
    float minimum = 0.0f;
    float maximum = 0.0f;
};

// Collects CPU zones as the frame runs and GPU zones as the renderer reads
// back its timestamps, and keeps a fixed window of history for both so the
// profiler panel can draw graphs and averages.
//
// Nothing allocates after construction: zones, tracks and history are fixed
// arrays, and zone names are pointers, never copies.
//
// A class rather than a struct because it keeps invariants: the zone stack,
// the ring cursors and the track table must stay in step.
class profiler {
   public:
    profiler();

    // ---- CPU timeline --------------------------------------------------
    // Starts the CPU frame's clock. Zones begun before end_frame belong to
    // this frame.
    void begin_frame();
    // Closes the frame (and any zone still open) and adds it to the history.
    void end_frame();
    // Opens a zone nested in the one currently open. Pair with end_zone, or
    // use profiler_scope.
    void begin_zone(const char* name);
    void end_zone();
    // Adds a CPU zone measured elsewhere, at the given depth, `begin_ms` and
    // `end_ms` from begin_frame. The simulation times its systems itself.
    void add_zone(const char* name, uint32_t depth, double begin_ms,
                  double end_ms);
    // Milliseconds since begin_frame.
    [[nodiscard]] double elapsed_ms() const;

    // ---- GPU timeline --------------------------------------------------
    // Adds one GPU frame's zones, read back from timestamp queries. The
    // zones' `track` fields are ignored and assigned here.
    void add_gpu_frame(const profiler_frame& frame);

    // ---- Reading -------------------------------------------------------
    // While paused, frames are still recorded but not committed, so the
    // panel shows the moment pause was pressed.
    void               set_paused(bool paused) { m_paused = paused; }
    [[nodiscard]] bool paused() const { return m_paused; }

    // The newest committed frame of `timeline`.
    [[nodiscard]] const profiler_frame& latest(profiler_timeline timeline) const
    {
        return m_latest[static_cast<uint32_t>(timeline)];
    }
    // How many frames of `timeline` the history holds, up to
    // PROFILER_HISTORY.
    [[nodiscard]] uint32_t history_size(profiler_timeline timeline) const
    {
        return m_count[static_cast<uint32_t>(timeline)];
    }
    // Duration of the frame `age` frames before the newest (0 = newest).
    [[nodiscard]] float frame_ms(profiler_timeline timeline,
                                 uint32_t          age) const;
    // Stats over the newest `window` frames of the timeline's durations.
    [[nodiscard]] profiler_stats frame_stats(profiler_timeline timeline,
                                             uint32_t          window) const;

    [[nodiscard]] uint32_t track_count() const { return m_track_count; }
    [[nodiscard]] const profiler_track& track(uint32_t index) const
    {
        return m_tracks[index];
    }
    // Time of `track` in the frame `age` frames before its timeline's newest.
    [[nodiscard]] float track_ms(uint32_t track, uint32_t age) const;
    // Stats over the newest `window` frames of the track's timeline.
    [[nodiscard]] profiler_stats track_stats(uint32_t track,
                                             uint32_t window) const;

   private:
    using clock = std::chrono::steady_clock;

    // The track for `name` on `timeline`, created on first use; the last
    // track (an overflow bucket) when the table is full.
    uint32_t find_track(profiler_timeline timeline, const char* name,
                        uint32_t depth);
    // Assigns tracks, writes the frame into its timeline's history and makes
    // it the latest.
    void commit(profiler_timeline timeline, const profiler_frame& frame);
    // Ring index of the frame `age` frames before the newest.
    [[nodiscard]] uint32_t slot(profiler_timeline timeline, uint32_t age) const;

    profiler_frame    m_building{};  // the CPU frame being recorded
    uint32_t          m_stack[PROFILER_MAX_DEPTH]{};
    uint32_t          m_stack_depth = 0;
    clock::time_point m_frame_start{};
    uint64_t          m_cpu_frame_index = 0;
    bool              m_paused          = false;

    profiler_frame m_latest[PROFILER_TIMELINE_COUNT]{};
    float          m_frame_history[PROFILER_TIMELINE_COUNT][PROFILER_HISTORY]{};
    uint32_t       m_cursor[PROFILER_TIMELINE_COUNT]{};  // next slot written
    uint32_t       m_count[PROFILER_TIMELINE_COUNT]{};

    profiler_track m_tracks[PROFILER_MAX_TRACKS]{};
    uint32_t       m_track_count = 0;
    // PROFILER_MAX_TRACKS x PROFILER_HISTORY, track-major; one heap block,
    // allocated once in the constructor (too big for the stack the app
    // lives on).
    std::vector<float> m_track_history;
    // Per-track sums for the frame being committed.
    float m_scratch[PROFILER_MAX_TRACKS]{};
};

// Times the enclosing scope as one CPU zone.
//   { profiler_scope zone(prof, "Extract"); ... }
// A scope guard rather than an owner: it holds the profiler for its scope
// only and is never stored.
struct profiler_scope {
    profiler_scope(profiler& p, const char* name) : prof(p)
    {
        prof.begin_zone(name);
    }
    ~profiler_scope() { prof.end_zone(); }
    profiler_scope(const profiler_scope&)            = delete;
    profiler_scope& operator=(const profiler_scope&) = delete;
    profiler_scope(profiler_scope&&)                 = delete;
    profiler_scope& operator=(profiler_scope&&)      = delete;

    profiler& prof;
};

}  // namespace lumi
