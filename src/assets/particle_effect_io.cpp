
#include "assets/particle_effect_io.hpp"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <sstream>
#include <vector>

#include "assets/assets.hpp"
#include "core/log.hpp"

namespace lumi {

namespace {

// ---- The field table ---------------------------------------------------------

// offsetof with a nested member path: every type here is standard layout.
#define LUMI_EFFECT_FIELD(member, type, group, help)                         \
    particle_effect_field                                                    \
    {                                                                        \
        #member, effect_field_type::type,                                    \
            static_cast<uint32_t>(offsetof(particle_effect, member)), group, \
            help                                                             \
    }
#define LUMI_EFFECT_ENUM(member, table, count, group, help)                  \
    particle_effect_field                                                    \
    {                                                                        \
        #member, effect_field_type::enum_value,                              \
            static_cast<uint32_t>(offsetof(particle_effect, member)), group, \
            help, table, count                                               \
    }

constexpr const char* EMISSION  = "Emission";
constexpr const char* BIRTH     = "Birth";
constexpr const char* OVER_LIFE = "Over life";
constexpr const char* FORCES    = "Forces";
constexpr const char* COLLISION = "Collision";
constexpr const char* CHILDREN  = "Sub-emitters";
constexpr const char* LOOK      = "Look";
constexpr const char* VOLUME    = "Volume";

const particle_effect_field FIELDS[] = {
    LUMI_EFFECT_FIELD(emission.rate, f32, EMISSION,
                      "Particles per second, continuously."),
    LUMI_EFFECT_FIELD(emission.duration, f32, EMISSION,
                      "Seconds per emitter cycle; 0 is one endless cycle."),
    LUMI_EFFECT_FIELD(
        emission.looping, boolean, EMISSION,
        "Restart the cycle when it ends; off goes quiet after one."),
    particle_effect_field{
        "burst", effect_field_type::bursts,
        static_cast<uint32_t>(offsetof(particle_effect, emission)), EMISSION,
        "time count cycles interval: count particles at time "
        "into each cycle, cycles times (0: all cycle long)."},
    LUMI_EFFECT_FIELD(emission.light.enabled, boolean, EMISSION,
                      "A real light at the emitter: sharp and exact, for a "
                      "torch or a fireball. Particle light is soft."),
    LUMI_EFFECT_FIELD(emission.light.color, color3, EMISSION, "sRGB."),
    LUMI_EFFECT_FIELD(emission.light.intensity, f32, EMISSION, ""),
    LUMI_EFFECT_FIELD(emission.light.range, f32, EMISSION, "World units."),
    LUMI_EFFECT_FIELD(emission.light.flicker, f32, EMISSION,
                      "How much the intensity wavers, 0..1."),
    LUMI_EFFECT_FIELD(emission.light.flicker_speed, f32, EMISSION, ""),

    LUMI_EFFECT_FIELD(lifetime, float2, BIRTH,
                      "Seconds, random in [min, max]."),
    LUMI_EFFECT_FIELD(speed, float2, BIRTH,
                      "Units per second, random in [min, max]."),
    LUMI_EFFECT_FIELD(inherit_velocity, f32, BIRTH,
                      "Share of the emitter's own velocity particles keep."),
    LUMI_EFFECT_ENUM(shape, PARTICLE_SHAPE_NAMES, PARTICLE_SHAPE_COUNT, BIRTH,
                     "Where particles appear and which way they leave."),
    LUMI_EFFECT_FIELD(shape_size, float3, BIRTH,
                      "Sphere/circle/cone: x = radius. Box: size. Line: the "
                      "segment. Rect edge: x by y."),
    LUMI_EFFECT_FIELD(shape_thickness, f32, BIRTH,
                      "0 = on the surface only, 1 = anywhere inside."),
    LUMI_EFFECT_FIELD(direction, float3, BIRTH,
                      "Axis of point, cone, box, line; facing of circle."),
    LUMI_EFFECT_FIELD(spread_degrees, f32, BIRTH,
                      "Random angle away from the shape's direction."),
    LUMI_EFFECT_FIELD(lane_locked, boolean, BIRTH,
                      "Stay on the emitter's depth lane: no motion along z."),
    LUMI_EFFECT_FIELD(rotation_degrees, float2, BIRTH,
                      "Initial rotation, random in [min, max]."),

    LUMI_EFFECT_FIELD(color, color_track, OVER_LIFE,
                      "sRGB and alpha: random between min and max, times the "
                      "gradient over life."),
    LUMI_EFFECT_FIELD(size, track, OVER_LIFE, "Quad size, world units."),
    LUMI_EFFECT_FIELD(size_axes, float2, OVER_LIFE,
                      "Multiplies size per quad axis: (1, 3) is three times "
                      "taller than wide."),
    LUMI_EFFECT_FIELD(rotation_speed, track, OVER_LIFE, "Degrees per second."),
    LUMI_EFFECT_FIELD(emission_intensity, track, OVER_LIFE,
                      "HDR brightness of the particle itself. Solid particles: "
                      "glow added to their lit colour (0 = none)."),
    LUMI_EFFECT_FIELD(light_intensity, track, OVER_LIFE,
                      "Light thrown on the surroundings through the light "
                      "volume; 0 throws none."),
    LUMI_EFFECT_FIELD(light_radius, track, OVER_LIFE,
                      "How far that light reaches, world units (capped by the "
                      "Look tab's max light radius)."),
    LUMI_EFFECT_FIELD(speed_scale, track, OVER_LIFE,
                      "Multiplies the speed particles move at, keeping their "
                      "velocity: a burst that slows to a hover."),
    LUMI_EFFECT_FIELD(drag, track, OVER_LIFE,
                      "Velocity lost per second, as a fraction."),
    LUMI_EFFECT_FIELD(noise_strength, track, OVER_LIFE,
                      "Curl-noise turbulence, units per second squared."),

    LUMI_EFFECT_FIELD(gravity, float3, FORCES, "Units per second squared."),
    LUMI_EFFECT_FIELD(noise_frequency, f32, FORCES,
                      "Turbulence cycles per world unit."),
    LUMI_EFFECT_FIELD(
        noise_scroll, f32, FORCES,
        "How fast the turbulence field drifts, units per second."),
    LUMI_EFFECT_FIELD(noise_octaves, u32, FORCES,
                      "1..3 layers of finer turbulence."),
    LUMI_EFFECT_FIELD(force_field_mask, u32, FORCES,
                      "Force-field layers that push these particles: bit n "
                      "is layer n."),

    LUMI_EFFECT_ENUM(collision, PARTICLE_COLLISION_NAMES,
                     PARTICLE_COLLISION_COUNT, COLLISION,
                     "Against last frame's depth: whatever the camera saw."),
    LUMI_EFFECT_FIELD(restitution, f32, COLLISION,
                      "Bounce: share of the speed into the surface kept."),
    LUMI_EFFECT_FIELD(friction, f32, COLLISION,
                      "Bounce: share of the sliding speed lost."),
    LUMI_EFFECT_FIELD(collision_thickness, f32, COLLISION,
                      "How far behind a surface still hits it."),

    LUMI_EFFECT_FIELD(on_spawn.effect, effect, CHILDREN,
                      "Fired once when a particle is born."),
    LUMI_EFFECT_FIELD(on_spawn.count, u32, CHILDREN, ""),
    LUMI_EFFECT_FIELD(on_death.effect, effect, CHILDREN,
                      "Fired where a particle dies."),
    LUMI_EFFECT_FIELD(on_death.count, u32, CHILDREN, ""),
    LUMI_EFFECT_FIELD(on_collision.effect, effect, CHILDREN,
                      "Fired where a particle hits the scene hard enough."),
    LUMI_EFFECT_FIELD(on_collision.count, u32, CHILDREN, ""),

    LUMI_EFFECT_ENUM(blend, PARTICLE_BLEND_NAMES, PARTICLE_BLEND_COUNT, LOOK,
                     "additive: glow, unsorted. alpha: sorted, can be lit. "
                     "solid: into the G-buffer, lit and shadowed. volume: "
                     "not drawn; injects volumetric smoke (Volume fields)."),
    LUMI_EFFECT_ENUM(orient, PARTICLE_ORIENT_NAMES, PARTICLE_ORIENT_COUNT, LOOK,
                     "Which way the quad faces."),
    LUMI_EFFECT_FIELD(stretch, f32, LOOK,
                      "velocity_stretch: extra length per unit of speed."),
    LUMI_EFFECT_FIELD(orient_axis, float3, LOOK,
                      "fixed_axis: the quad's normal."),
    LUMI_EFFECT_ENUM(sprite_shape, PARTICLE_SPRITE_SHAPE_NAMES,
                     PARTICLE_SPRITE_SHAPE_COUNT, LOOK,
                     "Drawn when there is no texture."),
    LUMI_EFFECT_FIELD(texture, texture, LOOK, "A sheet of flipbook frames."),
    LUMI_EFFECT_FIELD(flipbook_columns, u32, LOOK, ""),
    LUMI_EFFECT_FIELD(flipbook_rows, u32, LOOK, ""),
    LUMI_EFFECT_FIELD(flipbook_frames, u32, LOOK, ""),
    LUMI_EFFECT_ENUM(flipbook_mode, PARTICLE_FLIPBOOK_MODE_NAMES,
                     PARTICLE_FLIPBOOK_MODE_COUNT, LOOK,
                     "Once over the particle's life, or at flipbook_fps."),
    LUMI_EFFECT_FIELD(flipbook_fps, f32, LOOK, ""),
    LUMI_EFFECT_FIELD(frame_blend, boolean, LOOK,
                      "Cross-fade between frames instead of cutting."),
    LUMI_EFFECT_FIELD(soft_fade, f32, LOOK,
                      "Fade out this close to the surface behind, world "
                      "units; 0 cuts hard."),
    LUMI_EFFECT_FIELD(lit, boolean, LOOK,
                      "Alpha particles take the scene's light instead of "
                      "showing their colour as is."),
    LUMI_EFFECT_FIELD(pixel_snap, boolean, LOOK,
                      "Snap to the art-pixel grid and draw in whole art "
                      "pixels."),
    LUMI_EFFECT_FIELD(casts_shadow, boolean, LOOK,
                      "Alpha and solid particles cast sun shadows."),

    LUMI_EFFECT_FIELD(volume.density, track, VOLUME,
                      "blend = volume: smoke density added per second at "
                      "the brush's centre (it reaches half its size)."),
    LUMI_EFFECT_FIELD(volume.heat, track, VOLUME,
                      "Heat added per second: rises, and glows with the "
                      "medium's glow."),
    LUMI_EFFECT_FIELD(volume.expansion, track, VOLUME,
                      "How hard the smoke pushes outwards to fill the space "
                      "around it, 1/s."),
    LUMI_EFFECT_FIELD(volume.soot, f32, VOLUME,
                      "0 clean white smoke .. 1 black soot that swallows "
                      "light."),
    LUMI_EFFECT_FIELD(volume.half_life, f32, VOLUME,
                      "Seconds for this smoke's density to halve."),
    LUMI_EFFECT_FIELD(volume.transfer, f32, VOLUME,
                      "0..1: how strongly the brush's velocity pushes the "
                      "smoke."),
    LUMI_EFFECT_FIELD(volume.follow, f32, VOLUME,
                      "0..1: how much the smoke's flow carries the brush."),
};

#undef LUMI_EFFECT_FIELD
#undef LUMI_EFFECT_ENUM

// ---- Writing -----------------------------------------------------------------

void write_float(std::string& out, float value)
{
    char       buffer[32];
    const auto result = std::to_chars(buffer, buffer + sizeof(buffer), value);
    out.append(buffer, result.ptr);
}

void write_floats(std::string& out, const float* values, int count)
{
    for (int i = 0; i < count; ++i) {
        if (i > 0)
            out += ' ';
        write_float(out, values[i]);
    }
}

void write_name(std::string& out, std::span<const std::string> names,
                uint32_t index)
{
    if (index < names.size() && !names[index].empty())
        out += names[index];
    else
        out += "none";
}

void write_curve(std::string& out, const char* name, const char* suffix,
                 const particle_curve& curve, int components)
{
    if (curve.key_count == 0)
        return;
    out += name;
    out += suffix;
    out += " = ";
    for (uint32_t k = 0; k < curve.key_count && k < PARTICLE_CURVE_MAX_KEYS;
         ++k) {
        if (k > 0)
            out += ", ";
        write_float(out, curve.keys[k].t);
        out += ": ";
        write_floats(out, &curve.keys[k].value.x, components);
    }
    out += '\n';
}

void write_field(std::string& out, const particle_effect_field& field,
                 const std::byte* base, const particle_effect_names& names)
{
    const std::byte* data   = base + field.offset;
    const auto*      floats = reinterpret_cast<const float*>(data);
    const auto       line   = [&]() -> std::string& {
        out += field.name;
        out += " = ";
        return out;
    };

    switch (field.type) {
        case effect_field_type::f32:
            write_floats(line(), floats, 1);
            break;
        case effect_field_type::float2:
            write_floats(line(), floats, 2);
            break;
        case effect_field_type::float3:
        case effect_field_type::color3:
            write_floats(line(), floats, 3);
            break;
        case effect_field_type::boolean:
            line() += *reinterpret_cast<const bool*>(data) ? "true" : "false";
            break;
        case effect_field_type::u32:
            line() += std::to_string(*reinterpret_cast<const uint32_t*>(data));
            break;
        case effect_field_type::enum_value: {
            const uint32_t value = *reinterpret_cast<const uint32_t*>(data);
            line() += value < field.name_count ? field.names[value] : "?";
            break;
        }
        case effect_field_type::texture:
            write_name(line(), names.textures,
                       reinterpret_cast<const texture_handle*>(data)->index);
            break;
        case effect_field_type::effect:
            write_name(
                line(), names.effects,
                reinterpret_cast<const particle_effect_handle*>(data)->index);
            break;
        case effect_field_type::track: {
            const auto& track = *reinterpret_cast<const particle_track*>(data);
            write_float(line(), track.min);
            if (track.max != track.min) {
                out += ' ';
                write_float(out, track.max);
            }
            out += '\n';
            write_curve(out, field.name, ".curve", track.curve, 1);
            if (track.random_between_curves)
                write_curve(out, field.name, ".curve_b", track.curve_b, 1);
            return;
        }
        case effect_field_type::color_track: {
            const auto& track =
                *reinterpret_cast<const particle_color_track*>(data);
            write_floats(line(), &track.min.x, 4);
            const bool same =
                track.min.x == track.max.x && track.min.y == track.max.y &&
                track.min.z == track.max.z && track.min.w == track.max.w;
            if (!same) {
                out += "  ";
                write_floats(out, &track.max.x, 4);
            }
            out += '\n';
            write_curve(out, field.name, ".gradient", track.gradient, 4);
            if (track.random_between_gradients)
                write_curve(out, field.name, ".gradient_b", track.gradient_b,
                            4);
            return;
        }
        case effect_field_type::bursts: {
            const auto& emission =
                *reinterpret_cast<const particle_emission*>(data);
            for (uint32_t b = 0;
                 b < emission.burst_count && b < PARTICLE_MAX_BURSTS; ++b) {
                const particle_burst& burst = emission.bursts[b];
                write_float(line(), burst.time);
                out += ' ' + std::to_string(burst.count) + ' ' +
                       std::to_string(burst.cycles) + ' ';
                write_float(out, burst.interval);
                out += '\n';
            }
            return;
        }
    }
    out += '\n';
}

// ---- Reading -----------------------------------------------------------------

std::string_view trim(std::string_view s)
{
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front())))
        s.remove_prefix(1);
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back())))
        s.remove_suffix(1);
    return s;
}

