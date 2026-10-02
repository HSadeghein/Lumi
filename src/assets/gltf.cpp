#include "assets/gltf.hpp"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>
#include <vector>

#include <tiny_gltf_v3.h>

namespace lumi {

namespace {

// Guards against a node graph that references itself: glTF nodes are supposed
// to form a forest, but nothing in the file format prevents a cycle, and the
// traversal below would recurse forever on one.
constexpr uint32_t MAX_NODE_DEPTH = 64;

std::string to_string(tg3_str str)
{
    return str.data ? std::string(str.data, str.len) : std::string();
}

bool attribute_is(const tg3_str_int_pair& pair, const char* name)
{
    return tg3_str_equals_cstr(pair.key, name) != 0;
}

// ---- Accessor reading -------------------------------------------------------

// A resolved accessor: where its first element sits in the buffer and how to
// step to the next one. glTF lets attributes be interleaved and stored in
// several integer formats, so nothing can be read by casting the buffer to a
// struct — every element goes through read_element below.
struct accessor_view {
    const uint8_t* base           = nullptr;
    size_t         stride         = 0;
    uint64_t       count          = 0;
    int32_t        component_type = 0;
    int32_t        num_components = 0;
    bool           normalized     = false;
};

// Resolves an accessor index against the model, validating that every element
// it claims actually lies inside the buffer. tinygltf checks that index fields
// point at existing objects, but not that the byte ranges they describe fit, so
// a malformed file could otherwise walk off the end of a buffer.
bool make_accessor_view(const tg3_model& model, int32_t accessor_index,
                        const char* what, accessor_view& out)
{
    if (accessor_index < 0 ||
        static_cast<uint32_t>(accessor_index) >= model.accessors_count)
        return false;

    const tg3_accessor& accessor = model.accessors[accessor_index];
    if (accessor.sparse.is_sparse) {
        fprintf(stderr,
                "gltf: %s uses a sparse accessor; sparse values are ignored\n",
                what);
    }

    if (accessor.buffer_view < 0 ||
        static_cast<uint32_t>(accessor.buffer_view) >= model.buffer_views_count)
        return false;

    const tg3_buffer_view& view = model.buffer_views[accessor.buffer_view];
    if (view.buffer < 0 ||
        static_cast<uint32_t>(view.buffer) >= model.buffers_count)
        return false;

    const tg3_buffer& buffer = model.buffers[view.buffer];
    if (!buffer.data.data || accessor.count == 0)
        return false;

    const int32_t component_size = tg3_component_size(accessor.component_type);
    const int32_t num_components = tg3_num_components(accessor.type);
    if (component_size <= 0 || num_components <= 0)
        return false;

    const int32_t stride = tg3_accessor_byte_stride(&accessor, &view);
    if (stride <= 0)
        return false;

    const uint64_t element_size =
        static_cast<uint64_t>(component_size) * num_components;
    const uint64_t start = view.byte_offset + accessor.byte_offset;
    const uint64_t span =
        (accessor.count - 1) * static_cast<uint64_t>(stride) + element_size;
    if (start > buffer.data.count || span > buffer.data.count - start ||
        accessor.byte_offset > view.byte_length ||
        span > view.byte_length - accessor.byte_offset)
        return false;

    out.base           = buffer.data.data + start;
    out.stride         = static_cast<size_t>(stride);
    out.count          = accessor.count;
    out.component_type = accessor.component_type;
    out.num_components = num_components;
    out.normalized     = accessor.normalized != 0;
    return true;
}

// Reads one component as float, applying the integer->float normalization
// rules from the glTF spec so a color stored as bytes and one stored as floats
// both arrive as 0..1.
float read_component(const uint8_t* p, int32_t component_type, bool normalized)
{
    switch (component_type) {
        case TG3_COMPONENT_TYPE_FLOAT: {
            float value;
            std::memcpy(&value, p, sizeof(value));
            return value;
        }
        case TG3_COMPONENT_TYPE_DOUBLE: {
            double value;
            std::memcpy(&value, p, sizeof(value));
            return static_cast<float>(value);
        }
        case TG3_COMPONENT_TYPE_UNSIGNED_BYTE: {
            const uint8_t value = *p;
            return normalized ? value / 255.0f : static_cast<float>(value);
        }
        case TG3_COMPONENT_TYPE_BYTE: {
            int8_t value;
            std::memcpy(&value, p, sizeof(value));
            return normalized ? std::fmax(value / 127.0f, -1.0f)
                              : static_cast<float>(value);
        }
        case TG3_COMPONENT_TYPE_UNSIGNED_SHORT: {
            uint16_t value;
            std::memcpy(&value, p, sizeof(value));
            return normalized ? value / 65535.0f : static_cast<float>(value);
        }
        case TG3_COMPONENT_TYPE_SHORT: {
            int16_t value;
            std::memcpy(&value, p, sizeof(value));
            return normalized ? std::fmax(value / 32767.0f, -1.0f)
                              : static_cast<float>(value);
        }
        case TG3_COMPONENT_TYPE_UNSIGNED_INT: {
            uint32_t value;
            std::memcpy(&value, p, sizeof(value));
            return static_cast<float>(value);
        }
        case TG3_COMPONENT_TYPE_INT: {
            int32_t value;
            std::memcpy(&value, p, sizeof(value));
            return static_cast<float>(value);
        }
        default:
            return 0.0f;
    }
}

// Reads element `index` into `out`, filling at most `max_components` and
// leaving the rest of `out` alone. A VEC3 color read into a 4-float slot keeps
// the caller's alpha, which is what the spec asks for.
void read_element(const accessor_view& view, uint64_t index, float* out,
                  int32_t max_components)
{
    const int32_t  component_size = tg3_component_size(view.component_type);
    const uint8_t* element        = view.base + index * view.stride;
    const int32_t n = view.num_components < max_components ? view.num_components
                                                           : max_components;
    for (int32_t c = 0; c < n; ++c)
        out[c] = read_component(element + c * component_size,
                                view.component_type, view.normalized);
}

uint32_t read_index(const accessor_view& view, uint64_t index)
{
    const uint8_t* p = view.base + index * view.stride;
    switch (view.component_type) {
        case TG3_COMPONENT_TYPE_UNSIGNED_BYTE:
            return *p;
        case TG3_COMPONENT_TYPE_UNSIGNED_SHORT: {
            uint16_t value;
            std::memcpy(&value, p, sizeof(value));
            return value;
        }
        case TG3_COMPONENT_TYPE_UNSIGNED_INT: {
            uint32_t value;
            std::memcpy(&value, p, sizeof(value));
            return value;
        }
        default:
            // Signed index types are not valid glTF; treating them as unsigned
            // keeps the value in range checks below rather than reading garbage.
            return static_cast<uint32_t>(
                read_component(p, view.component_type, false));
    }
}

// ---- Transforms -------------------------------------------------------------

// glTF stores node.matrix column-major, the same layout float4x4 uses, so the
// TRS path is the only one that has to build anything.
float4x4 node_local_transform(const tg3_node& node)
{
    if (node.has_matrix) {
        float4x4 result;
        for (int i = 0; i < 16; ++i)
            result.m[i] = static_cast<float>(node.matrix[i]);
        return result;
    }

    const double x = node.rotation[0], y = node.rotation[1];
    const double z = node.rotation[2], w = node.rotation[3];

    // The rotation columns scaled by node.scale, with the translation dropped
    // into the last column: the T * R * S the spec mandates, written out rather
    // than built from three matrix products.
    const float rot[9] = {
        static_cast<float>(1.0 - 2.0 * (y * y + z * z)),
        static_cast<float>(2.0 * (x * y + z * w)),
        static_cast<float>(2.0 * (x * z - y * w)),
        static_cast<float>(2.0 * (x * y - z * w)),
        static_cast<float>(1.0 - 2.0 * (x * x + z * z)),
        static_cast<float>(2.0 * (y * z + x * w)),
        static_cast<float>(2.0 * (x * z + y * w)),
        static_cast<float>(2.0 * (y * z - x * w)),
        static_cast<float>(1.0 - 2.0 * (x * x + y * y)),
    };

    float4x4 result;
    for (int col = 0; col < 3; ++col) {
        const float scale = static_cast<float>(node.scale[col]);
        for (int row = 0; row < 3; ++row)
            result.m[col * 4 + row] = rot[col * 3 + row] * scale;
    }
    result.m[12] = static_cast<float>(node.translation[0]);
    result.m[13] = static_cast<float>(node.translation[1]);
    result.m[14] = static_cast<float>(node.translation[2]);
    result.m[15] = 1.0f;
    return result;
}

float3 transform_point(const float4x4& m, const float3& v)
{
    return {m.m[0] * v.x + m.m[4] * v.y + m.m[8] * v.z + m.m[12],
            m.m[1] * v.x + m.m[5] * v.y + m.m[9] * v.z + m.m[13],
            m.m[2] * v.x + m.m[6] * v.y + m.m[10] * v.z + m.m[14]};
}

// Column-major 3x3, only needed to carry normals through a node transform.
struct float3x3 {
    float m[9] = {1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f};
};

// Normals transform by the inverse transpose of the upper-left 3x3, not by the
// matrix itself: under non-uniform scale the matrix would tilt them off the
// surface. Falls back to the plain upper 3x3 for a degenerate transform.
float3x3 normal_matrix(const float4x4& transform)
{
    const float a[9] = {transform.m[0], transform.m[1], transform.m[2],
                        transform.m[4], transform.m[5], transform.m[6],
                        transform.m[8], transform.m[9], transform.m[10]};

    // Cofactor matrix; the determinant is the first column against its cofactors.
    const float c[9] = {
        a[4] * a[8] - a[5] * a[7], a[5] * a[6] - a[3] * a[8],
        a[3] * a[7] - a[4] * a[6], a[2] * a[7] - a[1] * a[8],
        a[0] * a[8] - a[2] * a[6], a[1] * a[6] - a[0] * a[7],
        a[1] * a[5] - a[2] * a[4], a[2] * a[3] - a[0] * a[5],
        a[0] * a[4] - a[1] * a[3],
    };
    const float det = a[0] * c[0] + a[1] * c[1] + a[2] * c[2];

    float3x3 result;
    if (std::fabs(det) < 1e-12f) {
        std::memcpy(result.m, a, sizeof(a));
        return result;
    }

    // inverse(A) = transpose(cofactors)/det, and the transpose the normal
    // matrix needs cancels that one, leaving the cofactors themselves.
    const float inv_det = 1.0f / det;
    for (int i = 0; i < 9; ++i)
        result.m[i] = c[i] * inv_det;
    return result;
}

float3 transform_normal(const float3x3& m, const float3& v)
{
    return float3{m.m[0] * v.x + m.m[3] * v.y + m.m[6] * v.z,
                  m.m[1] * v.x + m.m[4] * v.y + m.m[7] * v.z,
                  m.m[2] * v.x + m.m[5] * v.y + m.m[8] * v.z}
        .normalized();
}

// ---- Conversion -------------------------------------------------------------

struct mesh_builder {
    std::vector<mesh_vertex>    vertices;
    std::vector<uint32_t>       indices;
    std::vector<mesh_primitive> primitives;
    float3                      bounds_min{std::numeric_limits<float>::max(),
                                           std::numeric_limits<float>::max(),
                                           std::numeric_limits<float>::max()};
    float3 bounds_max{std::numeric_limits<float>::lowest(),
                      std::numeric_limits<float>::lowest(),
                      std::numeric_limits<float>::lowest()};
};

// Turns a strip or fan into the triangle list the rest of the engine draws.
void append_triangles(mesh_builder& builder, int32_t mode,
                      const std::vector<uint32_t>& source, uint32_t base_vertex)
{
    auto emit = [&](uint32_t a, uint32_t b, uint32_t c) {
        builder.indices.push_back(base_vertex + a);
        builder.indices.push_back(base_vertex + b);
        builder.indices.push_back(base_vertex + c);
    };

    if (mode == TG3_MODE_TRIANGLE_STRIP) {
        for (size_t i = 2; i < source.size(); ++i) {
            // Every other triangle in a strip is wound backwards; swapping two
            // of its corners keeps the whole run facing the same way.
            if (i % 2 == 0)
                emit(source[i - 2], source[i - 1], source[i]);
            else
                emit(source[i - 1], source[i - 2], source[i]);
        }
        return;
    }
    if (mode == TG3_MODE_TRIANGLE_FAN) {
        for (size_t i = 2; i < source.size(); ++i)
            emit(source[0], source[i - 1], source[i]);
        return;
    }
    for (size_t i = 0; i + 2 < source.size(); i += 3)
        emit(source[i], source[i + 1], source[i + 2]);
}

// Fills in normals for a primitive that shipped without them by averaging the
// face normals meeting at each vertex. The spec calls for flat shading here;
// averaging keeps the vertices shared instead of splitting every triangle, at
// the cost of smoothing hard edges.
void generate_normals(mesh_builder& builder, size_t first_vertex,
                      size_t first_index)
{
    for (size_t i = first_index; i + 2 < builder.indices.size(); i += 3) {
        mesh_vertex& a = builder.vertices[builder.indices[i]];
        mesh_vertex& b = builder.vertices[builder.indices[i + 1]];
        mesh_vertex& c = builder.vertices[builder.indices[i + 2]];

        const float3 face =
            (b.position - a.position).cross(c.position - a.position);
        a.normal += face;
        b.normal += face;
        c.normal += face;
    }

    for (size_t i = first_vertex; i < builder.vertices.size(); ++i)
        builder.vertices[i].normal = builder.vertices[i].normal.normalized();
}

void convert_primitive(const tg3_model& model, const tg3_primitive& primitive,
                       const float4x4& world, const float3x3& normals,
                       mesh_builder& builder)
{
    const int32_t mode =
        primitive.mode < 0 ? TG3_MODE_TRIANGLES : primitive.mode;
    if (mode != TG3_MODE_TRIANGLES && mode != TG3_MODE_TRIANGLE_STRIP &&
        mode != TG3_MODE_TRIANGLE_FAN)
        return;

    int32_t position_accessor = -1, normal_accessor = -1;
    int32_t uv_accessor = -1, color_accessor = -1;
    for (uint32_t i = 0; i < primitive.attributes_count; ++i) {
        const tg3_str_int_pair& attribute = primitive.attributes[i];
        if (attribute_is(attribute, "POSITION"))
            position_accessor = attribute.value;
        else if (attribute_is(attribute, "NORMAL"))
            normal_accessor = attribute.value;
        else if (attribute_is(attribute, "TEXCOORD_0"))
            uv_accessor = attribute.value;
        else if (attribute_is(attribute, "COLOR_0"))
            color_accessor = attribute.value;
    }

    accessor_view positions;
    if (!make_accessor_view(model, position_accessor, "POSITION", positions)) {
        fprintf(stderr, "gltf: primitive has no readable POSITION; skipped\n");
        return;
    }

    accessor_view normal_view, uv_view, color_view;
    const bool    has_normals =
        make_accessor_view(model, normal_accessor, "NORMAL", normal_view) &&
        normal_view.count >= positions.count;
    const bool has_uvs =
        make_accessor_view(model, uv_accessor, "TEXCOORD_0", uv_view) &&
        uv_view.count >= positions.count;
    const bool has_colors =
        make_accessor_view(model, color_accessor, "COLOR_0", color_view) &&
        color_view.count >= positions.count;

    const size_t   first_vertex = builder.vertices.size();
    const size_t   first_index  = builder.indices.size();
    const uint32_t base_vertex  = static_cast<uint32_t>(first_vertex);

    builder.vertices.reserve(first_vertex +
                             static_cast<size_t>(positions.count));
    for (uint64_t i = 0; i < positions.count; ++i) {
        mesh_vertex vertex;

        float p[3] = {0.0f, 0.0f, 0.0f};
        read_element(positions, i, p, 3);
        vertex.position = transform_point(world, float3{p[0], p[1], p[2]});

        if (has_normals) {
            float n[3] = {0.0f, 0.0f, 0.0f};
            read_element(normal_view, i, n, 3);
            vertex.normal = transform_normal(normals, float3{n[0], n[1], n[2]});
        }
        if (has_uvs) {
            float uv[2] = {0.0f, 0.0f};
            read_element(uv_view, i, uv, 2);
            vertex.uv = float2{uv[0], uv[1]};
        }
        if (has_colors)
            read_element(color_view, i, vertex.color, 4);

        const float3& p_world = vertex.position;
        builder.bounds_min = float3{std::fmin(builder.bounds_min.x, p_world.x),
                                    std::fmin(builder.bounds_min.y, p_world.y),
                                    std::fmin(builder.bounds_min.z, p_world.z)};
        builder.bounds_max = float3{std::fmax(builder.bounds_max.x, p_world.x),
                                    std::fmax(builder.bounds_max.y, p_world.y),
                                    std::fmax(builder.bounds_max.z, p_world.z)};

        builder.vertices.push_back(vertex);
    }

    std::vector<uint32_t> source_indices;
    accessor_view         index_view;
    if (make_accessor_view(model, primitive.indices, "indices", index_view)) {
        source_indices.reserve(static_cast<size_t>(index_view.count));
        for (uint64_t i = 0; i < index_view.count; ++i) {
            const uint32_t index = read_index(index_view, i);
            if (index >= positions.count) {
                fprintf(stderr,
                        "gltf: index %u is outside the primitive's %llu "
                        "vertices; primitive skipped\n",
                        index,
                        static_cast<unsigned long long>(positions.count));
                builder.vertices.resize(first_vertex);
                return;
            }
            source_indices.push_back(index);
        }
    } else {
        // An indexless primitive draws its vertices in order.
        source_indices.resize(static_cast<size_t>(positions.count));
        for (uint64_t i = 0; i < positions.count; ++i)
            source_indices[static_cast<size_t>(i)] = static_cast<uint32_t>(i);
    }

    append_triangles(builder, mode, source_indices, base_vertex);
    if (builder.indices.size() == first_index) {
        // Fewer vertices than one triangle needs; nothing was emitted.
        builder.vertices.resize(first_vertex);
        return;
    }

    if (!has_normals)
        generate_normals(builder, first_vertex, first_index);

    mesh_primitive out{};
    out.first_index = static_cast<uint32_t>(first_index);
    out.index_count =
        static_cast<uint32_t>(builder.indices.size() - first_index);
    out.material = primitive.material;
    builder.primitives.push_back(out);
}

void convert_node(const tg3_model& model, int32_t node_index,
                  const float4x4& parent_transform, uint32_t depth,
                  mesh_builder& builder)
{
    if (node_index < 0 ||
        static_cast<uint32_t>(node_index) >= model.nodes_count)
        return;
    if (depth > MAX_NODE_DEPTH) {
        fprintf(stderr,
                "gltf: node hierarchy deeper than %u; subtree skipped\n",
                MAX_NODE_DEPTH);
        return;
    }

    const tg3_node& node  = model.nodes[node_index];
    const float4x4  world = parent_transform * node_local_transform(node);

    if (node.mesh >= 0 &&
        static_cast<uint32_t>(node.mesh) < model.meshes_count) {
        const float3x3  normals = normal_matrix(world);
        const tg3_mesh& mesh    = model.meshes[node.mesh];
        for (uint32_t i = 0; i < mesh.primitives_count; ++i)
            convert_primitive(model, mesh.primitives[i], world, normals,
                              builder);
    }

    for (uint32_t i = 0; i < node.children_count; ++i)
        convert_node(model, node.children[i], world, depth + 1, builder);
}

std::vector<mesh_material> convert_materials(const tg3_model& model)
{
    std::vector<mesh_material> materials;
    materials.reserve(model.materials_count);

    for (uint32_t i = 0; i < model.materials_count; ++i) {
        const tg3_material&               source = model.materials[i];
        const tg3_pbr_metallic_roughness& pbr = source.pbr_metallic_roughness;

        mesh_material material;
        material.name = to_string(source.name);
        for (int c = 0; c < 4; ++c)
            material.base_color[c] =
                static_cast<float>(pbr.base_color_factor[c]);
        material.metallic  = static_cast<float>(pbr.metallic_factor);
        material.roughness = static_cast<float>(pbr.roughness_factor);
        for (int c = 0; c < 3; ++c)
            material.emissive[c] =
                static_cast<float>(source.emissive_factor[c]);

        const int32_t texture_index = pbr.base_color_texture.index;
        if (texture_index >= 0 &&
            static_cast<uint32_t>(texture_index) < model.textures_count) {
            const int32_t image_index = model.textures[texture_index].source;
            if (image_index >= 0 &&
                static_cast<uint32_t>(image_index) < model.images_count) {
                const tg3_str uri = model.images[image_index].uri;
                // Data URIs and images stored in a buffer view have no path to
                // hand to the texture loader, so they stay unset.
                if (uri.data && uri.len > 0 &&
                    !tg3_is_data_uri(uri.data, uri.len))
                    material.base_color_texture_uri = to_string(uri);
            }
        }

        materials.push_back(std::move(material));
    }
    return materials;
}

// The nodes to start traversal from: the default scene's, or every node that no
// other node claims as a child when the file declares no scenes at all.
std::vector<int32_t> root_nodes(const tg3_model& model)
{
    std::vector<int32_t> roots;

    int32_t scene_index = model.default_scene;
    if (scene_index < 0 && model.scenes_count > 0)
        scene_index = 0;

    if (scene_index >= 0 &&
        static_cast<uint32_t>(scene_index) < model.scenes_count) {
        const tg3_scene& scene = model.scenes[scene_index];
        roots.assign(scene.nodes, scene.nodes + scene.nodes_count);
        return roots;
    }

    std::vector<bool> is_child(model.nodes_count, false);
    for (uint32_t i = 0; i < model.nodes_count; ++i) {
        const tg3_node& node = model.nodes[i];
        for (uint32_t c = 0; c < node.children_count; ++c) {
            const int32_t child = node.children[c];
            if (child >= 0 && static_cast<uint32_t>(child) < model.nodes_count)
                is_child[child] = true;
        }
    }
    for (uint32_t i = 0; i < model.nodes_count; ++i) {
        if (!is_child[i])
            roots.push_back(static_cast<int32_t>(i));
    }
    return roots;
}

void log_errors(const std::string& path, const tg3_error_stack& errors)
{
    for (uint32_t i = 0; i < errors.count; ++i) {
        const tg3_error_entry& entry = errors.entries[i];
        const char* severity = entry.severity == TG3_SEVERITY_ERROR ? "error"
                               : entry.severity == TG3_SEVERITY_WARNING
                                   ? "warning"
                                   : "info";
        fprintf(stderr, "gltf: %s: [%s] %s%s%s\n", path.c_str(), severity,
                entry.message ? entry.message : "(no message)",
                entry.json_path ? " at " : "",
                entry.json_path ? entry.json_path : "");
    }
}

}  // namespace

bool load_gltf_mesh(const std::string& path, mesh_data& out)
{
    tg3_parse_options options;
    tg3_parse_options_init(&options);
    // Images stay untouched: assets::load_texture already decodes image files
    // with stb_image, so the loader only needs the URIs the materials name.
    options.images_as_is = 1;

    tg3_error_stack errors;
    tg3_error_stack_init(&errors);

    tg3_model model;
    std::memset(&model, 0, sizeof(model));
    model.default_scene = -1;

    const tg3_error_code code =
        tg3_parse_file(&model, &errors, path.c_str(),
                       static_cast<uint32_t>(path.size()), &options);
    log_errors(path, errors);
    tg3_error_stack_free(&errors);

    if (code != TG3_OK) {
        fprintf(stderr, "gltf: failed to parse '%s' (code %d)\n", path.c_str(),
                static_cast<int>(code));
        tg3_model_free(&model);
        return false;
    }

    mesh_builder builder;
    for (int32_t root : root_nodes(model))
        convert_node(model, root, float4x4::identity(), 0, builder);

    std::vector<mesh_material> materials = convert_materials(model);
    // Everything above copies out of the model's arena; nothing below reads it.
    tg3_model_free(&model);

    if (builder.vertices.empty() || builder.indices.empty()) {
        fprintf(stderr, "gltf: '%s' contains no triangle geometry\n",
                path.c_str());
        return false;
    }

    out = mesh_data(std::move(builder.vertices), std::move(builder.indices),
                    std::move(builder.primitives), std::move(materials),
                    builder.bounds_min, builder.bounds_max);
    return true;
}

}  // namespace lumi
