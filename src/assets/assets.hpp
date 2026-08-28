#pragma once

#include <string>
#include <unordered_map>

#include "assets/buffer_data.hpp"
#include "assets/mesh_data.hpp"
#include "assets/shader_data.hpp"
#include "assets/texture_data.hpp"

namespace lumi {

class assets {
   public:
    assets()  = default;
    ~assets() = default;

    assets(const assets&)            = delete;
    assets& operator=(const assets&) = delete;
    assets(assets&&)                 = default;
    assets& operator=(assets&&)      = default;

    // Textures — decoded via stb_image, stored as raw RGBA pixels
    [[nodiscard]] bool  load_texture(const std::string& name,
                                     const std::string& path);
    texture_data*       get_texture(const std::string& name);
    const texture_data* get_texture(const std::string& name) const;
    void                unload_texture(const std::string& name);

    // Shaders — raw compiled bytecode (SPIR-V, DXBC, etc.)
    [[nodiscard]] bool load_shader(const std::string& name,
                                   const std::string& path);
    shader_data*       get_shader(const std::string& name);
    const shader_data* get_shader(const std::string& name) const;
    void               unload_shader(const std::string& name);

    // Buffers — raw binary data (vertex, index, uniform, etc.)
    [[nodiscard]] bool load_buffer(const std::string& name,
                                   const std::string& path);
    buffer_data*       get_buffer(const std::string& name);
    const buffer_data* get_buffer(const std::string& name) const;
    void               unload_buffer(const std::string& name);

    // Meshes — glTF/GLB models flattened into one vertex/index buffer pair
    [[nodiscard]] bool load_mesh(const std::string& name,
                                 const std::string& path);
    mesh_data*         get_mesh(const std::string& name);
    const mesh_data*   get_mesh(const std::string& name) const;
    void               unload_mesh(const std::string& name);

    void clear();

   private:
    std::unordered_map<std::string, texture_data> textures_;
    std::unordered_map<std::string, shader_data>  shaders_;
    std::unordered_map<std::string, buffer_data>  buffers_;
    std::unordered_map<std::string, mesh_data>    meshes_;
};

}  // namespace lumi
