#pragma once

#include <cstdint>

#include "core/profiler.hpp"
#include "render/gpu.hpp"
#include "render/vulkan_backend.hpp"

namespace lumi {

// What the Vulkan backend reports for the panel, gathered by the app each
// frame: the device, what the last frame recorded, memory per heap and the
// shader cache's hit count.
struct profiler_gpu_info {
    const char*      device = "";
    gpu_frame_stats  frame{};
    gpu_memory_stats memory{};
    uint32_t         swapchain_images  = 0;
    present_mode     present           = present_mode::vsync;
    uint32_t         shaders_compiled  = 0;
    uint32_t         shaders_cached    = 0;
    uint32_t         validation_errors = 0;
};

// The profiler: frame-time graphs for the CPU and the GPU, a flame chart of
// the newest frame on each, every zone's last/average/max with a history
// sparkline, and the Vulkan side's per-frame counts and memory. GPU zones
// are the renderer's passes (renderer::draw, particle_system, smoke_system),
// timed with timestamp queries; CPU zones are the app's frame phases and the
// simulation's systems.
//
// Two ways to look at it: the Profiler tab in the Tools window, or its own
// window (F2), which stays up while the tools window is hidden.
//
// Like the other editors, this file may call ImGui directly. A class for its
// UI state (pause, averaging window, which window is open).
class profiler_panel {
   public:
    // Handles F2 and draws the detached window while it is open. Call once
    // per frame between renderer::begin_frame and renderer::draw.
    void draw_window(profiler& prof, const profiler_gpu_info& info);

    // The same content, inside the open Profiler tab.
    void draw_tab(profiler& prof, const profiler_gpu_info& info);

    [[nodiscard]] bool window_open() const { return m_window_open; }
    void               set_window_open(bool open) { m_window_open = open; }

   private:
    void draw_contents(profiler& prof, const profiler_gpu_info& info);
    void draw_frame_graph(const profiler& prof) const;
    void draw_timeline(const profiler& prof, profiler_timeline timeline) const;
    void draw_zone_table(const profiler&   prof,
                         profiler_timeline timeline) const;
    static void draw_vulkan(const profiler_gpu_info& info);

    bool m_window_open = false;
    // Frames the averages and maxima cover.
    int m_window = 120;
    // Top of the frame-time graph, in milliseconds.
    float m_graph_ms = 33.3f;
};

}  // namespace lumi
