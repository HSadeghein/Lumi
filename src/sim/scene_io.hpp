#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "core/math.hpp"
#include "sim/prefab.hpp"
#include "sim/prefab_io.hpp"
#include "sim/world.hpp"

namespace lumi {

// Scene files: a whole level - its bounds, its environment and every entity -
// as one text file, in the prefab file format (prefab_io.hpp) extended by
// three block names:
//
//   # demo.scene
//   level
//       min_x = 0
//       max_x = 2400
//   environment
//       sun_color = 1 0.86 0.68
//       ...
//   entity
//       position = 300 0 -12
//   prefab_link
//       prefab = scenery/ledge
//   transform
//       size = 110 48 48
//   box_sprite
//       ...
//
// `level` and `environment` hold the world-wide data (their fields are listed
// in component_fields.hpp). `entity` starts the next entity: its `position`
// is the transform's min corner, the one value a prefab leaves to spawning,
// and the component blocks after it are exactly a prefab file's. Every
// component an entity has is written out in full, so a scene does not change
// when a prefab it used is edited or deleted; prefab_link only records where
// the entity came from.
//
// Entities are written in creation order and loaded back in that order into
// a fresh registry, so a saved scene reloads with the same entity ids, and
// saving it again writes the same file.
//
// Load time and editor only: this allocates and parses strings.

inline constexpr std::string_view SCENE_EXTENSION = ".scene";

// One entity of a scene: its components, and where its transform's min
// corner sits.
struct scene_entity {
    prefab components{};
    float3 position{};
};

// A level as data, between a world and a file.
struct scene_data {
    world_bounds              bounds{};
    world_environment         environment{};
    std::vector<scene_entity> entities{};
};

// Everything in `w` a scene file holds, entities in creation order.
[[nodiscard]] scene_data capture_scene(const world& w);

// Replaces `w`'s level with `scene`: a fresh registry holding the scene's
// entities (runtime state starting fresh, as spawn_prefab does), its bounds
// and environment, and nothing queued from before. The prefab library is
// kept.
void load_scene(world& w, const scene_data& scene);

// `scene` as file text.
[[nodiscard]] std::string write_scene_text(const scene_data&         scene,
                                           const prefab_asset_names& names);

// Parses scene file text. On failure returns nothing and sets `error` to what
// went wrong and on which line.
[[nodiscard]] std::optional<scene_data> read_scene_text(
    std::string_view text, const prefab_asset_names& names, std::string& error);

// write_scene_text / read_scene_text to and from a file. Saving creates the
// file's folder if it is missing.
[[nodiscard]] bool save_scene_file(const std::filesystem::path& path,
                                   const scene_data&            scene,
                                   const prefab_asset_names&    names,
                                   std::string&                 error);
[[nodiscard]] std::optional<scene_data> load_scene_file(
    const std::filesystem::path& path, const prefab_asset_names& names,
    std::string& error);

}  // namespace lumi
