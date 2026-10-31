
#include "sim/prefab_io.hpp"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <sstream>

#include "core/log.hpp"

namespace lumi {

namespace {

// ---- Writing ----------------------------------------------------------------

// Shortest text that reads back as exactly `value`, so a saved file
// round-trips without 0.1 turning into 0.100000001.
void write_float(std::string& out, float value)
{
    char       buffer[32];
    const auto result = std::to_chars(buffer, buffer + sizeof(buffer), value);
    out.append(buffer, result.ptr);
}

void write_floats(std::string& out, const float* values, int count)
{
    for (int i = 0; i < count; ++i) {
        if (i > 0)
            out += ' ';
        write_float(out, values[i]);
    }
}

void write_asset_name(std::string& out, std::span<const std::string> names,
                      uint32_t index)
{
    if (index < names.size() && !names[index].empty())
        out += names[index];
    else
        out += "none";
}

void write_value(std::string& out, field_type type, const std::byte* field,
                 const prefab_asset_names& names)
{
    const auto* floats = reinterpret_cast<const float*>(field);
    switch (type) {
        case field_type::f32:
            write_floats(out, floats, 1);
            break;
        case field_type::float2:
            write_floats(out, floats, 2);
            break;
        case field_type::float3:
        case field_type::color3:
            write_floats(out, floats, 3);
            break;
        case field_type::float4:
        case field_type::color4:
            write_floats(out, floats, 4);
            break;
        case field_type::boolean:
            out += *reinterpret_cast<const bool*>(field) ? "true" : "false";
            break;
        case field_type::u32:
            out += std::to_string(*reinterpret_cast<const uint32_t*>(field));
            break;
        case field_type::light_type: {
            const uint32_t value = *reinterpret_cast<const uint32_t*>(field);
            out += value < LIGHT_TYPE_COUNT ? LIGHT_TYPE_NAMES[value] : "?";
            break;
        }
        case field_type::surface_material: {
            const uint32_t value = *reinterpret_cast<const uint32_t*>(field);
            out += value < SURFACE_MATERIAL_COUNT
                       ? SURFACE_MATERIAL_NAMES[value]
                       : "?";
            break;
        }
        case field_type::texture:
            write_asset_name(
                out, names.textures,
                reinterpret_cast<const texture_handle*>(field)->index);
            break;
        case field_type::mesh:
            write_asset_name(
                out, names.meshes,
                reinterpret_cast<const mesh_handle*>(field)->index);
            break;
        case field_type::particle_effect:
            write_asset_name(
                out, names.particle_effects,
                reinterpret_cast<const particle_effect_handle*>(field)->index);
            break;
        case field_type::prefab:
            write_asset_name(
                out, names.prefabs,
                reinterpret_cast<const prefab_handle*>(field)->index);
            break;
        case field_type::force_field_type: {
            const uint32_t value = *reinterpret_cast<const uint32_t*>(field);
            out += value < FORCE_FIELD_TYPE_COUNT
                       ? FORCE_FIELD_TYPE_NAMES[value]
                       : "?";
            break;
        }
        case field_type::sprite_clip: {
            const auto& clip = *reinterpret_cast<const sprite_clip*>(field);
            out += std::to_string(clip.row) + ' ' +
                   std::to_string(clip.first_column) + ' ' +
                   std::to_string(clip.frame_count) + ' ';
            write_float(out, clip.fps);
            out += clip.loop ? " true" : " false";
            break;
        }
    }
}

// ---- Reading ----------------------------------------------------------------

std::string_view trim(std::string_view s)
{
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front())))
        s.remove_prefix(1);
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back())))
        s.remove_suffix(1);
    return s;
}

// Splits `values` on whitespace into at most `max` tokens; returns how many
// there were, or max + 1 when there were too many.
size_t split(std::string_view values, std::string_view* tokens, size_t max)
{
    size_t count = 0;
    while (true) {
        values = trim(values);
        if (values.empty())
            return count;
        if (count == max)
            return max + 1;
        size_t end = 0;
        while (end < values.size() &&
               !std::isspace(static_cast<unsigned char>(values[end])))
            ++end;
        tokens[count++] = values.substr(0, end);
        values.remove_prefix(end);
    }
}

bool parse_float(std::string_view token, float& out)
{
    const auto result =
        std::from_chars(token.data(), token.data() + token.size(), out);
    return result.ec == std::errc{} &&
           result.ptr == token.data() + token.size();
}

bool parse_u32(std::string_view token, uint32_t& out)
{
    const auto result =
        std::from_chars(token.data(), token.data() + token.size(), out);
    return result.ec == std::errc{} &&
           result.ptr == token.data() + token.size();
}

