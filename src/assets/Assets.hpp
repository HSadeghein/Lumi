#pragma once

#include <string>
#include <unordered_map>

#include "assets/BufferData.hpp"
#include "assets/ShaderData.hpp"
#include "assets/TextureData.hpp"

namespace assets {

class Assets {
   public:
    Assets()  = default;
    ~Assets() = default;

    Assets(const Assets&)            = delete;
    Assets& operator=(const Assets&) = delete;
    Assets(Assets&&)                 = default;
    Assets& operator=(Assets&&)      = default;

    // Textures — decoded via stb_image, stored as raw RGBA pixels
    [[nodiscard]] bool LoadTexture(const std::string& name,
                                   const std::string& path);
    TextureData*       GetTexture(const std::string& name);
    const TextureData* GetTexture(const std::string& name) const;
    void               UnloadTexture(const std::string& name);

    // Shaders — raw compiled bytecode (SPIR-V, DXBC, etc.)
    [[nodiscard]] bool LoadShader(const std::string& name,
                                  const std::string& path);
    ShaderData*        GetShader(const std::string& name);
    const ShaderData*  GetShader(const std::string& name) const;
    void               UnloadShader(const std::string& name);

    // Buffers — raw binary data (vertex, index, uniform, etc.)
    [[nodiscard]] bool LoadBuffer(const std::string& name,
                                  const std::string& path);
    BufferData*        GetBuffer(const std::string& name);
    const BufferData*  GetBuffer(const std::string& name) const;
    void               UnloadBuffer(const std::string& name);

    void Clear();

   private:
    std::unordered_map<std::string, TextureData> m_textures;
    std::unordered_map<std::string, ShaderData>  m_shaders;
    std::unordered_map<std::string, BufferData>  m_buffers;
};

}  // namespace assets
