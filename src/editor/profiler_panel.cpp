#include "editor/profiler_panel.hpp"

#include <algorithm>
#include <cstdio>

#include <imgui.h>

#include "core/hash.hpp"

namespace lumi {

namespace {

// Rows of the flame chart, in pixels.
constexpr float TIMELINE_ROW_HEIGHT = 18.0f;
constexpr float FRAME_GRAPH_HEIGHT  = 90.0f;
// History points the per-zone sparklines show.
constexpr int SPARKLINE_FRAMES = 120;

constexpr ImU32 CPU_COLOR = IM_COL32(110, 190, 255, 255);
constexpr ImU32 GPU_COLOR = IM_COL32(255, 170, 70, 255);

// A stable colour per zone name, so a pass keeps its colour frame to frame.
ImU32 zone_color(const char* name)
{
    const uint64_t hash = hash_string(name ? name : "");
    const float    hue  = static_cast<float>(hash & 0xffffu) / 65535.0f;
    return ImColor::HSV(hue, 0.55f, 0.80f);
}

// For ImGui::PlotLines: one zone track's history, oldest first.
struct track_series {
    const profiler* prof;
    uint32_t        track;
    int             count;
};

float track_sample(void* data, int index)
{
    const auto* series = static_cast<const track_series*>(data);
    return series->prof->track_ms(
        series->track, static_cast<uint32_t>(series->count - 1 - index));
}

double megabytes(uint64_t bytes)
{
    return static_cast<double>(bytes) / (1024.0 * 1024.0);
}

}  // namespace

void profiler_panel::draw_window(profiler& prof, const profiler_gpu_info& info)
{
    if (!ImGui::GetIO().WantTextInput &&
        ImGui::IsKeyPressed(ImGuiKey_F2, false))
        m_window_open = !m_window_open;
    if (!m_window_open)
        return;

    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(
        ImVec2(viewport->WorkPos.x + viewport->WorkSize.x - 620.0f,
               viewport->WorkPos.y + 10.0f),
        ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize(ImVec2(610.0f, 760.0f), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowBgAlpha(0.88f);
    if (ImGui::Begin("Profiler   F2: hide", &m_window_open))
        draw_contents(prof, info);
    ImGui::End();
}

void profiler_panel::draw_tab(profiler& prof, const profiler_gpu_info& info)
{
    if (ImGui::Button(m_window_open ? "Close the F2 window"
                                    : "Open as a window (F2)"))
        m_window_open = !m_window_open;
    ImGui::Separator();
    draw_contents(prof, info);
}

void profiler_panel::draw_contents(profiler&                prof,
                                   const profiler_gpu_info& info)
{
    const uint32_t       window = static_cast<uint32_t>(m_window);
    const profiler_stats cpu = prof.frame_stats(profiler_timeline::cpu, window);
    const profiler_stats gpu = prof.frame_stats(profiler_timeline::gpu, window);

    ImGui::TextUnformatted(info.device);
    ImGui::Text("%.0f fps   CPU %.2f ms (max %.2f)   GPU %.2f ms (max %.2f)",
                ImGui::GetIO().Framerate, cpu.average, cpu.maximum, gpu.average,
                gpu.maximum);

    bool paused = prof.paused();
    if (ImGui::Checkbox("Pause", &paused))
        prof.set_paused(paused);
    ImGui::SameLine();
    ImGui::SetNextItemWidth(160.0f);
    ImGui::SliderInt("Average over", &m_window, 10,
                     static_cast<int>(PROFILER_HISTORY), "%d frames");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(120.0f);
    ImGui::SliderFloat("Graph", &m_graph_ms, 4.0f, 100.0f, "%.0f ms");

    draw_frame_graph(prof);

    if (ImGui::CollapsingHeader("GPU passes", ImGuiTreeNodeFlags_DefaultOpen)) {
        draw_timeline(prof, profiler_timeline::gpu);
        draw_zone_table(prof, profiler_timeline::gpu);
    }
    if (ImGui::CollapsingHeader("CPU", ImGuiTreeNodeFlags_DefaultOpen)) {
        draw_timeline(prof, profiler_timeline::cpu);
        draw_zone_table(prof, profiler_timeline::cpu);
    }
    if (ImGui::CollapsingHeader("Vulkan"))
        draw_vulkan(info);
}

void profiler_panel::draw_frame_graph(const profiler& prof) const
{
    ImDrawList*  draw   = ImGui::GetWindowDrawList();
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    const float  width  = std::max(ImGui::GetContentRegionAvail().x, 100.0f);
    const ImVec2 end(origin.x + width, origin.y + FRAME_GRAPH_HEIGHT);
    draw->AddRectFilled(origin, end, IM_COL32(20, 20, 24, 220));

    const float scale = FRAME_GRAPH_HEIGHT / std::max(m_graph_ms, 1.0f);
    // The 60 and 30 Hz budgets.
    for (const float budget : {16.667f, 33.333f}) {
        if (budget >= m_graph_ms)
            continue;
        const float y = end.y - budget * scale;
        draw->AddLine(ImVec2(origin.x, y), ImVec2(end.x, y),
                      IM_COL32(255, 255, 255, 50));
        char label[16];
        std::snprintf(label, sizeof(label), "%.1f", budget);
        draw->AddText(ImVec2(origin.x + 2.0f, y - 13.0f),
                      IM_COL32(255, 255, 255, 90), label);
    }

    const float step = width / static_cast<float>(PROFILER_HISTORY - 1);
    for (const auto& [timeline, color] :
         {std::pair{profiler_timeline::cpu, CPU_COLOR},
          std::pair{profiler_timeline::gpu, GPU_COLOR}}) {
        const uint32_t count = prof.history_size(timeline);
        ImVec2         previous{};
        for (uint32_t age = 0; age < count; ++age) {
            // Newest at the right edge.
            const float ms = std::min(prof.frame_ms(timeline, age), m_graph_ms);
            const ImVec2 point(end.x - static_cast<float>(age) * step,
                               end.y - ms * scale);
            if (age > 0)
                draw->AddLine(previous, point, color, 1.5f);
            previous = point;
        }
    }
    draw->AddText(ImVec2(end.x - 90.0f, origin.y + 2.0f), CPU_COLOR, "CPU");
    draw->AddText(ImVec2(end.x - 50.0f, origin.y + 2.0f), GPU_COLOR, "GPU");
    ImGui::Dummy(ImVec2(width, FRAME_GRAPH_HEIGHT));
}

void profiler_panel::draw_timeline(const profiler&   prof,
                                   profiler_timeline timeline) const
{
    const profiler_frame& frame = prof.latest(timeline);
    if (frame.zone_count == 0 || frame.duration_ms <= 0.0) {
        ImGui::TextDisabled(
            "No %s frames yet.",
            PROFILER_TIMELINE_NAMES[static_cast<uint32_t>(timeline)]);
        return;
    }
    uint32_t rows = 1;
    for (uint32_t i = 0; i < frame.zone_count; ++i)
        rows = std::max(rows, frame.zones[i].depth + 1);

    ImDrawList*  draw   = ImGui::GetWindowDrawList();
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    const float  width  = std::max(ImGui::GetContentRegionAvail().x, 100.0f);
    const float  height = static_cast<float>(rows) * TIMELINE_ROW_HEIGHT;
    const float  scale  = width / static_cast<float>(frame.duration_ms);
    draw->AddRectFilled(origin, ImVec2(origin.x + width, origin.y + height),
                        IM_COL32(20, 20, 24, 220));

    const ImVec2 mouse   = ImGui::GetIO().MousePos;
    int          hovered = -1;
    for (uint32_t i = 0; i < frame.zone_count; ++i) {
        const profiler_zone& zone = frame.zones[i];
        const float x0 = origin.x + static_cast<float>(zone.begin_ms) * scale;
        const float x1 = std::max(
            origin.x + static_cast<float>(zone.end_ms) * scale, x0 + 1.0f);
        const float y0 =
            origin.y + static_cast<float>(zone.depth) * TIMELINE_ROW_HEIGHT;
        const float y1 = y0 + TIMELINE_ROW_HEIGHT - 1.0f;
        draw->AddRectFilled(ImVec2(x0, y0), ImVec2(x1, y1),
                            zone_color(zone.name));
        if (x1 - x0 > 24.0f) {
            draw->PushClipRect(ImVec2(x0, y0), ImVec2(x1, y1), true);
            draw->AddText(ImVec2(x0 + 3.0f, y0 + 2.0f), IM_COL32(0, 0, 0, 255),
                          zone.name);
            draw->PopClipRect();
        }
        if (mouse.x >= x0 && mouse.x < x1 && mouse.y >= y0 && mouse.y < y1)
            hovered = static_cast<int>(i);
    }
    ImGui::Dummy(ImVec2(width, height));

    if (hovered >= 0 && ImGui::IsItemHovered()) {
        const profiler_zone& zone  = frame.zones[hovered];
        const profiler_stats stats = prof.track_stats(zone.track, m_window);
        ImGui::SetTooltip(
            "%s\n%.3f ms this frame, from %.3f ms\naverage %.3f, "
            "max %.3f ms",
            zone.name, zone.end_ms - zone.begin_ms, zone.begin_ms,
            stats.average, stats.maximum);
    }
    if (frame.dropped > 0)
        ImGui::TextDisabled("%u zones did not fit this frame", frame.dropped);
}

void profiler_panel::draw_zone_table(const profiler&   prof,
                                     profiler_timeline timeline) const
{
    const profiler_frame& frame = prof.latest(timeline);
    if (frame.zone_count == 0)
        return;
    const uint32_t       window = static_cast<uint32_t>(m_window);
    const profiler_stats total  = prof.frame_stats(timeline, window);

    constexpr ImGuiTableFlags FLAGS =
        ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV |
        ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_Resizable;
    ImGui::PushID(static_cast<int>(timeline));
    if (!ImGui::BeginTable("zones", 6, FLAGS)) {
        ImGui::PopID();
        return;
    }
    ImGui::TableSetupColumn("Zone", ImGuiTableColumnFlags_WidthStretch);
    ImGui::TableSetupColumn("Last");
    ImGui::TableSetupColumn("Avg");
    ImGui::TableSetupColumn("Max");
    ImGui::TableSetupColumn("%");
    ImGui::TableSetupColumn("History", ImGuiTableColumnFlags_WidthFixed,
                            120.0f);
    ImGui::TableHeadersRow();

    // In the order the newest frame recorded them, so nesting reads as a
    // tree; a name that repeats (a zone opened in a loop) is one row.
    for (uint32_t i = 0; i < frame.zone_count; ++i) {
        const profiler_zone& zone = frame.zones[i];
        bool                 seen = false;
        for (uint32_t j = 0; j < i && !seen; ++j)
            seen = frame.zones[j].track == zone.track;
        if (seen)
            continue;

        const profiler_stats stats = prof.track_stats(zone.track, window);
        ImGui::TableNextRow();
        ImGui::TableSetColumnIndex(0);
        ImGui::Indent(static_cast<float>(zone.depth) * 12.0f);
        ImGui::ColorButton(
            "##color", ImColor(zone_color(zone.name)),
            ImGuiColorEditFlags_NoTooltip | ImGuiColorEditFlags_NoBorder,
            ImVec2(8.0f, 8.0f));
        ImGui::SameLine();
        ImGui::TextUnformatted(zone.name);
        ImGui::Unindent(static_cast<float>(zone.depth) * 12.0f);
        ImGui::TableSetColumnIndex(1);
        ImGui::Text("%.3f", stats.last);
        ImGui::TableSetColumnIndex(2);
        ImGui::Text("%.3f", stats.average);
        ImGui::TableSetColumnIndex(3);
        ImGui::Text("%.3f", stats.maximum);
        ImGui::TableSetColumnIndex(4);
        ImGui::Text("%4.1f", total.average > 0.0f
                                 ? 100.0f * stats.average / total.average
                                 : 0.0f);
        ImGui::TableSetColumnIndex(5);
        const int history = static_cast<int>(
            std::min<uint32_t>(prof.history_size(timeline), SPARKLINE_FRAMES));
        track_series series{&prof, zone.track, history};
        ImGui::PushID(static_cast<int>(zone.track));
        ImGui::PlotLines("##history", track_sample, &series, history, 0,
                         nullptr, 0.0f, std::max(stats.maximum, 0.01f),
                         ImVec2(120.0f, 16.0f));
        ImGui::PopID();
    }
    ImGui::EndTable();
    ImGui::PopID();
}

void profiler_panel::draw_vulkan(const profiler_gpu_info& info)
{
    ImGui::Text("Swapchain: %u images, %s", info.swapchain_images,
                info.swapchain_images > 0
                    ? PRESENT_MODE_NAMES[static_cast<uint32_t>(info.present)]
                    : "none (offscreen)");
    ImGui::Text("Shaders: %u from the SPIR-V cache, %u compiled",
                info.shaders_cached, info.shaders_compiled);
    if (info.validation_errors > 0)
        ImGui::TextColored(ImVec4(1.0f, 0.4f, 0.3f, 1.0f),
                           "Validation errors: %u (see the log)",
                           info.validation_errors);

    const gpu_frame_stats& s = info.frame;
    if (ImGui::BeginTable("frame", 4, ImGuiTableFlags_SizingFixedFit)) {
        const auto cell = [](const char* name, uint32_t value) {
            ImGui::TableNextColumn();
            ImGui::TextDisabled("%s", name);
            ImGui::TableNextColumn();
            ImGui::Text("%u", value);
        };
        cell("Render passes", s.render_passes);
        cell("Compute passes", s.compute_passes);
        cell("Draws", s.draws);
        cell("Indirect draws", s.indirect_draws);
        cell("Dispatches", s.dispatches);
        cell("Pipeline binds", s.pipeline_binds);
        cell("Binding tables", s.binding_tables);
        cell("Barriers", s.barriers);
        cell("Uniform KB", s.uniform_bytes / 1024);
        cell("Copied KB", s.copy_bytes / 1024);
        ImGui::EndTable();
    }

    ImGui::Text("Memory: %u allocations, %.1f MB", info.memory.allocation_count,
                megabytes(info.memory.allocated_bytes));
    for (uint32_t i = 0; i < info.memory.heap_count; ++i) {
        const gpu_memory_heap& heap = info.memory.heaps[i];
        if (heap.budget == 0)
            continue;
        char overlay[96];
        std::snprintf(overlay, sizeof(overlay), "heap %u %s: %.0f / %.0f MB", i,
                      heap.device_local ? "(VRAM)" : "(system)",
                      megabytes(heap.usage), megabytes(heap.budget));
        ImGui::ProgressBar(static_cast<float>(static_cast<double>(heap.usage) /
                                              static_cast<double>(heap.budget)),
                           ImVec2(-1.0f, 0.0f), overlay);
    }
}

}  // namespace lumi
