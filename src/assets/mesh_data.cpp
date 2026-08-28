#include "assets/mesh_data.hpp"

namespace lumi {

mesh_data::mesh_data(std::vector<mesh_vertex>    vertices,
                     std::vector<uint32_t>       indices,
                     std::vector<mesh_primitive> primitives,
                     std::vector<mesh_material> materials, float3 bounds_min,
                     float3 bounds_max)
    : vertices_(std::move(vertices)),
      indices_(std::move(indices)),
      primitives_(std::move(primitives)),
      materials_(std::move(materials)),
      bounds_min_(bounds_min),
      bounds_max_(bounds_max)
{}

const std::vector<mesh_vertex>& mesh_data::vertices() const
{
    return vertices_;
}

const std::vector<uint32_t>& mesh_data::indices() const
{
    return indices_;
}

const std::vector<mesh_primitive>& mesh_data::primitives() const
{
    return primitives_;
}

const std::vector<mesh_material>& mesh_data::materials() const
{
    return materials_;
}

float3 mesh_data::bounds_min() const
{
    return bounds_min_;
}
float3 mesh_data::bounds_max() const
{
    return bounds_max_;
}

bool mesh_data::is_valid() const
{
    return !vertices_.empty() && !indices_.empty();
}

}  // namespace lumi
