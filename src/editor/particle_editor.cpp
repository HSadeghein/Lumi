#include "editor/particle_editor.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <sstream>
#include <utility>

#include <imgui.h>

#include "assets/particle_effect_io.hpp"

namespace lumi {

namespace {

constexpr ImVec4 ERROR_COLOR{1.0f, 0.45f, 0.4f, 1.0f};
constexpr ImVec4 OK_COLOR{0.55f, 0.85f, 0.55f, 1.0f};
constexpr ImVec4 DIRTY_COLOR{1.0f, 0.8f, 0.35f, 1.0f};

// Samples drawn for a curve's preview plot.
constexpr int CURVE_PREVIEW_SAMPLES = 48;
// Height of a curve plot or gradient bar, in pixels.
constexpr float CURVE_PREVIEW_HEIGHT = 40.0f;

// Groups open when the panel first shows an effect.
bool group_open_by_default(const char* group)
{
    const std::string_view g = group;
    return g == "Emission" || g == "Birth" || g == "Over life";
}

void help_tooltip(const char* help)
{
    if (help && help[0] && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort))
        ImGui::SetTooltip("%s", help);
}

// Combo over `names` plus "none", writing the picked handle index.
bool name_combo(const char* label, uint32_t& index,
                std::span<const std::string> names)
{
    const char* preview = index < names.size() ? names[index].c_str() : "none";
    bool        changed = false;
    if (ImGui::BeginCombo(label, preview)) {
        if (ImGui::Selectable("none", index == INVALID_INDEX)) {
            index   = INVALID_INDEX;
            changed = true;
        }
        for (size_t i = 0; i < names.size(); ++i) {
            if (ImGui::Selectable(names[i].c_str(), index == i)) {
                index   = static_cast<uint32_t>(i);
                changed = true;
            }
        }
        ImGui::EndCombo();
    }
    return changed;
}

// A gradient as a bar of colour stops, checkered by alpha against black.
void draw_gradient_bar(const particle_curve& gradient)
{
    const ImVec2  origin   = ImGui::GetCursorScreenPos();
    const float   width    = ImGui::CalcItemWidth();
    ImDrawList*   draw     = ImGui::GetWindowDrawList();
    constexpr int SEGMENTS = 32;
    for (int s = 0; s < SEGMENTS; ++s) {
        const float  t0     = static_cast<float>(s) / SEGMENTS;
        const float  t1     = static_cast<float>(s + 1) / SEGMENTS;
        const float4 a      = sample_particle_curve(gradient, t0);
        const float4 b      = sample_particle_curve(gradient, t1);
        const auto   to_u32 = [](const float4& c) {
            // Premultiplied over black, so a fade to transparent reads as one.
            return ImGui::ColorConvertFloat4ToU32(
                ImVec4{c.x * c.w, c.y * c.w, c.z * c.w, 1.0f});
        };
        draw->AddRectFilledMultiColor(
            {origin.x + width * t0, origin.y},
            {origin.x + width * t1, origin.y + CURVE_PREVIEW_HEIGHT * 0.5f},
            to_u32(a), to_u32(b), to_u32(b), to_u32(a));
    }
    ImGui::Dummy({width, CURVE_PREVIEW_HEIGHT * 0.5f});
}

// The key editor shared by curves and gradients: one row per key with its
// time and value, a remove button, and buttons to add or clear keys. A curve
// with no keys is the constant 1 and offers to become a curve.
bool edit_curve(const char* id, particle_curve& curve, bool color)
{
    ImGui::PushID(id);
    bool changed = false;

    if (curve.key_count == 0) {
        ImGui::TextDisabled("%s: flat", id);
        ImGui::SameLine();
        if (ImGui::SmallButton("Add curve")) {
            curve.key_count = 2;
            curve.keys[0]   = {0.0f, {1.0f, 1.0f, 1.0f, 1.0f}};
            curve.keys[1]   = {1.0f, {1.0f, 1.0f, 1.0f, 1.0f}};
            changed         = true;
        }
        ImGui::PopID();
        return changed;
    }

    ImGui::TextUnformatted(id);
    if (color) {
        draw_gradient_bar(curve);
    } else {
        float samples[CURVE_PREVIEW_SAMPLES];
        float top = 1.0f;
        for (int s = 0; s < CURVE_PREVIEW_SAMPLES; ++s) {
            samples[s] =
                sample_particle_curve(
                    curve, static_cast<float>(s) / (CURVE_PREVIEW_SAMPLES - 1))
                    .x;
            top = std::max(top, samples[s]);
        }
        ImGui::PlotLines("##plot", samples, CURVE_PREVIEW_SAMPLES, 0, nullptr,
                         0.0f, top, {0.0f, CURVE_PREVIEW_HEIGHT});
    }

    uint32_t remove = PARTICLE_CURVE_MAX_KEYS;
    for (uint32_t k = 0; k < curve.key_count; ++k) {
        particle_curve_key& key = curve.keys[k];
        ImGui::PushID(static_cast<int>(k));
        ImGui::SetNextItemWidth(70.0f);
        changed |=
            ImGui::DragFloat("##t", &key.t, 0.005f, 0.0f, 1.0f, "t %.2f");
        ImGui::SameLine();
        if (color) {
            changed |= ImGui::ColorEdit4(
                "##value", &key.value.x,
                ImGuiColorEditFlags_AlphaBar | ImGuiColorEditFlags_NoInputs);
        } else {
            ImGui::SetNextItemWidth(90.0f);
            if (ImGui::DragFloat("##value", &key.value.x, 0.01f)) {
                key.value = {key.value.x, key.value.x, key.value.x,
                             key.value.x};
                changed   = true;
            }
        }
        ImGui::SameLine();
        if (ImGui::SmallButton("x"))
            remove = k;
        ImGui::PopID();
    }
    // Sorted only while nothing is being dragged, so a key dragged past
    // another does not swap rows under the mouse.
    if (!ImGui::IsAnyItemActive())
        sort_particle_curve(curve);

    if (remove < curve.key_count) {
        remove_particle_curve_key(curve, remove);
        changed = true;
    }
    if (curve.key_count < PARTICLE_CURVE_MAX_KEYS &&
        ImGui::SmallButton("+ key")) {
        // In the middle of the widest gap, where a new key is most useful.
        float at  = 0.5f;
        float gap = curve.keys[0].t;
        for (uint32_t k = 1; k < curve.key_count; ++k) {
            const float g = curve.keys[k].t - curve.keys[k - 1].t;
            if (g > gap) {
                gap = g;
                at  = (curve.keys[k].t + curve.keys[k - 1].t) * 0.5f;
            }
        }
        changed |= add_particle_curve_key(curve, at);
    }
    ImGui::SameLine();
    if (ImGui::SmallButton("Flatten")) {
        curve.key_count = 0;
        changed         = true;
    }
    ImGui::PopID();
    return changed;
}

bool edit_track(const particle_effect_field& field, particle_track& track)
{
    char summary[96];
    std::snprintf(summary, sizeof(summary), "%s  (%.3g .. %.3g%s)###%s",
                  field.name, track.min, track.max,
                  track.curve.key_count > 0 ? ", curve" : "", field.name);
    const bool open = ImGui::TreeNode(summary);
    help_tooltip(field.help);
    if (!open)
        return false;

    // min and max are adjacent floats, edited as one pair.
    bool changed = ImGui::DragFloat2("min / max", &track.min, 0.05f);
    changed |= edit_curve("curve", track.curve, false);
    if (ImGui::Checkbox("Random between two curves",
                        &track.random_between_curves)) {
        if (track.random_between_curves && track.curve_b.key_count == 0)
            track.curve_b = track.curve;
        changed = true;
    }
    if (track.random_between_curves)
        changed |= edit_curve("curve b", track.curve_b, false);
    ImGui::TreePop();
    return changed;
}

bool edit_color_track(const particle_effect_field& field,
                      particle_color_track&        track)
{
    const bool open = ImGui::TreeNode(field.name);
    help_tooltip(field.help);
    if (!open)
        return false;

    bool changed =
        ImGui::ColorEdit4("min", &track.min.x, ImGuiColorEditFlags_AlphaBar);
    changed |=
        ImGui::ColorEdit4("max", &track.max.x, ImGuiColorEditFlags_AlphaBar);
    changed |= edit_curve("gradient", track.gradient, true);
    if (ImGui::Checkbox("Random between two gradients",
                        &track.random_between_gradients)) {
        if (track.random_between_gradients && track.gradient_b.key_count == 0)
            track.gradient_b = track.gradient;
        changed = true;
    }
    if (track.random_between_gradients)
        changed |= edit_curve("gradient b", track.gradient_b, true);
    ImGui::TreePop();
    return changed;
}

bool edit_bursts(const particle_effect_field& field,
                 particle_emission&           emission)
{
    const bool open = ImGui::TreeNode(field.name);
    help_tooltip(field.help);
    if (!open)
        return false;

    bool     changed = false;
    uint32_t remove  = PARTICLE_MAX_BURSTS;
    for (uint32_t b = 0; b < emission.burst_count; ++b) {
        particle_burst& burst = emission.bursts[b];
        ImGui::PushID(static_cast<int>(b));
        ImGui::SetNextItemWidth(70.0f);
        changed |= ImGui::DragFloat("##time", &burst.time, 0.01f, 0.0f, 1000.0f,
                                    "at %.2fs");
        ImGui::SameLine();
        ImGui::SetNextItemWidth(70.0f);
        changed |= ImGui::DragScalar("##count", ImGuiDataType_U32, &burst.count,
                                     0.5f, nullptr, nullptr, "%u x");
        ImGui::SameLine();
        ImGui::SetNextItemWidth(70.0f);
        changed |=
            ImGui::DragScalar("##cycles", ImGuiDataType_U32, &burst.cycles,
                              0.1f, nullptr, nullptr, "%u times");
        ImGui::SameLine();
        ImGui::SetNextItemWidth(80.0f);
        changed |= ImGui::DragFloat("##interval", &burst.interval, 0.01f, 0.0f,
                                    100.0f, "every %.2fs");
        ImGui::SameLine();
        if (ImGui::SmallButton("x"))
            remove = b;
        ImGui::PopID();
    }
    if (remove < emission.burst_count) {
        for (uint32_t b = remove + 1; b < emission.burst_count; ++b)
            emission.bursts[b - 1] = emission.bursts[b];
        --emission.burst_count;
        changed = true;
    }
    if (emission.burst_count < PARTICLE_MAX_BURSTS &&
        ImGui::SmallButton("+ burst")) {
        emission.bursts[emission.burst_count++] = particle_burst{};
        changed                                 = true;
    }
    ImGui::TreePop();
    return changed;
}

// One field's widget. Returns whether the user changed it.
bool edit_field(const particle_effect_field& field, std::byte* base,
                const particle_effect_names& names)
{
    std::byte* data    = base + field.offset;
    auto*      floats  = reinterpret_cast<float*>(data);
    auto*      u32     = reinterpret_cast<uint32_t*>(data);
    bool       changed = false;

    switch (field.type) {
        case effect_field_type::f32:
            changed = ImGui::DragFloat(field.name, floats, 0.05f);
            break;
        case effect_field_type::float2:
            changed = ImGui::DragFloat2(field.name, floats, 0.05f);
            break;
        case effect_field_type::float3:
            changed = ImGui::DragFloat3(field.name, floats, 0.05f);
            break;
        case effect_field_type::color3:
            changed = ImGui::ColorEdit3(field.name, floats);
            break;
        case effect_field_type::boolean:
            changed =
                ImGui::Checkbox(field.name, reinterpret_cast<bool*>(data));
            break;
        case effect_field_type::u32:
            changed = ImGui::InputScalar(field.name, ImGuiDataType_U32, u32);
            break;
        case effect_field_type::enum_value: {
            int current = static_cast<int>(*u32);
            if (ImGui::Combo(field.name, &current, field.names,
                             static_cast<int>(field.name_count))) {
                *u32    = static_cast<uint32_t>(current);
                changed = true;
            }
            break;
        }
        case effect_field_type::texture:
            changed = name_combo(field.name, u32[0], names.textures);
            break;
        case effect_field_type::effect:
            changed = name_combo(field.name, u32[0], names.effects);
            break;
        case effect_field_type::track:
            return edit_track(field, *reinterpret_cast<particle_track*>(data));
        case effect_field_type::color_track:
            return edit_color_track(
                field, *reinterpret_cast<particle_color_track*>(data));
        case effect_field_type::bursts:
            return edit_bursts(field,
                               *reinterpret_cast<particle_emission*>(data));
    }
    help_tooltip(field.help);
    return changed;
}

// A name the user typed for a new effect: a plain file name.
bool valid_name(const char* name)
{
    if (!name[0])
        return false;
    for (const char* c = name; *c; ++c)
        if (*c == '/' || *c == '\\' || *c == ':' || *c == '.' || *c == ' ')
            return false;
    return true;
}

}  // namespace