// Splits on whitespace into at most `max` tokens; returns how many there
// were, or max + 1 when there were too many.
size_t split(std::string_view values, std::string_view* tokens, size_t max)
{
    size_t count = 0;
    while (true) {
        values = trim(values);
        if (values.empty())
            return count;
        if (count == max)
            return max + 1;
        size_t end = 0;
        while (end < values.size() &&
               !std::isspace(static_cast<unsigned char>(values[end])))
            ++end;
        tokens[count++] = values.substr(0, end);
        values.remove_prefix(end);
    }
}

bool parse_float(std::string_view token, float& out)
{
    const auto result =
        std::from_chars(token.data(), token.data() + token.size(), out);
    return result.ec == std::errc{} &&
           result.ptr == token.data() + token.size();
}

bool parse_u32(std::string_view token, uint32_t& out)
{
    const auto result =
        std::from_chars(token.data(), token.data() + token.size(), out);
    return result.ec == std::errc{} &&
           result.ptr == token.data() + token.size();
}

bool parse_floats(std::string_view values, float* out, size_t count,
                  std::string& error)
{
    std::string_view tokens[8];
    if (split(values, tokens, 8) != count) {
        error = "expected " + std::to_string(count) + " number(s)";
        return false;
    }
    for (size_t i = 0; i < count; ++i) {
        if (!parse_float(tokens[i], out[i])) {
            error = "'" + std::string(tokens[i]) + "' is not a number";
            return false;
        }
    }
    return true;
}

