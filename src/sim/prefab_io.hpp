#pragma once

#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>

#include "sim/prefab.hpp"

namespace lumi {

// Prefab files: one prefab per text file, readable and editable by hand.
//
//   # crate.prefab
//   transform
//       size = 32 32 32
//   box_sprite
//       color = 0.55 0.4 0.25 1
//       material = pixel_art
//   collider
//       solid = true
//
// A line without `=` names a component the prefab has (the names in
// LUMI_COMPONENT_LIST); the `name = values` lines after it set that
// component's fields (see component_fields.hpp). Fields left out keep their
// defaults. Numbers are space-separated, bools are true/false, enums and
// assets are written by name, and a sprite clip is
// `row first_column frame_count fps loop`. `#` starts a comment.
//
// Load time and editor only: this allocates and parses strings.

inline constexpr std::string_view PREFAB_EXTENSION = ".prefab";

// The names of loaded assets, indexed by handle: how handles in a prefab are
// written to and read from files. Filled by the app from its asset store,
// which sim cannot see.
struct prefab_asset_names {
    std::span<const std::string> textures{};
    std::span<const std::string> meshes{};
    std::span<const std::string> particle_effects{};
};

// `p` as prefab file text, every field of every present component written
// out. An asset handle with no name becomes `none`.
[[nodiscard]] std::string write_prefab_text(const prefab&             p,
                                            const prefab_asset_names& names);

// Parses prefab file text. On failure returns nothing and sets `error` to
// what went wrong and on which line. An asset name that is not loaded is an
// error, rather than silently spawning a box where a sprite was meant.
[[nodiscard]] std::optional<prefab> read_prefab_text(
    std::string_view text, const prefab_asset_names& names, std::string& error);

// write_prefab_text / read_prefab_text to and from a file. Saving creates
// the file's folder if it is missing.
[[nodiscard]] bool save_prefab_file(const std::filesystem::path& path,
                                    const prefab&                p,
                                    const prefab_asset_names&    names,
                                    std::string&                 error);
[[nodiscard]] std::optional<prefab> load_prefab_file(
    const std::filesystem::path& path, const prefab_asset_names& names,
    std::string& error);

}  // namespace lumi
