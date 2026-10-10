#include "assets/assets.hpp"

#include <cstdio>
#include <fstream>
#include <iterator>

#include <stb_image.h>

#include "assets/gltf.hpp"

namespace lumi {

// ---- Textures ---------------------------------------------------------------

texture_handle assets::find_texture(const std::string& name) const
{
    for (size_t i = 0; i < m_texture_count; ++i)
        if (m_texture_names[i] == name)
            return texture_handle{static_cast<uint32_t>(i)};
    return {};
}

texture_handle assets::find_or_alloc_texture(const std::string& name,
                                             bool&              found)
{
    const texture_handle existing = find_texture(name);
    if (existing.valid()) {
        found = true;
        return existing;
    }

    found = false;
    if (m_texture_count >= MAX_TEXTURES) {
        fprintf(stderr,
                "assets: texture pool full (max %zu), cannot load '%s'\n",
                MAX_TEXTURES, name.c_str());
        return {};
    }

    const texture_handle handle =
        texture_handle{static_cast<uint32_t>(m_texture_count)};
    m_texture_names[handle.index] = name;
    ++m_texture_count;
    return handle;
}

texture_handle assets::load_texture(const std::string& name,
                                    const std::string& path)
{
    int      w, h, ch;
    uint8_t* raw = stbi_load(path.c_str(), &w, &h, &ch, 4);  // force RGBA
    if (!raw) {
        fprintf(stderr, "assets: failed to load texture '%s' from '%s': %s\n",
                name.c_str(), path.c_str(), stbi_failure_reason());
        return {};
    }

    const size_t         size = static_cast<size_t>(w) * h * 4;
    std::vector<uint8_t> pixels(raw, raw + size);
    stbi_image_free(raw);

    bool                 found;
    const texture_handle handle = find_or_alloc_texture(name, found);
    if (!handle.valid())
        return {};

    m_textures[handle.index] =
        texture_data(static_cast<uint32_t>(w), static_cast<uint32_t>(h),
                     uint8_t{4}, std::move(pixels));
    return handle;
}

texture_data* assets::get_texture(texture_handle handle)
{
    return handle.index < m_texture_count ? &m_textures[handle.index] : nullptr;
}

const texture_data* assets::get_texture(texture_handle handle) const
{
    return handle.index < m_texture_count ? &m_textures[handle.index] : nullptr;
}

void assets::unload_texture(texture_handle handle)
{
    if (handle.index >= m_texture_count)
        return;
    m_textures[handle.index]      = texture_data();
    m_texture_names[handle.index] = std::string();
}

// ---- Shaders ----------------------------------------------------------------

shader_handle assets::find_shader(const std::string& name) const
{
    for (size_t i = 0; i < m_shader_count; ++i)
        if (m_shader_names[i] == name)
            return shader_handle{static_cast<uint32_t>(i)};
    return {};
}

shader_handle assets::find_or_alloc_shader(const std::string& name, bool& found)
{
    const shader_handle existing = find_shader(name);
    if (existing.valid()) {
        found = true;
        return existing;
    }

    found = false;
    if (m_shader_count >= MAX_SHADERS) {
        fprintf(stderr,
                "assets: shader pool full (max %zu), cannot load '%s'\n",
                MAX_SHADERS, name.c_str());
        return {};
    }

    const shader_handle handle =
        shader_handle{static_cast<uint32_t>(m_shader_count)};
    m_shader_names[handle.index] = name;
    ++m_shader_count;
    return handle;
}

shader_handle assets::load_shader(const std::string& name,
                                  const std::string& path)
{
    std::ifstream file(path, std::ios::binary);
    if (!file.is_open()) {
        fprintf(stderr, "assets: failed to open shader '%s' from '%s'\n",
                name.c_str(), path.c_str());
        return {};
    }

    std::vector<uint8_t> bytecode((std::istreambuf_iterator<char>(file)),
                                  std::istreambuf_iterator<char>());

    bool                found;
    const shader_handle handle = find_or_alloc_shader(name, found);
    if (!handle.valid())
        return {};

    m_shaders[handle.index] = shader_data(std::move(bytecode));
    return handle;
}

shader_data* assets::get_shader(shader_handle handle)
{
    return handle.index < m_shader_count ? &m_shaders[handle.index] : nullptr;
}

const shader_data* assets::get_shader(shader_handle handle) const
{
    return handle.index < m_shader_count ? &m_shaders[handle.index] : nullptr;
}

void assets::unload_shader(shader_handle handle)
{
    if (handle.index >= m_shader_count)
        return;
    m_shaders[handle.index]      = shader_data();
    m_shader_names[handle.index] = std::string();
}

// ---- Buffers ----------------------------------------------------------------

buffer_handle assets::find_buffer(const std::string& name) const
{
    for (size_t i = 0; i < m_buffer_count; ++i)
        if (m_buffer_names[i] == name)
            return buffer_handle{static_cast<uint32_t>(i)};
    return {};
}

buffer_handle assets::find_or_alloc_buffer(const std::string& name, bool& found)
{
    const buffer_handle existing = find_buffer(name);
    if (existing.valid()) {
        found = true;
        return existing;
    }

    found = false;
    if (m_buffer_count >= MAX_BUFFERS) {
        fprintf(stderr,
                "assets: buffer pool full (max %zu), cannot load '%s'\n",
                MAX_BUFFERS, name.c_str());
        return {};
    }

    const buffer_handle handle =
        buffer_handle{static_cast<uint32_t>(m_buffer_count)};
    m_buffer_names[handle.index] = name;
    ++m_buffer_count;
    return handle;
}

buffer_handle assets::load_buffer(const std::string& name,
                                  const std::string& path)
{
    std::ifstream file(path, std::ios::binary);
    if (!file.is_open()) {
        fprintf(stderr, "assets: failed to open buffer '%s' from '%s'\n",
                name.c_str(), path.c_str());
        return {};
    }

    std::vector<uint8_t> data((std::istreambuf_iterator<char>(file)),
                              std::istreambuf_iterator<char>());

    bool                found;
    const buffer_handle handle = find_or_alloc_buffer(name, found);
    if (!handle.valid())
        return {};

    m_buffers[handle.index] = buffer_data(std::move(data));
    return handle;
}

buffer_data* assets::get_buffer(buffer_handle handle)
{
    return handle.index < m_buffer_count ? &m_buffers[handle.index] : nullptr;
}

const buffer_data* assets::get_buffer(buffer_handle handle) const
{
    return handle.index < m_buffer_count ? &m_buffers[handle.index] : nullptr;
}

void assets::unload_buffer(buffer_handle handle)
{
    if (handle.index >= m_buffer_count)
        return;
    m_buffers[handle.index]      = buffer_data();
    m_buffer_names[handle.index] = std::string();
}

// ---- Meshes -----------------------------------------------------------------

mesh_handle assets::find_mesh(const std::string& name) const
{
    for (size_t i = 0; i < m_mesh_count; ++i)
        if (m_mesh_names[i] == name)
            return mesh_handle{static_cast<uint32_t>(i)};
    return {};
}

mesh_handle assets::find_or_alloc_mesh(const std::string& name, bool& found)
{
    const mesh_handle existing = find_mesh(name);
    if (existing.valid()) {
        found = true;
        return existing;
    }

    found = false;
    if (m_mesh_count >= MAX_MESHES) {
        fprintf(stderr, "assets: mesh pool full (max %zu), cannot load '%s'\n",
                MAX_MESHES, name.c_str());
        return {};
    }

    const mesh_handle handle = mesh_handle{static_cast<uint32_t>(m_mesh_count)};
    m_mesh_names[handle.index] = name;
    ++m_mesh_count;
    return handle;
}

mesh_handle assets::load_mesh(const std::string& name, const std::string& path)
{
    mesh_data mesh;
    if (!load_gltf_mesh(path, mesh)) {
        fprintf(stderr, "assets: failed to load mesh '%s' from '%s'\n",
                name.c_str(), path.c_str());
        return {};
    }

    bool              found;
    const mesh_handle handle = find_or_alloc_mesh(name, found);
    if (!handle.valid())
        return {};

    m_meshes[handle.index] = std::move(mesh);
    return handle;
}

mesh_data* assets::get_mesh(mesh_handle handle)
{
    return handle.index < m_mesh_count ? &m_meshes[handle.index] : nullptr;
}

const mesh_data* assets::get_mesh(mesh_handle handle) const
{
    return handle.index < m_mesh_count ? &m_meshes[handle.index] : nullptr;
}

void assets::unload_mesh(mesh_handle handle)
{
    if (handle.index >= m_mesh_count)
        return;
    m_meshes[handle.index]     = mesh_data();
    m_mesh_names[handle.index] = std::string();
}

// ---- Palettes -----------------------------------------------------------------

palette_handle assets::find_palette(const std::string& name) const
{
    for (size_t i = 0; i < m_palette_count; ++i)
        if (m_palette_names[i] == name)
            return palette_handle{static_cast<uint32_t>(i)};
    return {};
}

palette_handle assets::load_palette(const std::string& name,
                                    const std::string& path)
{
    std::ifstream               file(path, std::ios::binary);
    std::optional<palette_data> palette;
    if (file.is_open()) {
        const std::string text((std::istreambuf_iterator<char>(file)),
                               std::istreambuf_iterator<char>());
        palette = palette_data::parse_hex(text);
    }
    if (!palette) {
        fprintf(stderr, "assets: failed to load palette '%s' from '%s'\n",
                name.c_str(), path.c_str());
        return {};
    }

    palette_handle handle = find_palette(name);
    if (!handle.valid()) {
        if (m_palette_count >= MAX_PALETTES) {
            fprintf(stderr,
                    "assets: palette pool full (max %zu), cannot load '%s'\n",
                    MAX_PALETTES, name.c_str());
            return {};
        }
        handle = palette_handle{static_cast<uint32_t>(m_palette_count++)};
        m_palette_names[handle.index] = name;
    }
    m_palettes[handle.index] = *palette;
    return handle;
}

const palette_data* assets::get_palette(palette_handle handle) const
{
    return handle.index < m_palette_count ? &m_palettes[handle.index] : nullptr;
}

const std::string& assets::palette_name(palette_handle handle) const
{
    static const std::string NONE;
    return handle.index < m_palette_count ? m_palette_names[handle.index]
                                          : NONE;
}

// ---- Misc -------------------------------------------------------------------

// ---- Particle effects ---------------------------------------------------------

particle_effect_handle assets::add_particle_effect(
    const std::string& name, const particle_effect& effect)
{
    particle_effect_handle handle = find_particle_effect(name);
    if (!handle.valid()) {
        if (m_particle_effects.size() >= MAX_PARTICLE_EFFECTS) {
            fprintf(stderr,
                    "assets: particle effect pool full (max %zu), cannot add "
                    "'%s'\n",
                    MAX_PARTICLE_EFFECTS, name.c_str());
            return {};
        }
        if (m_particle_effects.capacity() == 0) {
            m_particle_effects.reserve(MAX_PARTICLE_EFFECTS);
            m_particle_effect_names.reserve(MAX_PARTICLE_EFFECTS);
        }
        handle = particle_effect_handle{
            static_cast<uint32_t>(m_particle_effects.size())};
        m_particle_effects.emplace_back();
        m_particle_effect_names.push_back(name);
    }
    m_particle_effects[handle.index] = effect;
    mark_particle_effects_changed();
    return handle;
}

particle_effect* assets::get_particle_effect(particle_effect_handle handle)
{
    return handle.index < m_particle_effects.size()
               ? &m_particle_effects[handle.index]
               : nullptr;
}

const particle_effect* assets::get_particle_effect(
    particle_effect_handle handle) const
{
    return handle.index < m_particle_effects.size()
               ? &m_particle_effects[handle.index]
               : nullptr;
}

particle_effect_handle assets::find_particle_effect(
    const std::string& name) const
{
    for (size_t i = 0; i < m_particle_effect_names.size(); ++i)
        if (m_particle_effect_names[i] == name)
            return particle_effect_handle{static_cast<uint32_t>(i)};
    return {};
}

void assets::clear()
{
    for (size_t i = 0; i < m_texture_count; ++i) {
        m_textures[i]      = texture_data();
        m_texture_names[i] = std::string();
    }
    m_texture_count = 0;

    for (size_t i = 0; i < m_shader_count; ++i) {
        m_shaders[i]      = shader_data();
        m_shader_names[i] = std::string();
    }
    m_shader_count = 0;

    for (size_t i = 0; i < m_buffer_count; ++i) {
        m_buffers[i]      = buffer_data();
        m_buffer_names[i] = std::string();
    }
    m_buffer_count = 0;

    for (size_t i = 0; i < m_mesh_count; ++i) {
        m_meshes[i]     = mesh_data();
        m_mesh_names[i] = std::string();
    }
    m_mesh_count = 0;

    for (size_t i = 0; i < m_palette_count; ++i) {
        m_palettes[i]      = palette_data();
        m_palette_names[i] = std::string();
    }
    m_palette_count = 0;

    m_particle_effects.clear();
    m_particle_effect_names.clear();
    mark_particle_effects_changed();
}

}  // namespace lumi
