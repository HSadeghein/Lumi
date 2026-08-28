#pragma once

#include <string>

#include "assets/mesh_data.hpp"

namespace lumi {

// Loads a glTF 2.0 file (.gltf or .glb, auto-detected) into a single mesh.
//
// Every triangle primitive reachable from the file's default scene is baked
// into one vertex/index buffer pair in the file's own coordinate system
// (right-handed, Y up, -Z forward), with each node's world transform applied to
// the positions and normals it contributes. Non-triangle primitives (points and
// lines) are skipped; strips and fans are converted to triangle lists. Skinning,
// morph targets and animation are ignored — this is a static-geometry loader.
//
// Returns false and leaves `out` untouched if the file cannot be parsed or
// contains no triangle geometry.
[[nodiscard]] bool load_gltf_mesh(const std::string& path, mesh_data& out);

}  // namespace lumi