bool parse_name(std::string_view token, std::span<const std::string> names,
                uint32_t& index, std::string& error)
{
    if (token == "none") {
        index = INVALID_INDEX;
        return true;
    }
    for (size_t i = 0; i < names.size(); ++i) {
        if (names[i] == token) {
            index = static_cast<uint32_t>(i);
            return true;
        }
    }
    error = "no loaded asset named '" + std::string(token) + "'";
    return false;
}

// "t: v, t: v" (scalar) or "t: r g b a, ..." (colour; alpha may be left
// out).
bool parse_curve(std::string_view text, bool color, particle_curve& curve,
                 std::string& error)
{
    curve = {};
    while (!trim(text).empty()) {
        const size_t     comma = text.find(',');
        std::string_view key   = trim(text.substr(0, comma));
        text = comma == std::string_view::npos ? std::string_view{}
                                               : text.substr(comma + 1);

        const size_t colon = key.find(':');
        if (colon == std::string_view::npos) {
            error = "a curve key is 't: value'";
            return false;
        }
        if (curve.key_count == PARTICLE_CURVE_MAX_KEYS) {
            error = "a curve has at most " +
                    std::to_string(PARTICLE_CURVE_MAX_KEYS) + " keys";
            return false;
        }
        particle_curve_key& k = curve.keys[curve.key_count];
        if (!parse_float(trim(key.substr(0, colon)), k.t)) {
            error = "'" + std::string(key.substr(0, colon)) + "' is not a time";
            return false;
        }
        std::string_view tokens[5];
        const size_t     count = split(key.substr(colon + 1), tokens, 4);
        const size_t     want  = color ? 4 : 1;
        if (count != want && !(color && count == 3)) {
            error = color ? "a gradient key is 't: r g b [a]'"
                          : "a curve key is 't: value'";
            return false;
        }
        float* v = &k.value.x;
        for (size_t i = 0; i < count; ++i) {
            if (!parse_float(tokens[i], v[i])) {
                error = "'" + std::string(tokens[i]) + "' is not a number";
                return false;
            }
        }
        if (!color)
            k.value = {v[0], v[0], v[0], v[0]};
        ++curve.key_count;
    }
    sort_particle_curve(curve);
    return true;
}

