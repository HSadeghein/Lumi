#include "sim/scene_io.hpp"

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <fstream>
#include <sstream>

#include "sim/component_fields.hpp"

namespace lumi {

namespace {

// The fields of an `entity` block.
constexpr field_info ENTITY_FIELDS[] = {
    {"position", field_type::float3,
     static_cast<uint32_t>(offsetof(scene_entity, position))},
};

std::string_view trim(std::string_view s)
{
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front())))
        s.remove_prefix(1);
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back())))
        s.remove_suffix(1);
    return s;
}

// One block: its name line, then a `name = value` line per field.
void write_block(std::string& out, std::string_view name,
                 std::span<const field_info> fields, const void* data,
                 const prefab_asset_names& names)
{
    const auto* bytes = static_cast<const std::byte*>(data);
    out += name;
    out += '\n';
    for (const field_info& field : fields) {
        out += "    ";
        out += field.name;
        out += " = ";
        write_field_value(out, field.type, bytes + field.offset, names);
        out += '\n';
    }
}

}  // namespace

scene_data capture_scene(const world& w)
{
    scene_data scene;
    scene.bounds      = w.bounds;
    scene.environment = w.environment;

    // Creation order is index order, while the registry's own order shuffles
    // as entities are destroyed.
    std::vector<entt::entity> entities;
    for (const auto [entity] : w.registry.storage<entt::entity>()->each())
        entities.push_back(entity);
    std::sort(entities.begin(), entities.end(),
              [](entt::entity a, entt::entity b) {
                  return entt::to_entity(a) < entt::to_entity(b);
              });

    scene.entities.reserve(entities.size());
    for (const entt::entity entity : entities) {
        scene_entity& out = scene.entities.emplace_back();
        out.components    = capture_entity(w, entity);
        if (const auto* t = w.registry.try_get<transform>(entity))
            out.position = t->position;
    }
    return scene;
}

void load_scene(world& w, const scene_data& scene)
{
    // A fresh registry rather than a cleared one, so the entities get ids
    // 0, 1, 2... in file order instead of recycled ones.
    w.registry              = entt::registry{};
    w.bounds                = scene.bounds;
    w.environment           = scene.environment;
    w.pending_destroy_count = 0;
    w.particle_spawn_count  = 0;
    w.smoke_impulse_count   = 0;
    w.smoke_carve_count     = 0;
    for (const scene_entity& entity : scene.entities)
        spawn_prefab(w, entity.components, entity.position);
}

std::string write_scene_text(const scene_data&         scene,
                             const prefab_asset_names& names)
{
    std::string out = "# Lumi scene. Format: src/sim/scene_io.hpp\n";
    write_block(out, "level", world_bounds_fields(), &scene.bounds, names);
    write_block(out, "environment", world_environment_fields(),
                &scene.environment, names);
    for (const scene_entity& entity : scene.entities) {
        out += '\n';
        write_block(out, "entity", ENTITY_FIELDS, &entity, names);
        out += write_prefab_text(entity.components, names);
    }
    return out;
}

std::optional<scene_data> read_scene_text(std::string_view          text,
                                          const prefab_asset_names& names,
                                          std::string&              error)
{
    scene_data scene;
    // The block the next field lines belong to.
    const char*                 block_name = "";
    std::span<const field_info> fields{};
    std::byte*                  data       = nullptr;
    int                         line_index = 0;

    auto fail = [&](const std::string& why) {
        error = "line " + std::to_string(line_index) + ": " + why;
        return std::nullopt;
    };

    while (!text.empty()) {
        ++line_index;
        const size_t     end  = text.find('\n');
        std::string_view line = text.substr(0, end);
        text.remove_prefix(end == std::string_view::npos ? text.size()
                                                         : end + 1);

        if (const size_t comment = line.find('#');
            comment != std::string_view::npos)
            line = line.substr(0, comment);
        line = trim(line);
        if (line.empty())
            continue;

        const size_t equals = line.find('=');
        if (equals == std::string_view::npos) {
            if (line == "level") {
                block_name = "level";
                fields     = world_bounds_fields();
                data       = reinterpret_cast<std::byte*>(&scene.bounds);
            } else if (line == "environment") {
                block_name = "environment";
                fields     = world_environment_fields();
                data       = reinterpret_cast<std::byte*>(&scene.environment);
            } else if (line == "entity") {
                block_name = "entity";
                fields     = ENTITY_FIELDS;
                data       = reinterpret_cast<std::byte*>(
                    &scene.entities.emplace_back());
            } else {
                const component_id id = find_component(line);
                if (static_cast<uint32_t>(id) >= COMPONENT_COUNT)
                    return fail("unknown block '" + std::string(line) + "'");
                if (scene.entities.empty())
                    return fail(std::string(line) + " before any entity");
                prefab& p = scene.entities.back().components;
                p.present |= component_bit(id);
                const component_info& info = get_component_info(id);
                block_name                 = info.name;
                fields                     = info.fields;
                data                       = prefab_slot_bytes(p, id);
            }
            continue;
        }

        if (!data)
            return fail("field before any block");
        const std::string_view name  = trim(line.substr(0, equals));
        const field_info*      field = nullptr;
        for (const field_info& candidate : fields)
            if (name == candidate.name)
                field = &candidate;
        if (!field)
            return fail(std::string(block_name) + " has no field '" +
                        std::string(name) + "'");

        std::string why;
        if (!read_field_value(line.substr(equals + 1), field->type,
                              data + field->offset, names, why))
            return fail(std::string(block_name) + "." + field->name + ": " +
                        why);
    }
    return scene;
}

bool save_scene_file(const std::filesystem::path& path, const scene_data& scene,
                     const prefab_asset_names& names, std::string& error)
{
    std::error_code ec;
    if (path.has_parent_path())
        std::filesystem::create_directories(path.parent_path(), ec);

    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    if (!file) {
        error = "cannot write '" + path.string() + "'";
        return false;
    }
    file << write_scene_text(scene, names);
    if (!file) {
        error = "failed writing '" + path.string() + "'";
        return false;
    }
    return true;
}

std::optional<scene_data> load_scene_file(const std::filesystem::path& path,
                                          const prefab_asset_names&    names,
                                          std::string&                 error)
{
    std::ifstream file(path, std::ios::binary);
    if (!file) {
        error = "cannot open '" + path.string() + "'";
        return std::nullopt;
    }
    std::stringstream contents;
    contents << file.rdbuf();
    std::optional<scene_data> scene =
        read_scene_text(contents.str(), names, error);
    if (!scene)
        error = path.filename().string() + ", " + error;
    return scene;
}

}  // namespace lumi
