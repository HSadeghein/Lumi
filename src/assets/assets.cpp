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
            return static_cast<texture_handle>(i);
    return INVALID_HANDLE;
}

texture_handle assets::find_or_alloc_texture(const std::string& name,
                                             bool& found)
{
    const texture_handle existing = find_texture(name);
    if (existing != INVALID_HANDLE) {
        found = true;
        return existing;
    }

    found = false;
    if (m_texture_count >= MAX_TEXTURES) {
        fprintf(stderr,
                "assets: texture pool full (max %zu), cannot load '%s'\n",
                MAX_TEXTURES, name.c_str());
        return INVALID_HANDLE;
    }

    const texture_handle handle = static_cast<texture_handle>(m_texture_count);
    m_texture_names[handle]     = name;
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
        return INVALID_HANDLE;
    }

    const size_t         size = static_cast<size_t>(w) * h * 4;
    std::vector<uint8_t> pixels(raw, raw + size);
    stbi_image_free(raw);

    bool                 found;
    const texture_handle handle = find_or_alloc_texture(name, found);
    if (handle == INVALID_HANDLE)
        return INVALID_HANDLE;

    m_textures[handle] = texture_data(static_cast<uint32_t>(w),
                                      static_cast<uint32_t>(h), uint8_t{4},
                                      std::move(pixels));
    return handle;
}

texture_data* assets::get_texture(texture_handle handle)
{
    return handle < m_texture_count ? &m_textures[handle] : nullptr;
}

const texture_data* assets::get_texture(texture_handle handle) const
{
    return handle < m_texture_count ? &m_textures[handle] : nullptr;
}

void assets::unload_texture(texture_handle handle)
{
    if (handle >= m_texture_count)
        return;
    m_textures[handle]      = texture_data();
    m_texture_names[handle] = std::string();
}

// ---- Shaders ----------------------------------------------------------------

shader_handle assets::find_shader(const std::string& name) const
{
    for (size_t i = 0; i < m_shader_count; ++i)
        if (m_shader_names[i] == name)
            return static_cast<shader_handle>(i);
    return INVALID_HANDLE;
}

shader_handle assets::find_or_alloc_shader(const std::string& name,
                                           bool& found)
{
    const shader_handle existing = find_shader(name);
    if (existing != INVALID_HANDLE) {
        found = true;
        return existing;
    }

    found = false;
    if (m_shader_count >= MAX_SHADERS) {
        fprintf(stderr,
                "assets: shader pool full (max %zu), cannot load '%s'\n",
                MAX_SHADERS, name.c_str());
        return INVALID_HANDLE;
    }

    const shader_handle handle = static_cast<shader_handle>(m_shader_count);
    m_shader_names[handle]     = name;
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
        return INVALID_HANDLE;
    }

    std::vector<uint8_t> bytecode((std::istreambuf_iterator<char>(file)),
                                  std::istreambuf_iterator<char>());

    bool                found;
    const shader_handle handle = find_or_alloc_shader(name, found);
    if (handle == INVALID_HANDLE)
        return INVALID_HANDLE;

    m_shaders[handle] = shader_data(std::move(bytecode));
    return handle;
}

shader_data* assets::get_shader(shader_handle handle)
{
    return handle < m_shader_count ? &m_shaders[handle] : nullptr;
}

const shader_data* assets::get_shader(shader_handle handle) const
{
    return handle < m_shader_count ? &m_shaders[handle] : nullptr;
}

void assets::unload_shader(shader_handle handle)
{
    if (handle >= m_shader_count)
        return;
    m_shaders[handle]      = shader_data();
    m_shader_names[handle] = std::string();
}

// ---- Buffers ----------------------------------------------------------------

buffer_handle assets::find_buffer(const std::string& name) const
{
    for (size_t i = 0; i < m_buffer_count; ++i)
        if (m_buffer_names[i] == name)
            return static_cast<buffer_handle>(i);
    return INVALID_HANDLE;
}