const particle_effect_field* find_field(std::string_view name)
{
    for (const particle_effect_field& field : FIELDS)
        if (name == field.name)
            return &field;
    return nullptr;
}

bool read_field(const particle_effect_field& field, std::string_view values,
                std::byte* base, const particle_effect_names& names,
                std::string& error)
{
    std::byte*       data   = base + field.offset;
    auto*            floats = reinterpret_cast<float*>(data);
    std::string_view tokens[9];
    const size_t     count = split(values, tokens, 8);

    switch (field.type) {
        case effect_field_type::f32:
            return parse_floats(values, floats, 1, error);
        case effect_field_type::float2:
            // One value for a range means exactly that value.
            if (count == 1 && parse_floats(values, floats, 1, error)) {
                floats[1] = floats[0];
                return true;
            }
            return parse_floats(values, floats, 2, error);
        case effect_field_type::float3:
        case effect_field_type::color3:
            return parse_floats(values, floats, 3, error);
        case effect_field_type::boolean:
            if (count == 1 && (tokens[0] == "true" || tokens[0] == "false")) {
                *reinterpret_cast<bool*>(data) = tokens[0] == "true";
                return true;
            }
            error = "expected true or false";
            return false;
        case effect_field_type::u32:
            if (count == 1 &&
                parse_u32(tokens[0], *reinterpret_cast<uint32_t*>(data)))
                return true;
            error = "expected a whole number";
            return false;
        case effect_field_type::enum_value:
            for (uint32_t i = 0; count == 1 && i < field.name_count; ++i) {
                if (tokens[0] == field.names[i]) {
                    *reinterpret_cast<uint32_t*>(data) = i;
                    return true;
                }
            }
            error = "not a valid " + std::string(field.name);
            return false;
        case effect_field_type::texture:
            if (count != 1)
                error = "expected one name";
            return count == 1 &&
                   parse_name(tokens[0], names.textures,
                              reinterpret_cast<texture_handle*>(data)->index,
                              error);
        case effect_field_type::effect:
            if (count != 1)
                error = "expected one name";
            return count == 1 &&
                   parse_name(
                       tokens[0], names.effects,
                       reinterpret_cast<particle_effect_handle*>(data)->index,
                       error);
        case effect_field_type::track: {
            auto& track = *reinterpret_cast<particle_track*>(data);
            float range[2];
            if (count == 1 && parse_floats(values, range, 1, error)) {
                track.min = track.max = range[0];
                return true;
            }
            if (count == 2 && parse_floats(values, range, 2, error)) {
                track.min = range[0];
                track.max = range[1];
                return true;
            }
            error = "a track is 'value' or 'min max'";
            return false;
        }
        case effect_field_type::color_track: {
            auto& track = *reinterpret_cast<particle_color_track*>(data);
            float rgba[8];
            if (count == 4 && parse_floats(values, rgba, 4, error)) {
                track.min = track.max = {rgba[0], rgba[1], rgba[2], rgba[3]};
                return true;
            }
            if (count == 8 && parse_floats(values, rgba, 8, error)) {
                track.min = {rgba[0], rgba[1], rgba[2], rgba[3]};
                track.max = {rgba[4], rgba[5], rgba[6], rgba[7]};
                return true;
            }
            error = "a colour track is 'r g b a' or 'r g b a  r g b a'";
            return false;
        }
        case effect_field_type::bursts: {
            auto& emission = *reinterpret_cast<particle_emission*>(data);
            if (emission.burst_count >= PARTICLE_MAX_BURSTS) {
                error = "at most " + std::to_string(PARTICLE_MAX_BURSTS) +
                        " bursts";
                return false;
            }
            particle_burst& burst = emission.bursts[emission.burst_count];
            if (count != 4 || !parse_float(tokens[0], burst.time) ||
                !parse_u32(tokens[1], burst.count) ||
                !parse_u32(tokens[2], burst.cycles) ||
                !parse_float(tokens[3], burst.interval)) {
                error = "a burst is 'time count cycles interval'";
                return false;
            }
            ++emission.burst_count;
            return true;
        }
    }
    return false;
}

