// Enforces the engine's main performance rule: once a level is loaded and the
// first frames have sized every buffer, a simulation step and a render-list
// extraction allocate nothing. A failure here means something in the hot path
// started growing a container or creating temporaries on the heap; find it
// rather than loosening the test.
#include <doctest.h>

#include <atomic>
#include <cstdlib>
#include <new>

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

TEST_CASE("simulate and extract do not allocate after warm-up")
{
    lumi::world w;
    test::make_level(w, {120.0f, 200.0f, -12.0f});
    lumi::spawn_light(w, {0, 0, 0}, lumi::light{});
    for (int i = 0; i < 6; ++i)
        lumi::spawn_box(w, {300.0f + i * 200.0f, 0.0f, -12.0f},
                        {100.0f, 50.0f, 48.0f}, {1, 1, 1, 1});

    lumi::render_list list;
    lumi::input_state input{};
    input.move_right = true;

    // Warm-up: the first steps size the collision scratch, the render list
    // and EnTT's view caches.
    for (int i = 0; i < 10; ++i) {
        lumi::simulate(w, input, test::STEP);
        lumi::extract_render_list(w.registry, w.bounds, w.ambient, 0.5f, list);
    }

    g_allocations = 0;
    g_counting    = true;
    for (int i = 0; i < 600; ++i) {
        input.jump_pressed = (i % 90) == 0;
        lumi::simulate(w, input, test::STEP);
        lumi::extract_render_list(w.registry, w.bounds, w.ambient, 0.5f, list);
    }
    g_counting = false;

    CHECK(g_allocations.load() == 0);
}
