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

// Where scene files live: assets/scenes in the source tree when this build
// can see it (so scenes saved in the editor land in the project), else the
// staged copy next to the executable.
[[nodiscard]] std::string get_scene_dir();

// Where shaders resolve their #includes: src/shared in the source tree, or
// its staged copy.
[[nodiscard]] std::string get_shader_include_dir();

// Where particle effect files live: assets/particles in the source tree when
// this build can see it (so effects saved from the editor land in the
// project), else the staged copy next to the executable.
[[nodiscard]] std::string get_particle_dir();

// Where the shipped input bindings live (default.bindings): assets/input in
// the source tree when this build can see it, else the staged copy.
[[nodiscard]] std::string get_input_dir();

// The player's bindings override, input.bindings in SDL's per-user pref
// directory. It may not exist; empty when SDL cannot give the directory.
[[nodiscard]] std::string get_user_bindings_path();

// Where compiled SPIR-V is cached between runs: shader_cache/ next to the
// executable, outside the source tree (build/ is not part of the repo).
// Created on first use; deleting it only costs one cold start.
[[nodiscard]] std::string get_shader_cache_dir();

// Write time of `file` in get_shader_dir(), as a raw tick count; 0 when it
// cannot be read, so a deleted-then-restored shader counts as changed.
[[nodiscard]] int64_t get_shader_write_time(const char* file);

// Newest write time across the shared CPU/GPU headers. Every shader may
// #include them, so a change there makes every shader stale at once.
[[nodiscard]] int64_t get_shared_header_write_time();

}  // namespace lumi
