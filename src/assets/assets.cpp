#include "assets/assets.hpp"

#include <cstdio>
#include <fstream>
#include <iterator>

#include <stb_image.h>

#include "assets/gltf.hpp"

namespace lumi {

// ---- Textures ---------------------------------------------------------------

bool assets::load_texture(const std::string& name, const std::string& path)
{
    int      w, h, ch;
    uint8_t* raw = stbi_load(path.c_str(), &w, &h, &ch, 4);  // force RGBA
    if (!raw) {
        fprintf(stderr, "assets: failed to load texture '%s' from '%s': %s\n",
                name.c_str(), path.c_str(), stbi_failure_reason());
        return false;
    }

    const size_t         size = static_cast<size_t>(w) * h * 4;
    std::vector<uint8_t> pixels(raw, raw + size);
    stbi_image_free(raw);

    textures_.emplace(std::piecewise_construct, std::forward_as_tuple(name),
                      std::forward_as_tuple(static_cast<uint32_t>(w),
                                            static_cast<uint32_t>(h),
                                            uint8_t{4}, std::move(pixels)));
    return true;
}

texture_data* assets::get_texture(const std::string& name)
{
    auto it = textures_.find(name);
    return it != textures_.end() ? &it->second : nullptr;
}

const texture_data* assets::get_texture(const std::string& name) const
{
    auto it = textures_.find(name);
    return it != textures_.end() ? &it->second : nullptr;
}

void assets::unload_texture(const std::string& name)
{
    textures_.erase(name);
}

// ---- Shaders ----------------------------------------------------------------

bool assets::load_shader(const std::string& name, const std::string& path)
{
    std::ifstream file(path, std::ios::binary);
    if (!file.is_open()) {
        fprintf(stderr, "assets: failed to open shader '%s' from '%s'\n",
                name.c_str(), path.c_str());
        return false;
    }

    std::vector<uint8_t> bytecode((std::istreambuf_iterator<char>(file)),
                                  std::istreambuf_iterator<char>());

    shaders_.emplace(std::piecewise_construct, std::forward_as_tuple(name),
                     std::forward_as_tuple(std::move(bytecode)));
    return true;
}

shader_data* assets::get_shader(const std::string& name)
{
    auto it = shaders_.find(name);
    return it != shaders_.end() ? &it->second : nullptr;
}

const shader_data* assets::get_shader(const std::string& name) const
{
    auto it = shaders_.find(name);
    return it != shaders_.end() ? &it->second : nullptr;
}

void assets::unload_shader(const std::string& name)
{
    shaders_.erase(name);
}

// ---- Buffers ----------------------------------------------------------------

bool assets::load_buffer(const std::string& name, const std::string& path)
{
    std::ifstream file(path, std::ios::binary);
    if (!file.is_open()) {
        fprintf(stderr, "assets: failed to open buffer '%s' from '%s'\n",
                name.c_str(), path.c_str());
        return false;
    }

    std::vector<uint8_t> data((std::istreambuf_iterator<char>(file)),
                              std::istreambuf_iterator<char>());

    buffers_.emplace(std::piecewise_construct, std::forward_as_tuple(name),
                     std::forward_as_tuple(std::move(data)));
    return true;
}

buffer_data* assets::get_buffer(const std::string& name)
{
    auto it = buffers_.find(name);
    return it != buffers_.end() ? &it->second : nullptr;
}

const buffer_data* assets::get_buffer(const std::string& name) const
{
    auto it = buffers_.find(name);
    return it != buffers_.end() ? &it->second : nullptr;
}

void assets::unload_buffer(const std::string& name)
{
    buffers_.erase(name);
}

// ---- Meshes -----------------------------------------------------------------

bool assets::load_mesh(const std::string& name, const std::string& path)
{
    mesh_data mesh;
    if (!load_gltf_mesh(path, mesh)) {
        fprintf(stderr, "assets: failed to load mesh '%s' from '%s'\n",
                name.c_str(), path.c_str());
        return false;
    }

    meshes_.insert_or_assign(name, std::move(mesh));
    return true;
}

mesh_data* assets::get_mesh(const std::string& name)
{
    auto it = meshes_.find(name);
    return it != meshes_.end() ? &it->second : nullptr;
}

const mesh_data* assets::get_mesh(const std::string& name) const
{
    auto it = meshes_.find(name);
    return it != meshes_.end() ? &it->second : nullptr;
}

void assets::unload_mesh(const std::string& name)
{
    meshes_.erase(name);
}

// ---- Misc -------------------------------------------------------------------

void assets::clear()
{
    textures_.clear();
    shaders_.clear();
    buffers_.clear();
    meshes_.clear();
}

}  // namespace lumi
