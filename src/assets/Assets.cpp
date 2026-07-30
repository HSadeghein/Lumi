#include "assets/Assets.hpp"

#include <cstdio>
#include <fstream>
#include <iterator>

#include <stb_image.h>

namespace assets {

// ---- Textures ---------------------------------------------------------------

bool Assets::LoadTexture(const std::string& name, const std::string& path)
{
    int      w, h, ch;
    uint8_t* raw = stbi_load(path.c_str(), &w, &h, &ch, 4);  // force RGBA
    if (!raw) {
        fprintf(stderr, "Assets: failed to load texture '%s' from '%s': %s\n",
                name.c_str(), path.c_str(), stbi_failure_reason());
        return false;
    }

    const size_t         size = static_cast<size_t>(w) * h * 4;
    std::vector<uint8_t> pixels(raw, raw + size);
    stbi_image_free(raw);

    m_textures.emplace(std::piecewise_construct, std::forward_as_tuple(name),
                       std::forward_as_tuple(static_cast<uint32_t>(w),
                                             static_cast<uint32_t>(h),
                                             uint8_t{4}, std::move(pixels)));
    return true;
}

TextureData* Assets::GetTexture(const std::string& name)
{
    auto it = m_textures.find(name);
    return it != m_textures.end() ? &it->second : nullptr;
}

const TextureData* Assets::GetTexture(const std::string& name) const
{
    auto it = m_textures.find(name);
    return it != m_textures.end() ? &it->second : nullptr;
}

void Assets::UnloadTexture(const std::string& name)
{
    m_textures.erase(name);
}

// ---- Shaders ----------------------------------------------------------------

bool Assets::LoadShader(const std::string& name, const std::string& path)
{
    std::ifstream file(path, std::ios::binary);
    if (!file.is_open()) {
        fprintf(stderr, "Assets: failed to open shader '%s' from '%s'\n",
                name.c_str(), path.c_str());
        return false;
    }

    std::vector<uint8_t> bytecode((std::istreambuf_iterator<char>(file)),
                                  std::istreambuf_iterator<char>());

    m_shaders.emplace(std::piecewise_construct, std::forward_as_tuple(name),
                      std::forward_as_tuple(std::move(bytecode)));
    return true;
}

ShaderData* Assets::GetShader(const std::string& name)
{
    auto it = m_shaders.find(name);
    return it != m_shaders.end() ? &it->second : nullptr;
}

const ShaderData* Assets::GetShader(const std::string& name) const
{
    auto it = m_shaders.find(name);
    return it != m_shaders.end() ? &it->second : nullptr;
}

void Assets::UnloadShader(const std::string& name)
{
    m_shaders.erase(name);
}

// ---- Buffers ----------------------------------------------------------------

bool Assets::LoadBuffer(const std::string& name, const std::string& path)
{
    std::ifstream file(path, std::ios::binary);
    if (!file.is_open()) {
        fprintf(stderr, "Assets: failed to open buffer '%s' from '%s'\n",
                name.c_str(), path.c_str());
        return false;
    }

    std::vector<uint8_t> data((std::istreambuf_iterator<char>(file)),
                              std::istreambuf_iterator<char>());

    m_buffers.emplace(std::piecewise_construct, std::forward_as_tuple(name),
                      std::forward_as_tuple(std::move(data)));
    return true;
}

BufferData* Assets::GetBuffer(const std::string& name)
{
    auto it = m_buffers.find(name);
    return it != m_buffers.end() ? &it->second : nullptr;
}

const BufferData* Assets::GetBuffer(const std::string& name) const
{
    auto it = m_buffers.find(name);
    return it != m_buffers.end() ? &it->second : nullptr;
}

void Assets::UnloadBuffer(const std::string& name)
{
    m_buffers.erase(name);
}

// ---- Misc -------------------------------------------------------------------

void Assets::Clear()
{
    m_textures.clear();
    m_shaders.clear();
    m_buffers.clear();
}

}  // namespace assets