// A curve line: `track.curve`, `track.curve_b`, `color.gradient`,
// `color.gradient_b`. Returns false when `key` is not one.
bool read_curve_line(std::string_view key, std::string_view values,
                     std::byte* base, bool& ok, std::string& error)
{
    struct suffix_kind {
        std::string_view suffix;
        bool             second;
    };
    constexpr suffix_kind SUFFIXES[] = {{".curve_b", true},
                                        {".curve", false},
                                        {".gradient_b", true},
                                        {".gradient", false}};
    for (const suffix_kind& s : SUFFIXES) {
        if (key.size() <= s.suffix.size() ||
            key.substr(key.size() - s.suffix.size()) != s.suffix)
            continue;
        const particle_effect_field* field =
            find_field(key.substr(0, key.size() - s.suffix.size()));
        if (!field || (field->type != effect_field_type::track &&
                       field->type != effect_field_type::color_track))
            return false;

        std::byte* data = base + field->offset;
        if (field->type == effect_field_type::track) {
            auto& track = *reinterpret_cast<particle_track*>(data);
            ok = parse_curve(values, false,
                             s.second ? track.curve_b : track.curve, error);
            if (s.second)
                track.random_between_curves = true;
        } else {
            auto& track = *reinterpret_cast<particle_color_track*>(data);
            ok = parse_curve(values, true,
                             s.second ? track.gradient_b : track.gradient,
                             error);
            if (s.second)
                track.random_between_gradients = true;
        }
        return true;
    }
    return false;
}

}  // namespace