particle_editor::particle_editor(std::filesystem::path dir)
    : m_dir(std::move(dir))
{}

void particle_editor::set_status(std::string message, bool is_error)
{
    m_status          = std::move(message);
    m_status_is_error = is_error;
}

void particle_editor::draw_panel(assets& asset_store, world& w,
                                 const camera& cam, const particle_stats& stats)
{
    m_dirty.resize(asset_store.particle_effect_count(), false);

    ImGui::Text("Last frame: %u batch(es), %u particle(s) asked for, %s",
                stats.batches, stats.requested,
                stats.active ? "passes running" : "idle");
    ImGui::Text("%u compute pass(es)", stats.compute_passes);

    draw_preview_controls(asset_store, w, cam);
    ImGui::Separator();
    draw_effect_list(asset_store);
    draw_file_controls(asset_store);

    if (!m_status.empty())
        ImGui::TextColored(m_status_is_error ? ERROR_COLOR : OK_COLOR, "%s",
                           m_status.c_str());

    particle_effect* effect =
        asset_store.get_particle_effect(particle_effect_handle{m_selected});
    if (!effect)
        return;

    ImGui::Separator();
    const particle_effect_names names{asset_store.texture_names(),
                                      asset_store.particle_effect_names()};
    auto*                       base    = reinterpret_cast<std::byte*>(effect);
    bool                        changed = false;
    const char*                 group   = nullptr;
    bool                        open    = false;
    for (const particle_effect_field& field : particle_effect_fields()) {
        if (!group || std::strcmp(field.group, group) != 0) {
            group = field.group;
            ImGui::SetNextItemOpen(group_open_by_default(group),
                                   ImGuiCond_FirstUseEver);
            open = ImGui::CollapsingHeader(group);
        }
        if (!open)
            continue;
        ImGui::PushID(field.name);
        changed |= edit_field(field, base, names);
        ImGui::PopID();
    }

    if (changed) {
        asset_store.mark_particle_effects_changed();
        m_dirty[m_selected] = true;
    }
}

