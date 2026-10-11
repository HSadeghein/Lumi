#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>

#include "core/particle_effect.hpp"

namespace lumi {

class assets;

// Particle effect files: one effect per text file, named by its file name,
// readable and editable by hand.
//
//   # sparks.particle
//   emission.rate = 40
//   burst = 0 30 1 0.5              # time count cycles interval
//   lifetime = 0.4 0.9              # min max (one value: exactly that)
//   color = 1 0.9 0.6 1             # min (and max, when 4 more follow)
//   color.gradient = 0: 1 1 1 1, 1: 1 0.3 0 0
//   size = 3                        # a track: one value, or min max
//   size.curve = 0: 1, 1: 0         # t: value, comma-separated keys
//   size.curve_b = 0: 1, 1: 0.5     # present: random between the two
//   texture = none
//   on_death.effect = spark_burst
//
// Every field of particle_effect has a line (see particle_effect_fields);
// fields left out keep their defaults. Enums, textures and effects are
// written by name. `#` starts a comment.
//
// Load time and editor only: this allocates and parses strings.

inline constexpr std::string_view PARTICLE_EFFECT_EXTENSION = ".particle";

// What one field of particle_effect holds, so the reader, the writer and the
// editor can each handle every field from one table.
enum class effect_field_type : uint32_t {
    f32,
    float2,
    float3,
    color3,  // sRGB float3, edited with a colour picker
    boolean,
    u32,
    enum_value,  // a uint32_t enum, named by `names`
    texture,
    effect,
    track,        // particle_track
    color_track,  // particle_color_track
    bursts,       // particle_emission's burst_count + bursts
};

// One authored field of particle_effect: its file name (also its label in
// the editor), where it is, which editor section it sits in, and a line of
// help shown as its tooltip. Compare groups with strcmp, not by pointer: each
// field holds its own copy of the literal, and only string pooling (/GF, so
// Release only) makes equal ones share an address.
struct particle_effect_field {
    const char*        name       = "";
    effect_field_type  type       = effect_field_type::f32;
    uint32_t           offset     = 0;
    const char*        group      = "";
    const char*        help       = "";
    const char* const* names      = nullptr;  // enum_value only
    uint32_t           name_count = 0;
};

// Every authored field, in file and editor order.
[[nodiscard]] std::span<const particle_effect_field> particle_effect_fields();

// The names handles in an effect are written as, indexed by handle.
struct particle_effect_names {
    std::span<const std::string> textures{};
    std::span<const std::string> effects{};
};

[[nodiscard]] std::string write_particle_effect_text(
    const particle_effect& effect, const particle_effect_names& names);

// Parses effect file text. On failure returns nothing and sets `error` to
// what went wrong and on which line. A texture or effect name that is not
// loaded is an error, rather than silently dropping a sub-emitter.
[[nodiscard]] std::optional<particle_effect> read_particle_effect_text(
    std::string_view text, const particle_effect_names& names,
    std::string& error);

[[nodiscard]] bool save_particle_effect_file(const std::filesystem::path& path,
                                             const particle_effect& effect,
                                             const particle_effect_names& names,
                                             std::string& error);

// Loads every .particle file in `dir` into `asset_store`, named after the
// file, in name order. Every name is registered before any file is parsed, so
// effects can name each other as sub-emitters in any order. A file that fails
// to parse is logged and left at the default effect. Returns how many files
// loaded cleanly.
size_t load_particle_effects(assets&                      asset_store,
                             const std::filesystem::path& dir);

}  // namespace lumi