std::span<const particle_effect_field> particle_effect_fields()
{
    return FIELDS;
}

std::string write_particle_effect_text(const particle_effect&       effect,
                                       const particle_effect_names& names)
{
    std::string      out;
    const char*      group = nullptr;
    const std::byte* base  = reinterpret_cast<const std::byte*>(&effect);
    for (const particle_effect_field& field : FIELDS) {
        if (!group || std::strcmp(group, field.group) != 0) {
            if (group)
                out += '\n';
            out += "# ";
            out += field.group;
            out += '\n';
            group = field.group;
        }
        write_field(out, field, base, names);
    }
    return out;
}

std::optional<particle_effect> read_particle_effect_text(
    std::string_view text, const particle_effect_names& names,
    std::string& error)
{
    particle_effect effect{};
    auto*           base       = reinterpret_cast<std::byte*>(&effect);
    int             line_index = 0;

    while (!text.empty()) {
        ++line_index;
        const size_t     end  = text.find('\n');
        std::string_view line = text.substr(0, end);
        text = end == std::string_view::npos ? std::string_view{}
                                             : text.substr(end + 1);
        if (const size_t hash = line.find('#'); hash != std::string_view::npos)
            line = line.substr(0, hash);
        line = trim(line);
        if (line.empty())
            continue;

        const size_t equals = line.find('=');
        if (equals == std::string_view::npos) {
            error = "line " + std::to_string(line_index) +
                    ": expected 'name = value'";
            return std::nullopt;
        }
        const std::string_view key    = trim(line.substr(0, equals));
        const std::string_view values = trim(line.substr(equals + 1));

        std::string why;
        bool        ok = false;
        if (!read_curve_line(key, values, base, ok, why)) {
            const particle_effect_field* field = find_field(key);
            if (!field) {
                error = "line " + std::to_string(line_index) +
                        ": no field named '" + std::string(key) + "'";
                return std::nullopt;
            }
            ok = read_field(*field, values, base, names, why);
        }
        if (!ok) {
            error = "line " + std::to_string(line_index) + ": " +
                    std::string(key) + ": " + why;
            return std::nullopt;
        }
    }
    return effect;
}