void particle_editor::draw_preview_controls(assets& asset_store, world& w,
                                            const camera& cam)
{
    ImGui::Checkbox("Simulate in Edit mode", &m_simulate_in_edit);
    help_tooltip(
        "Keep emitters spawning while the game is in Edit mode, so an effect "
        "can be tuned where it stands.");
    ImGui::SameLine();
    if (ImGui::Button("Restart"))
        m_restart_requested = true;
    help_tooltip("Kill every live particle; emitters start over.");

    if (ImGui::Button("Place emitter")) {
        const particle_effect_handle effect{m_selected};
        if (asset_store.get_particle_effect(effect))
            m_placed.push_back(spawn_particle_emitter(w, cam.target, effect));
    }
    help_tooltip("An emitter of the selected effect where the camera looks.");
    ImGui::SameLine();
    if (ImGui::Button("Remove placed")) {
        for (const entt::entity e : m_placed)
            if (w.registry.valid(e))
                queue_destroy(w, e);
        flush_destroy_queue(w);
        m_placed.clear();
    }

    // Disturbances of the volumetric smoke, from where the player stands
    // (or where the camera looks, without one), the way gameplay would
    // queue them.
    float3 origin = cam.target;
    for (const auto& [entity, t] :
         w.registry.view<const player_tag, const transform>().each())
        origin = t.position + t.size * 0.5f;
    if (ImGui::Button("Smoke blast")) {
        smoke_impulse blast;
        blast.type     = smoke_impulse_type::blast;
        blast.from     = origin;
        blast.radius   = 120.0f;
        blast.strength = 900.0f;
        queue_smoke_impulse(w, blast);
    }
    help_tooltip("Blow the volumetric smoke open around the player.");
    ImGui::SameLine();
    if (ImGui::Button("Smoke shot")) {
        smoke_impulse shot;
        shot.type     = smoke_impulse_type::shot;
        shot.from     = origin;
        shot.to       = origin + float3{900.0f, 0.0f, 0.0f};
        shot.radius   = 10.0f;
        shot.strength = 400.0f;
        shot.lifetime = 1.5f;
        queue_smoke_impulse(w, shot);
    }
    help_tooltip(
        "Shoot a tunnel through the volumetric smoke, rightwards from "
        "the player; it closes over a second and a half.");
}