bool parse_bool(std::string_view token, bool& out)
{
    if (token == "true")
        out = true;
    else if (token == "false")
        out = false;
    else
        return false;
    return true;
}

bool equals_ignoring_case(std::string_view a, std::string_view b)
{
    if (a.size() != b.size())
        return false;
    for (size_t i = 0; i < a.size(); ++i)
        if (std::tolower(static_cast<unsigned char>(a[i])) !=
            std::tolower(static_cast<unsigned char>(b[i])))
            return false;
    return true;
}

// Index of `token` in a name table, ignoring case, or false.
bool parse_name(std::string_view token, const char* const* table,
                uint32_t count, uint32_t& out)
{
    for (uint32_t i = 0; i < count; ++i) {
        if (equals_ignoring_case(token, table[i])) {
            out = i;
            return true;
        }
    }
    return false;
}

bool parse_asset(std::string_view token, std::span<const std::string> names,
                 uint32_t& index, std::string& error)
{
    if (token == "none") {
        index = INVALID_INDEX;
        return true;
    }
    for (size_t i = 0; i < names.size(); ++i) {
        if (names[i] == token) {
            index = static_cast<uint32_t>(i);
            return true;
        }
    }
    error = "no loaded asset named '" + std::string(token) + "'";
    return false;
}

// Reads `values` into the field. On failure sets `error` (without the line
// number, which the caller adds).
bool read_value(std::string_view values, field_type type, std::byte* field,
                const prefab_asset_names& names, std::string& error)
{
    std::string_view tokens[5];
    auto             expect = [&](size_t count) {
        if (split(values, tokens, 5) == count)
            return true;
        error = "expected " + std::to_string(count) + " value(s)";
        return false;
    };
    auto read_floats = [&](int count) {
        if (!expect(static_cast<size_t>(count)))
            return false;
        auto* floats = reinterpret_cast<float*>(field);
        for (int i = 0; i < count; ++i) {
            if (!parse_float(tokens[i], floats[i])) {
                error = "'" + std::string(tokens[i]) + "' is not a number";
                return false;
            }
        }
        return true;
    };
    auto bad = [&](std::string_view what) {
        error = "'" + std::string(tokens[0]) + "' is not " + std::string(what);
        return false;
    };

    switch (type) {
        case field_type::f32:
            return read_floats(1);
        case field_type::float2:
            return read_floats(2);
        case field_type::float3:
        case field_type::color3:
            return read_floats(3);
        case field_type::float4:
        case field_type::color4:
            return read_floats(4);
        case field_type::boolean:
            return expect(1) &&
                   (parse_bool(tokens[0], *reinterpret_cast<bool*>(field)) ||
                    bad("true or false"));
        case field_type::u32:
            return expect(1) &&
                   (parse_u32(tokens[0], *reinterpret_cast<uint32_t*>(field)) ||
                    bad("a whole number"));
        case field_type::light_type:
            return expect(1) &&
                   (parse_name(tokens[0], LIGHT_TYPE_NAMES, LIGHT_TYPE_COUNT,
                               *reinterpret_cast<uint32_t*>(field)) ||
                    bad("a light type"));
        case field_type::surface_material:
            return expect(1) &&
                   (parse_name(tokens[0], SURFACE_MATERIAL_NAMES,
                               SURFACE_MATERIAL_COUNT,
                               *reinterpret_cast<uint32_t*>(field)) ||
                    bad("a surface material"));
        case field_type::texture:
            return expect(1) &&
                   parse_asset(tokens[0], names.textures,
                               reinterpret_cast<texture_handle*>(field)->index,
                               error);
        case field_type::mesh:
            return expect(1) &&
                   parse_asset(tokens[0], names.meshes,
                               reinterpret_cast<mesh_handle*>(field)->index,
                               error);
        case field_type::particle_effect:
            return expect(1) &&
                   parse_asset(
                       tokens[0], names.particle_effects,
                       reinterpret_cast<particle_effect_handle*>(field)->index,
                       error);
        case field_type::prefab: {
            // Lenient on purpose; see read_field_value.
            if (!expect(1))
                return false;
            uint32_t&   index = reinterpret_cast<prefab_handle*>(field)->index;
            std::string ignored;
            if (!parse_asset(tokens[0], names.prefabs, index, ignored))
                index = INVALID_INDEX;
            return true;
        }
        case field_type::force_field_type:
            return expect(1) &&
                   (parse_name(tokens[0], FORCE_FIELD_TYPE_NAMES,
                               FORCE_FIELD_TYPE_COUNT,
                               *reinterpret_cast<uint32_t*>(field)) ||
                    bad("a force field type"));
        case field_type::sprite_clip: {
            if (!expect(5))
                return false;
            auto& clip = *reinterpret_cast<sprite_clip*>(field);
            if (!parse_u32(tokens[0], clip.row) ||
                !parse_u32(tokens[1], clip.first_column) ||
                !parse_u32(tokens[2], clip.frame_count) ||
                !parse_float(tokens[3], clip.fps) ||
                !parse_bool(tokens[4], clip.loop)) {
                error = "expected: row first_column frame_count fps loop";
                return false;
            }
            return true;
        }
    }
    return false;
}

}  // namespace