bool save_particle_effect_file(const std::filesystem::path& path,
                               const particle_effect&       effect,
                               const particle_effect_names& names,
                               std::string&                 error)
{
    std::error_code ec;
    std::filesystem::create_directories(path.parent_path(), ec);
    std::ofstream file(path, std::ios::binary);
    if (!file) {
        error = "cannot write " + path.string();
        return false;
    }
    file << "# " << path.filename().string() << '\n'
         << write_particle_effect_text(effect, names);
    return static_cast<bool>(file);
}

size_t load_particle_effects(assets&                      asset_store,
                             const std::filesystem::path& dir)
{
    std::vector<std::filesystem::path> files;
    std::error_code                    ec;
    for (const auto& entry : std::filesystem::directory_iterator(dir, ec))
        if (entry.path().extension() == PARTICLE_EFFECT_EXTENSION)
            files.push_back(entry.path());
    std::sort(files.begin(), files.end());

    // Names first, so a sub-emitter may name a file read after its own.
    for (const std::filesystem::path& file : files)
        asset_store.add_particle_effect(file.stem().string(),
                                        particle_effect{});

    const particle_effect_names names{asset_store.texture_names(),
                                      asset_store.particle_effect_names()};
    size_t                      loaded = 0;
    for (const std::filesystem::path& file : files) {
        std::ifstream      in(file, std::ios::binary);
        std::ostringstream text;
        text << in.rdbuf();

        std::string                    error;
        std::optional<particle_effect> effect =
            read_particle_effect_text(text.str(), names, error);
        if (!effect) {
            log_error("particles: {}: {}", file.filename().string().c_str(),
                      error.c_str());
            continue;
        }
        *asset_store.get_particle_effect(
            asset_store.find_particle_effect(file.stem().string())) = *effect;
        ++loaded;
    }
    asset_store.mark_particle_effects_changed();
    return loaded;
}

}  // namespace lumi
