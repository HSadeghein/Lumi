#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "core/math.hpp"

namespace lumi {

// Vertex layout every loaded mesh is converted to, whatever the source file
// stored. Fixed rather than derived from the file so one pipeline can draw any
// mesh: attributes the file omits get sensible defaults (zero normal/uv, white
// color) instead of changing the vertex format.
struct mesh_vertex {
    float3 position;
    float3 normal;
    float2 uv;
    float  color[4] = {1.0f, 1.0f, 1.0f, 1.0f};
};

// A run of indices sharing one material — the unit of a single draw call.
struct mesh_primitive {
    uint32_t first_index = 0;
    uint32_t index_count = 0;
    // Index into mesh_data::materials(), or -1 when the source assigned none.
    int32_t material = -1;
};

// The metallic-roughness subset of a glTF material: the parameters a simple
// forward renderer needs, without the texture/extension machinery.
struct mesh_material {
    std::string name;
    float       base_color[4] = {1.0f, 1.0f, 1.0f, 1.0f};
    float       metallic      = 1.0f;
    float       roughness     = 1.0f;
    // Linear emitted radiance, before any texture. Black unless the source
    // material emits.
    float emissive[3] = {0.0f, 0.0f, 0.0f};
    // Base color image as the source file named it: a path relative to the
    // model file. Empty when the material has no base color texture or the
    // image is embedded in the file rather than referenced by URI, since only
    // a referenced path can be handed to assets::load_texture.
    std::string base_color_texture_uri;
};

// A whole model flattened into one vertex buffer and one index buffer, with
// each source primitive kept as an index range. Node transforms are already
// baked into the vertex positions, so drawing the mesh means uploading the two
// buffers and issuing one indexed draw per primitive.
class mesh_data {
   public:
    mesh_data() = default;
    mesh_data(std::vector<mesh_vertex> vertices, std::vector<uint32_t> indices,
              std::vector<mesh_primitive> primitives,
              std::vector<mesh_material> materials, float3 bounds_min,
              float3 bounds_max);
    ~mesh_data() = default;

    mesh_data(const mesh_data&)            = delete;
    mesh_data& operator=(const mesh_data&) = delete;
    mesh_data(mesh_data&&)                 = default;
    mesh_data& operator=(mesh_data&&)      = default;

    const std::vector<mesh_vertex>&    vertices() const;
    const std::vector<uint32_t>&       indices() const;
    const std::vector<mesh_primitive>& primitives() const;
    const std::vector<mesh_material>&  materials() const;

    // Axis-aligned bounds of the baked vertex positions.
    float3 bounds_min() const;
    float3 bounds_max() const;

    bool is_valid() const;

   private:
    std::vector<mesh_vertex>    m_vertices;
    std::vector<uint32_t>       m_indices;
    std::vector<mesh_primitive> m_primitives;
    std::vector<mesh_material>  m_materials;
    float3                      m_bounds_min{};
    float3                      m_bounds_max{};
};

}  // namespace lumi