void write_field_value(std::string& out, field_type type,
                       const std::byte* field, const prefab_asset_names& names)
{
    write_value(out, type, field, names);
}

bool read_field_value(std::string_view values, field_type type,
                      std::byte* field, const prefab_asset_names& names,
                      std::string& error)
{
    return read_value(values, type, field, names, error);
}

std::string write_prefab_text(const prefab& p, const prefab_asset_names& names)
{
    std::string out;
    for (uint32_t i = 0; i < COMPONENT_COUNT; ++i) {
        const auto id = static_cast<component_id>(i);
        if (!(p.present & component_bit(id)))
            continue;
        const component_info& info = get_component_info(id);
        out += info.name;
        out += '\n';
        const std::byte* slot = prefab_slot_bytes(p, id);
        for (const field_info& field : info.fields) {
            out += "    ";
            out += field.name;
            out += " = ";
            write_value(out, field.type, slot + field.offset, names);
            out += '\n';
        }
    }
    return out;
}

std::optional<prefab> read_prefab_text(std::string_view          text,
                                       const prefab_asset_names& names,
                                       std::string&              error)
{
    prefab                p{};
    const component_info* current    = nullptr;
    std::byte*            slot       = nullptr;
    int                   line_index = 0;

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
            const component_id id = find_component(line);
            if (static_cast<uint32_t>(id) >= COMPONENT_COUNT)
                return fail("unknown component '" + std::string(line) + "'");
            p.present |= component_bit(id);
            current = &get_component_info(id);
            slot    = prefab_slot_bytes(p, id);
            continue;
        }

        if (!current)
            return fail("field before any component");
        const std::string_view name  = trim(line.substr(0, equals));
        const field_info*      field = nullptr;
        for (const field_info& candidate : current->fields)
            if (name == candidate.name)
                field = &candidate;
        if (!field)
            return fail(std::string(current->name) + " has no field '" +
                        std::string(name) + "'");

        std::string why;
        if (!read_value(line.substr(equals + 1), field->type,
                        slot + field->offset, names, why))
            return fail(std::string(current->name) + "." + field->name + ": " +
                        why);
    }
    return p;
}

bool save_prefab_file(const std::filesystem::path& path, const prefab& p,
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
    file << write_prefab_text(p, names);
    if (!file) {
        error = "failed writing '" + path.string() + "'";
        return false;
    }
    return true;
}

std::optional<prefab> load_prefab_file(const std::filesystem::path& path,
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
    std::optional<prefab> p = read_prefab_text(contents.str(), names, error);
    if (!p)
        error = path.filename().string() + ", " + error;
    return p;
}

std::string prefab_name_for_file(const std::filesystem::path& root,
                                 const std::filesystem::path& path)
{
    std::error_code ec;
    return std::filesystem::relative(path, root, ec)
        .replace_extension()
        .generic_string();
}

size_t load_prefab_folder(prefab_library&              library,
                          const std::filesystem::path& root,
                          const prefab_asset_names&    names)
{
    // Sorted, so the library's handles come out the same on every run.
    std::vector<std::filesystem::path> files;
    std::error_code                    ec;
    for (const auto& item :
         std::filesystem::recursive_directory_iterator(root, ec))
        if (item.path().extension() == PREFAB_EXTENSION)
            files.push_back(item.path());
    std::sort(files.begin(), files.end());

    size_t loaded = 0;
    for (const std::filesystem::path& file : files) {
        // The library grows as files register, so its names are re-read for
        // each file rather than captured once.
        prefab_asset_names file_names = names;
        file_names.prefabs            = library.names;
        std::string                 error;
        const std::optional<prefab> p =
            load_prefab_file(file, file_names, error);
        if (!p) {
            log_error("prefab: {}", error.c_str());
            continue;
        }
        if (add_prefab(library, prefab_name_for_file(root, file), *p).valid())
            ++loaded;
    }
    return loaded;
}

}  // namespace lumi
