#pragma once

#include <cstdint>
#include <string>

namespace lumi {

// Process-wide facts from the OS, via SDL. Free functions because there is
// nothing to own: each call asks SDL directly.

// Milliseconds since SDL was initialised.
[[nodiscard]] uint64_t get_ticks_ms();

// Directory holding the executable, with a trailing separator. Art and
// shaders are staged next to the binary, so content paths start here.
[[nodiscard]] std::string get_base_path();

// Where shader sources are read from: the source tree when this build can see
// it (so hot reload picks up edits without a rebuild), else the staged copy.
[[nodiscard]] std::string get_shader_dir();

// Where prefab files live: assets/prefabs in the source tree when this build
// can see it (so prefabs made in the editor are saved into the project),
// else the staged copy next to the executable.
[[nodiscard]] std::string get_prefab_dir();

// Where shaders resolve their #includes: src/shared in the source tree, or
// its staged copy.
[[nodiscard]] std::string get_shader_include_dir();

}  // namespace lumi