buffer_handle assets::find_or_alloc_buffer(const std::string& name,
                                           bool& found)
{
    const buffer_handle existing = find_buffer(name);
    if (existing != INVALID_HANDLE) {
        found = true;
        return existing;
    }

    found = false;
    if (m_buffer_count >= MAX_BUFFERS) {
        fprintf(stderr,
                "assets: buffer pool full (max %zu), cannot load '%s'\n",
                MAX_BUFFERS, name.c_str());
        return INVALID_HANDLE;
    }

    const buffer_handle handle = static_cast<buffer_handle>(m_buffer_count);
    m_buffer_names[handle]     = name;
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
        return INVALID_HANDLE;
    }

    std::vector<uint8_t> data((std::istreambuf_iterator<char>(file)),
                              std::istreambuf_iterator<char>());

    bool                found;
    const buffer_handle handle = find_or_alloc_buffer(name, found);
    if (handle == INVALID_HANDLE)
        return INVALID_HANDLE;

    m_buffers[handle] = buffer_data(std::move(data));
    return handle;
}

buffer_data* assets::get_buffer(buffer_handle handle)
{
    return handle < m_buffer_count ? &m_buffers[handle] : nullptr;
}

const buffer_data* assets::get_buffer(buffer_handle handle) const
{
    return handle < m_buffer_count ? &m_buffers[handle] : nullptr;
}

void assets::unload_buffer(buffer_handle handle)
{
    if (handle >= m_buffer_count)
        return;
    m_buffers[handle]      = buffer_data();
    m_buffer_names[handle] = std::string();
}

// ---- Meshes -----------------------------------------------------------------

mesh_handle assets::find_mesh(const std::string& name) const
{
    for (size_t i = 0; i < m_mesh_count; ++i)
        if (m_mesh_names[i] == name)
            return static_cast<mesh_handle>(i);
    return INVALID_HANDLE;
}

mesh_handle assets::find_or_alloc_mesh(const std::string& name, bool& found)
{
    const mesh_handle existing = find_mesh(name);
    if (existing != INVALID_HANDLE) {
        found = true;
        return existing;
    }

    found = false;
    if (m_mesh_count >= MAX_MESHES) {
        fprintf(stderr, "assets: mesh pool full (max %zu), cannot load '%s'\n",
                MAX_MESHES, name.c_str());
        return INVALID_HANDLE;
    }

    const mesh_handle handle = static_cast<mesh_handle>(m_mesh_count);
    m_mesh_names[handle]     = name;
    ++m_mesh_count;
    return handle;
}

mesh_handle assets::load_mesh(const std::string& name, const std::string& path)
{
    mesh_data mesh;
    if (!load_gltf_mesh(path, mesh)) {
        fprintf(stderr, "assets: failed to load mesh '%s' from '%s'\n",
                name.c_str(), path.c_str());
        return INVALID_HANDLE;
    }

    bool              found;
    const mesh_handle handle = find_or_alloc_mesh(name, found);
    if (handle == INVALID_HANDLE)
        return INVALID_HANDLE;

    m_meshes[handle] = std::move(mesh);
    return handle;
}

mesh_data* assets::get_mesh(mesh_handle handle)
{
    return handle < m_mesh_count ? &m_meshes[handle] : nullptr;
}

const mesh_data* assets::get_mesh(mesh_handle handle) const
{
    return handle < m_mesh_count ? &m_meshes[handle] : nullptr;
}

void assets::unload_mesh(mesh_handle handle)
{
    if (handle >= m_mesh_count)
        return;
    m_meshes[handle]      = mesh_data();
    m_mesh_names[handle] = std::string();
}

// ---- Misc -------------------------------------------------------------------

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
        m_meshes[i]      = mesh_data();
        m_mesh_names[i]  = std::string();
    }
    m_mesh_count = 0;
}

}  // namespace lumi
