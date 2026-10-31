// Enforces the engine's main performance rule: once a level is loaded and the
// first frames have sized every buffer, a simulation step and a render-list
// extraction allocate nothing, and neither does resolving that frame's input. A failure here means something in the hot path
// started growing a container or creating temporaries on the heap; find it
// rather than loosening the test.
#include <doctest.h>

#include <atomic>
#include <cstdlib>
#include <new>

#include "input/action_tracker.hpp"
#include "sim/extract_render_list.hpp"
#include "test_world.hpp"

namespace {

std::atomic<bool>     g_counting{false};
std::atomic<uint64_t> g_allocations{0};

}  // namespace

// Replacing the global allocation functions counts every heap allocation in
// the test binary. Counting is only switched on around the code under test.
void* operator new(std::size_t size)
{
    if (g_counting.load(std::memory_order_relaxed))
        g_allocations.fetch_add(1, std::memory_order_relaxed);
    if (void* p = std::malloc(size ? size : 1))
        return p;
    throw std::bad_alloc();
}

void operator delete(void* p) noexcept
{
    std::free(p);
}

void operator delete(void* p, std::size_t) noexcept
{
    std::free(p);
}

namespace {

// A blast every frame and a shot every few, so the impulse queue, the shot
// tunnels and their extraction are all exercised.
void queue_smoke(lumi::world& w, int frame)
{
    lumi::smoke_impulse impulse;
    impulse.from = {200.0f, 50.0f, 0.0f};
    lumi::queue_smoke_impulse(w, impulse);
    if (frame % 4 == 0) {
        impulse.type = lumi::smoke_impulse_type::shot;
        impulse.to   = {600.0f, 50.0f, 0.0f};
        lumi::queue_smoke_impulse(w, impulse);
    }
}

// One frame of input: D held throughout, W tapped every 90 frames, resolved
// and sliced into a step the way app::run does.
lumi::input::action_frame input_frame(lumi::input::action_tracker&    tracker,
                                      const lumi::input::binding_set& bindings,
                                      lumi::input::device_state&      devices,
                                      int                             frame)
{
    lumi::input::raw_event_queue events;
    lumi::input::set_key(devices, lumi::input::key::D, true);
    const bool jump = frame % 90 == 0;
    lumi::input::set_key(devices, lumi::input::key::W, jump);
    if (jump)
        lumi::input::push_event(
            events, {{lumi::input::input_device::keyboard, lumi::input::key::W},
                     true,
                     0});
    (void)lumi::input::input_resolve_frame(
        tracker, bindings, devices, events,
        lumi::input::context_bit(lumi::input::input_context::app) |
            lumi::input::context_bit(lumi::input::input_context::gameplay));
    return lumi::input::input_take_step(tracker);
}

}  // namespace

TEST_CASE("simulate and extract do not allocate after warm-up")
{
    lumi::world w;
    test::make_level(w, {120.0f, 200.0f, -12.0f});
    lumi::spawn_light(w, {0, 0, 0}, lumi::light{});
    // A particle emitter with a light of its own: spawns every step, so the
    // spawn queue, extraction and the emitter light are all exercised.
    w.particle_emissions[0].rate          = 300.0f;
    w.particle_emissions[0].light.enabled = true;
    lumi::spawn_particle_emitter(w, {200.0f, 50.0f, 0.0f},
                                 lumi::particle_effect_handle{0});
    for (int i = 0; i < 6; ++i)
        lumi::spawn_box(w, {300.0f + i * 200.0f, 0.0f, -12.0f},
                        {100.0f, 50.0f, 48.0f}, {1, 1, 1, 1});

    lumi::render_list           list;
    lumi::input::binding_set    bindings;
    lumi::input::action_tracker tracker;
    lumi::input::device_state   devices;
    REQUIRE(lumi::input::load_bindings_file(
        LUMI_INPUT_SOURCE_DIR "/default.bindings", bindings));

    // Warm-up: the first steps size the collision scratch, the render list
    // and EnTT's view caches.
    for (int i = 0; i < 10; ++i) {
        const lumi::input::action_frame actions =
            input_frame(tracker, bindings, devices, i);
        lumi::simulate(w, actions, test::STEP);
        lumi::extract_render_list(w.registry, w.bounds, w.environment, 0.5f,
                                  list);
        lumi::extract_particles(w, 0.5f, list);
        lumi::clear_particle_spawns(w);
        queue_smoke(w, i);
        lumi::extract_smoke(w, 0.5f, list);
        lumi::clear_smoke_impulses(w);
    }

    g_allocations = 0;
    g_counting    = true;
    for (int i = 0; i < 600; ++i) {
        const lumi::input::action_frame actions =
            input_frame(tracker, bindings, devices, i);
        lumi::simulate(w, actions, test::STEP);
        lumi::extract_render_list(w.registry, w.bounds, w.environment, 0.5f,
                                  list);
        lumi::extract_particles(w, 0.5f, list);
        lumi::clear_particle_spawns(w);
        queue_smoke(w, i);
        lumi::extract_smoke(w, 0.5f, list);
        lumi::clear_smoke_impulses(w);
    }
    g_counting = false;

    CHECK(g_allocations.load() == 0);
}

TEST_CASE("spawning a prefab does not allocate once pools have grown")
{
    lumi::world w;
    test::make_level(w, {120.0f, 200.0f, -12.0f});
    const lumi::prefab_handle crate = lumi::add_prefab(
        w.prefabs, "crate",
        lumi::make_box_prefab({20.0f, 20.0f, 20.0f}, {1, 1, 1, 1}));

    // Warm-up: grow every pool the prefab touches, then free the slots for
    // reuse. A projectile or pickup spawned mid-game follows this pattern.
    constexpr int BURST = 32;
    for (int round = 0; round < 2; ++round) {
        for (int i = 0; i < BURST; ++i)
            lumi::queue_destroy(
                w, lumi::spawn_prefab(w, crate, {i * 30.0f, 0.0f, 0.0f}));
        lumi::flush_destroy_queue(w);
    }

    g_allocations = 0;
    g_counting    = true;
    for (int i = 0; i < BURST; ++i)
        lumi::queue_destroy(
            w, lumi::spawn_prefab(w, crate, {i * 30.0f, 0.0f, 0.0f}));
    lumi::flush_destroy_queue(w);
    g_counting = false;

    CHECK(g_allocations.load() == 0);
}
