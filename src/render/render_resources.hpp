#pragma once

#include <array>
#include <cstdint>
#include <vector>

#include "assets/assets.hpp"
#include "render/sdl_backend.hpp"

namespace lumi {

// A mesh_data uploaded to the GPU: vertices and 32-bit indices live in
// render_resources' shared vertex/index arenas rather than a buffer of their
// own, at base_vertex/base_index, and the primitive ranges (already relative
// to base_index) are what a draw call — direct or indirect — issues over.
struct gpu_mesh {
    uint32_t                    base_vertex   = 0;
    uint32_t                    base_index    = 0;
    uint32_t                    vertex_count  = 0;
    uint32_t                    index_count   = 0;
    std::vector<mesh_primitive> primitives;
    // Copied alongside the primitives so a draw can look up its base color
    // without holding on to the mesh_data the buffers came from.
    std::vector<mesh_material> materials;
    // Bounds of the uploaded vertices, in the model's own units. A caller needs
    // them to scale the model into world space, and cannot read them back off
    // the GPU buffers.
    float3 bounds_min;
    float3 bounds_max;
};

class render_resources {
   public:
    // All GPU-side binding metadata lives here, not in assets.
    struct shader_upload_desc {
        SDL_GPUShaderStage  stage           = SDL_GPU_SHADERSTAGE_VERTEX;
        SDL_GPUShaderFormat format          = SDL_GPU_SHADERFORMAT_SPIRV;
        const char*         entry_point     = "main";
        uint32_t            sampler_count   = 0;
        uint32_t            uniform_buffers = 0;
    };

    // vertex_capacity/index_capacity size the shared arena every uploaded
    // mesh's geometry is bump-allocated from — the caller sums the vertex/
    // index counts of whatever meshes it already knows it will load (static,
    // level-load-time content) and passes the exact totals in. Meshes loaded
    // later that were not accounted for will fail to upload once the arena
    // fills; that content belongs behind a separate, dynamically-sized path
    // rather than sharing this one. Room for unit_box() is added on top, so
    // the caller only counts its own meshes.
    render_resources(sdl_backend& backend, uint32_t vertex_capacity,
                     uint32_t index_capacity);
    ~render_resources();

    render_resources(const render_resources&)            = delete;
    render_resources& operator=(const render_resources&) = delete;

    // Uploads the texture from assets on first call for this handle; returns
    // the cached GPU texture after that. Same pool slot as assets' texture
    // pool, so the handle from assets::load_texture indexes straight in.
    SDL_GPUTexture* get_or_upload_texture(assets&        asset_store,
                                          texture_handle handle);

    // Uploads the mesh from assets on first call for this handle; returns the
    // cached GPU mesh after that.
    const gpu_mesh* get_or_upload_mesh(assets& asset_store, mesh_handle handle);

    // Uploads the shader from assets on first call for this handle; returns
    // the cached GPU shader after that.
    SDL_GPUShader* get_or_upload_shader(assets&                   asset_store,
                                        shader_handle             handle,
                                        const shader_upload_desc& desc);

    // Built-in unit cube spanning (0,0,0)-(1,1,1), one primitive, uploaded by
    // the constructor. Boxes are drawn as this mesh through the mesh pipeline,
    // scaled and placed by their object constants. Its vertex colours carry a
    // fixed per-face brightness, so it reads as solid when drawn unlit.
    // index_count is 0 if the upload failed.
    const gpu_mesh& unit_box() const { return m_unit_box; }

    // Backs every gpu_mesh's base_vertex/base_index — bind these once and
    // every uploaded mesh's primitives draw out of them.
    SDL_GPUBuffer* vertex_arena() const { return m_vertex_arena; }
    SDL_GPUBuffer* index_arena() const { return m_index_arena; }

   private:
    // Bump-allocates `data`'s geometry into the arenas and fills `out`.
    // Returns false, leaving `out` untouched, when the arenas are full.
    bool upload_mesh(const mesh_data& data, gpu_mesh& out);

    sdl_backend& m_backend;

    // One slot per possible handle, same capacity as the matching assets pool
    // — get_or_upload_*(handle) is a direct m_*[handle] read. A null texture/
    // shader pointer (or gpu_mesh.vertex_count == 0) means "not uploaded yet".
    std::array<SDL_GPUTexture*, assets::MAX_TEXTURES> m_textures{};
    std::array<SDL_GPUShader*, assets::MAX_SHADERS>   m_shaders{};
    std::array<gpu_mesh, assets::MAX_MESHES>          m_meshes{};
    gpu_mesh                                          m_unit_box;

    // Shared bump-allocated arenas every uploaded mesh's geometry lives in.
    SDL_GPUBuffer* m_vertex_arena    = nullptr;
    SDL_GPUBuffer* m_index_arena     = nullptr;
    uint32_t       m_vertex_capacity = 0;
    uint32_t       m_index_capacity  = 0;
    uint32_t       m_vertex_cursor   = 0;
    uint32_t       m_index_cursor    = 0;
};

}  // namespace lumi
