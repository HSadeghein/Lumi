#pragma once

#include <array>
#include <cstddef>
#include <span>
#include <string>
#include <vector>

#include "assets/buffer_data.hpp"
#include "assets/mesh_data.hpp"
#include "assets/palette_data.hpp"
#include "assets/shader_data.hpp"
#include "assets/texture_data.hpp"
#include "core/handles.hpp"
#include "core/particle_effect.hpp"

namespace lumi {

// Fixed-capacity pools for every asset type: each is a std::array allocated
// once, with load_* handing back a handle that is just the slot index. A
// caller loads (or looks up) an asset once, keeps the handle, and every later
// access is get_*(handle) — a direct pool[handle] read, no name lookup.
class assets {
   public:
    static constexpr size_t MAX_TEXTURES         = 64;
    static constexpr size_t MAX_SHADERS          = 64;
    static constexpr size_t MAX_BUFFERS          = 64;
    static constexpr size_t MAX_MESHES           = 64;
    static constexpr size_t MAX_PALETTES         = 16;
    static constexpr size_t MAX_PARTICLE_EFFECTS = lumi::MAX_PARTICLE_EFFECTS;

    assets()  = default;
    ~assets() = default;

    assets(const assets&)            = delete;
    assets& operator=(const assets&) = delete;
    assets(assets&&)                 = default;
    assets& operator=(assets&&)      = default;

    // Textures — decoded via stb_image, stored as raw RGBA pixels
    texture_handle      load_texture(const std::string& name,
                                     const std::string& path);
    texture_data*       get_texture(texture_handle handle);
    const texture_data* get_texture(texture_handle handle) const;
    void                unload_texture(texture_handle handle);

    // Shaders — raw compiled bytecode (SPIR-V, DXBC, etc.)
    shader_handle load_shader(const std::string& name, const std::string& path);
    shader_data*  get_shader(shader_handle handle);
    const shader_data* get_shader(shader_handle handle) const;
    void               unload_shader(shader_handle handle);

    // Buffers — raw binary data (vertex, index, uniform, etc.)
    buffer_handle load_buffer(const std::string& name, const std::string& path);
    buffer_data*  get_buffer(buffer_handle handle);
    const buffer_data* get_buffer(buffer_handle handle) const;
    void               unload_buffer(buffer_handle handle);

    // Meshes — glTF/GLB models flattened into one vertex/index buffer pair
    mesh_handle load_mesh(const std::string& name, const std::string& path);
    mesh_data*  get_mesh(mesh_handle handle);
    const mesh_data* get_mesh(mesh_handle handle) const;
    void             unload_mesh(mesh_handle handle);

    // Palettes - Lospec .hex files (see palette_data), for the post pass's
    // palette snap. Listed by index for the overlay: handles run
    // 0..palette_count()-1.
    palette_handle      load_palette(const std::string& name,
                                     const std::string& path);
    const palette_data* get_palette(palette_handle handle) const;
    const std::string&  palette_name(palette_handle handle) const;
    size_t              palette_count() const { return m_palette_count; }
    // The handle of the palette loaded as `name`, or an invalid one.
    palette_handle find_palette(const std::string& name) const;

    // Particle effects - authored data (core/particle_effect.hpp), loaded
    // from .particle files by load_particle_effects
    // (assets/particle_effect_io.hpp) and edited live in the Particles tab.
    // add_particle_effect stores `effect` under `name`, replacing an effect
    // of that name, and returns its handle (invalid when the pool is full).
    particle_effect_handle add_particle_effect(const std::string&     name,
                                               const particle_effect& effect);
    particle_effect*       get_particle_effect(particle_effect_handle handle);
    const particle_effect* get_particle_effect(
        particle_effect_handle handle) const;
    // The handle of the effect called `name`, or an invalid one.
    particle_effect_handle find_particle_effect(const std::string& name) const;
    std::span<const std::string> particle_effect_names() const
    {
        return m_particle_effect_names;
    }
    size_t particle_effect_count() const { return m_particle_effects.size(); }
    // Changes whenever an effect is added or edited (editors call
    // mark_particle_effects_changed after writing through
    // get_particle_effect), so the renderer re-bakes only then.
    uint32_t particle_effects_version() const
    {
        return m_particle_effects_version;
    }
    void mark_particle_effects_changed() { ++m_particle_effects_version; }

    // Names of the loaded textures and meshes, indexed by handle. Lets code
    // that cannot see this class (prefab files, the editor) name an asset.
    std::span<const std::string> texture_names() const
    {
        return {m_texture_names.data(), m_texture_count};
    }
    std::span<const std::string> mesh_names() const
    {
        return {m_mesh_names.data(), m_mesh_count};
    }

    void clear();

   private:
    // Returns the slot for `name` (loaded already or free), and whether it
    // was already loaded. Grows m_*_count only when a genuinely new slot is
    // handed out.
    texture_handle find_or_alloc_texture(const std::string& name, bool& found);
    shader_handle  find_or_alloc_shader(const std::string& name, bool& found);
    buffer_handle  find_or_alloc_buffer(const std::string& name, bool& found);
    mesh_handle    find_or_alloc_mesh(const std::string& name, bool& found);

    texture_handle find_texture(const std::string& name) const;
    shader_handle  find_shader(const std::string& name) const;
    buffer_handle  find_buffer(const std::string& name) const;
    mesh_handle    find_mesh(const std::string& name) const;

    std::array<std::string, MAX_TEXTURES>  m_texture_names{};
    std::array<texture_data, MAX_TEXTURES> m_textures{};
    size_t                                 m_texture_count = 0;

    std::array<std::string, MAX_SHADERS> m_shader_names{};
    std::array<shader_data, MAX_SHADERS> m_shaders{};
    size_t                               m_shader_count = 0;

    std::array<std::string, MAX_BUFFERS> m_buffer_names{};
    std::array<buffer_data, MAX_BUFFERS> m_buffers{};
    size_t                               m_buffer_count = 0;

    std::array<std::string, MAX_MESHES> m_mesh_names{};
    std::array<mesh_data, MAX_MESHES>   m_meshes{};
    size_t                              m_mesh_count = 0;

    std::array<std::string, MAX_PALETTES>  m_palette_names{};
    std::array<palette_data, MAX_PALETTES> m_palettes{};
    size_t                                 m_palette_count = 0;

    // Vectors rather than arrays: an effect is a few kilobytes, too much to
    // keep inline in a class that is built on the stack. Reserved to
    // MAX_PARTICLE_EFFECTS on first use, so handles stay stable.
    std::vector<particle_effect> m_particle_effects;
    std::vector<std::string>     m_particle_effect_names;
    uint32_t                     m_particle_effects_version = 0;
};

}  // namespace lumi
