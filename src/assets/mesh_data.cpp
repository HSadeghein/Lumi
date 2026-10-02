#include "assets/mesh_data.hpp"

namespace lumi {

mesh_data::mesh_data(std::vector<mesh_vertex>    vertices,
                     std::vector<uint32_t>       indices,
                     std::vector<mesh_primitive> primitives,
                     std::vector<mesh_material> materials, float3 bounds_min,
                     float3 bounds_max)
    : m_vertices(std::move(vertices)),
      m_indices(std::move(indices)),
      m_primitives(std::move(primitives)),
      m_materials(std::move(materials)),
      m_bounds_min(bounds_min),
      m_bounds_max(bounds_max)
{}

const std::vector<mesh_vertex>& mesh_data::vertices() const
{
    return m_vertices;
}

const std::vector<uint32_t>& mesh_data::indices() const
{
    return m_indices;
}

const std::vector<mesh_primitive>& mesh_data::primitives() const
{
    return m_primitives;
}

const std::vector<mesh_material>& mesh_data::materials() const
{
    return m_materials;
}

float3 mesh_data::bounds_min() const
{
    return m_bounds_min;
}
float3 mesh_data::bounds_max() const
{
    return m_bounds_max;
}

bool mesh_data::is_valid() const
{
    return !m_vertices.empty() && !m_indices.empty();
}

}  // namespace lumi