void particle_editor::draw_effect_list(assets& asset_store)
{
    const std::span<const std::string> names =
        asset_store.particle_effect_names();
    if (ImGui::BeginListBox(
            "Effects", {0.0f, 6.0f * ImGui::GetTextLineHeightWithSpacing()})) {
        for (size_t i = 0; i < names.size(); ++i) {
            const bool dirty = i < m_dirty.size() && m_dirty[i];
            if (dirty)
                ImGui::PushStyleColor(ImGuiCol_Text, DIRTY_COLOR);
            const std::string label = dirty ? names[i] + " *" : names[i];
            if (ImGui::Selectable(label.c_str(), m_selected == i))
                m_selected = static_cast<uint32_t>(i);
            if (dirty)
                ImGui::PopStyleColor();
        }
        ImGui::EndListBox();
    }
}

void particle_editor::draw_file_controls(assets& asset_store)
{
    const std::span<const std::string> names =
        asset_store.particle_effect_names();
    const particle_effect_names file_names{asset_store.texture_names(), names};
    particle_effect*            effect =
        asset_store.get_particle_effect(particle_effect_handle{m_selected});

    if (effect) {
        const std::filesystem::path path =
            m_dir /
            (names[m_selected] + std::string(PARTICLE_EFFECT_EXTENSION));
        if (ImGui::Button("Save")) {
            std::string error;
            if (save_particle_effect_file(path, *effect, file_names, error)) {
                m_dirty[m_selected] = false;
                set_status("Saved " + path.filename().string(), false);
            } else {
                set_status(error, true);
            }
        }
        ImGui::SameLine();
        if (ImGui::Button("Revert")) {
            std::ifstream      in(path, std::ios::binary);
            std::ostringstream text;
            text << in.rdbuf();
            std::string                    error;
            std::optional<particle_effect> read =
                read_particle_effect_text(text.str(), file_names, error);
            if (read) {
                *effect = *read;
                asset_store.mark_particle_effects_changed();
                m_dirty[m_selected] = false;
                set_status("Reverted " + path.filename().string(), false);
            } else {
                set_status(path.filename().string() + ": " + error, true);
            }
        }
        ImGui::SameLine();
    }

    ImGui::SetNextItemWidth(140.0f);
    ImGui::InputTextWithHint("##new", "new effect name", m_new_name,
                             sizeof(m_new_name));
    ImGui::SameLine();
    if (ImGui::Button(effect ? "New from selected" : "New")) {
        if (!valid_name(m_new_name)) {
            set_status("Name it with letters, digits and _", true);
        } else if (asset_store.find_particle_effect(m_new_name).valid()) {
            set_status(std::string("'") + m_new_name + "' already exists",
                       true);
        } else {
            const particle_effect start = effect ? *effect : particle_effect{};
            const particle_effect_handle handle =
                asset_store.add_particle_effect(m_new_name, start);
            if (handle.valid()) {
                m_selected = handle.index;
                m_dirty.resize(asset_store.particle_effect_count(), false);
                m_dirty[m_selected] = true;
                set_status(
                    std::string("Made '") + m_new_name + "'; Save writes it",
                    false);
                m_new_name[0] = '\0';
            } else {
                set_status("The effect pool is full", true);
            }
        }
    }
}

}  // namespace lumi
