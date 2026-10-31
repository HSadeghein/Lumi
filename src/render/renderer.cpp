#include "render/renderer.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <filesystem>
#include <vector>

#include "platform/platform.hpp"
#include "render/frame_state.hpp"
#include "render/gpu_upload.hpp"
#include "render/imgui_overlay.hpp"
#include "render/render_list.hpp"
#include "render/screenshot.hpp"
#include "shared/color_space.h"
#include "shared/composite_constants.h"
#include "shared/light_constants.h"
#include "shared/material_ids.h"
#include "shared/object_constants.h"
#include "shared/post_constants.h"
#include "shared/shadow_constants.h"

namespace {

// Shader source lives in assets/shaders/ (a folder per pass, see its
// README.md), staged next to the executable by CMake and read at startup;
// these are the paths inside that directory.
// Each pipeline's two stages share one file, as separate entry points.
constexpr const char* MESH_SHADER_FILE            = "geometry/mesh.hlsl";
constexpr const char* SPRITE_SHADER_FILE          = "geometry/sprite.hlsl";
constexpr const char* COMPOSITE_SHADER_FILE       = "lighting/composite.hlsl";
constexpr const char* POST_SHADER_FILE            = "post/post.hlsl";
constexpr const char* SHADOW_SHADER_FILE          = "shadow/mesh.hlsl";
constexpr const char* SHADOW_SPRITE_SHADER_FILE   = "shadow/sprite.hlsl";
constexpr const char* PARTICLE_SHADER_FILE        = "particles/draw.hlsl";
constexpr const char* PARTICLE_SHADOW_SHADER_FILE = "shadow/particle.hlsl";
constexpr const char* SMOKE_RESOLVE_SHADER_FILE   = "smoke/render/resolve.hlsl";

constexpr const char* VERTEX_ENTRY_POINT   = "vertex_main";
constexpr const char* FRAGMENT_ENTRY_POINT = "fragment_main";
// particles/draw.hlsl's second fragment stage, for solid particles.
constexpr const char* GBUFFER_FRAGMENT_ENTRY_POINT = "fragment_gbuffer";

// Vertices per sprite quad: two triangles, expanded in geometry/sprite.hlsl.
constexpr uint32_t SPRITE_QUAD_VERTEX_COUNT = 6;

// Bytes per uint of the particle indirect-argument buffer, whose records sit
// at PARTICLE_ARGS_* uint offsets.
constexpr uint32_t PARTICLE_ARG_BYTES = sizeof(uint32_t);

// The composite and post passes' full-screen triangle, expanded in their
// vertex shaders.
constexpr uint32_t FULLSCREEN_TRIANGLE_VERTEX_COUNT = 3;

// lumi::light_type is what the CPU side speaks, LIGHT_TYPE_* what the shaders
// switch on; a light is packed by casting one to the other.
static_assert(static_cast<uint32_t>(lumi::light_type::point) ==
              LIGHT_TYPE_POINT);
static_assert(lumi::LIGHT_TYPE_COUNT == 1,
              "a light type was added: give it a LIGHT_TYPE_* constant in "
              "shared/light_constants.h, a static_assert above and an "
              "evaluate function in shared/lighting.h, then bump this count");

// lumi::tonemap_operator / agx_look and the TONEMAP_* / AGX_LOOK_* values
// post/post.hlsl switches on, the same way light types are checked above.
static_assert(static_cast<uint32_t>(lumi::tonemap_operator::none) ==
              TONEMAP_NONE);
static_assert(static_cast<uint32_t>(lumi::tonemap_operator::agx) ==
              TONEMAP_AGX);
static_assert(lumi::TONEMAP_OPERATOR_COUNT == 2,
              "a tonemap operator was added: give it a TONEMAP_* constant in "
              "shared/post_constants.h, a static_assert above and a case in "
              "shared/tonemap.h, then bump this count");
static_assert(static_cast<uint32_t>(lumi::agx_look::golden) ==
                  AGX_LOOK_GOLDEN &&
              static_cast<uint32_t>(lumi::agx_look::punchy) == AGX_LOOK_PUNCHY);
static_assert(lumi::MAX_PALETTE_COLORS == POST_MAX_PALETTE_COLORS);
static_assert(lumi::MAX_SHADOW_CASCADES == SHADOW_MAX_CASCADES);

// Rasterizer depth bias on every shadow caster, on top of the lookup's own
// normal offset and bias (shadow_settings): the constant part is in steps of
// the atlas' depth precision, the slope part scales with how steeply a
// surface faces away from the sun, which is where acne starts.
constexpr float SHADOW_CASTER_BIAS_CONSTANT = 2.0f;
constexpr float SHADOW_CASTER_BIAS_SLOPE    = 2.0f;

// The orthographic game camera's rays are all parallel, so the sky is seen
// through a virtual lens instead (see composite_constants::sky_forward): level,
// with the top of the screen this far up, as a tangent - about 39 degrees.
constexpr float SKY_VIRTUAL_TAN_HALF_HEIGHT = 0.8f;

}  // namespace

namespace lumi {

namespace {

// The colour targets every geometry pipeline writes, in G-buffer slot order.
// No blending: each target is overwritten by the nearest surface.
struct gbuffer_color_targets {
    gpu_color_target_desc descs[GBUFFER_COLOR_TARGET_COUNT]{};

    gbuffer_color_targets()
    {
        descs[GBUFFER_ALBEDO_TARGET].format   = GBUFFER_ALBEDO_FORMAT;
        descs[GBUFFER_EMISSIVE_TARGET].format = GBUFFER_EMISSIVE_FORMAT;
        descs[GBUFFER_MATERIAL_TARGET].format = GBUFFER_MATERIAL_FORMAT;
        descs[GBUFFER_NORMAL_TARGET].format   = GBUFFER_NORMAL_FORMAT;
    }
};

// The target formats pipelines bake in. Taken from the owners at build time,
// so a pipeline never needs to see the owners themselves.
struct target_formats {
    VkFormat gbuffer_depth = VK_FORMAT_UNDEFINED;
    VkFormat shadow_depth  = VK_FORMAT_UNDEFINED;
};

// Points a geometry pipeline at the G-buffer: its colour targets and its depth
// format, depth-tested and written. `targets` must outlive the create call.
void target_gbuffer(gpu_graphics_pipeline_desc&  desc,
                    const gbuffer_color_targets& targets,
                    const target_formats&        formats)
{
    desc.color_targets      = targets.descs;
    desc.color_target_count = GBUFFER_COLOR_TARGET_COUNT;
    desc.depth_format       = formats.gbuffer_depth;
    desc.enable_depth_test  = true;
    desc.enable_depth_write = true;
    desc.compare_op         = VK_COMPARE_OP_LESS_OR_EQUAL;
}

// Points a pipeline at the shadow atlas: depth only, tested and written, with
// the caster bias. Depth clip is off (the desc's default) on purpose: a
// caster nearer the sun than the cascade's near plane is clamped onto it -
// "pancaked" - and still casts, instead of being cut away.
void target_shadow_map(gpu_graphics_pipeline_desc& desc,
                       const target_formats&       formats)
{
    desc.color_target_count         = 0;
    desc.depth_format               = formats.shadow_depth;
    desc.enable_depth_test          = true;
    desc.enable_depth_write         = true;
    desc.compare_op                 = VK_COMPARE_OP_LESS_OR_EQUAL;
    desc.cull_mode                  = VK_CULL_MODE_NONE;
    desc.enable_depth_bias          = true;
    desc.depth_bias_constant_factor = SHADOW_CASTER_BIAS_CONSTANT;
    desc.depth_bias_slope_factor    = SHADOW_CASTER_BIAS_SLOPE;
}

// The mesh vertex layout plus the instance-rate draw id, shared by the mesh
// and shadow pipelines. Mirrors mesh_vertex field for field; the loader
// converts every source file to that layout so this never has to vary per
// mesh.
struct mesh_vertex_input {
    gpu_vertex_buffer_desc buffers[2]{
        {0, sizeof(mesh_vertex), false},
        // Draw id: one uint per indirect draw command, stepped once per
        // instance rather than per vertex so every vertex of a given draw
        // reads the same id - vertex fetch for instance-rate data is offset
        // by a draw's first_instance, unlike SV_InstanceID on every backend.
        {1, sizeof(uint32_t), true},
    };
    gpu_vertex_attribute attributes[5]{
        {0, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof(mesh_vertex, position)},
        {1, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof(mesh_vertex, normal)},
        {2, 0, VK_FORMAT_R32G32_SFLOAT, offsetof(mesh_vertex, uv)},
        {3, 0, VK_FORMAT_R32G32B32A32_SFLOAT, offsetof(mesh_vertex, color)},
        {4, 1, VK_FORMAT_R32_UINT, 0},
    };
};

// Builds the scene pipeline from stages the caller already compiled. Split out
// of renderer::create so a shader reload can rebuild it on its own, leaving the
// buffers and G-buffer alone; the shaders stay owned by the caller, which
// reuses them across reloads.
vk_graphics_pipeline* create_mesh_pipeline(vulkan_backend&       backend,
                                           const target_formats& targets,
                                           vk_shader*            vertex_shader,
                                           vk_shader* fragment_shader)
{
    const mesh_vertex_input     input;
    const gbuffer_color_targets color_targets;

    gpu_graphics_pipeline_desc desc{};
    desc.vertex_shader          = vertex_shader;
    desc.fragment_shader        = fragment_shader;
    desc.vertex_buffers         = input.buffers;
    desc.vertex_buffer_count    = 2;
    desc.vertex_attributes      = input.attributes;
    desc.vertex_attribute_count = 5;
    // Nothing here depends on winding, and culling would hide geometry from any
    // mesh authored with the other one.
    desc.cull_mode = VK_CULL_MODE_NONE;
    desc.name      = "mesh";
    target_gbuffer(desc, color_targets, targets);
    return backend.create_graphics_pipeline(desc);
}

// Builds the sprite pipeline. There is no vertex input at all - the quad is
// generated from SV_VertexID and everything else comes from the sprite
// storage buffer - and no blending, since the fragment stage discards
// transparent texels. Depth is tested and written like the meshes, so sprites
// and 3D geometry occlude each other correctly in either draw order.
vk_graphics_pipeline* create_sprite_pipeline(vulkan_backend&       backend,
                                             const target_formats& targets,
                                             vk_shader* vertex_shader,
                                             vk_shader* fragment_shader)
{
    const gbuffer_color_targets color_targets;

    gpu_graphics_pipeline_desc desc{};
    desc.vertex_shader   = vertex_shader;
    desc.fragment_shader = fragment_shader;
    desc.name            = "sprite";
    target_gbuffer(desc, color_targets, targets);
    return backend.create_graphics_pipeline(desc);
}

// A full-screen triangle with no vertex input writing one colour target of
// `format`, with no depth, blended by `blend`. The composite, post, particle
// and smoke resolve passes are all this shape.
vk_graphics_pipeline* create_fullscreen_pipeline(
    vulkan_backend& backend, VkFormat format, const gpu_blend_state& blend,
    vk_shader* vertex_shader, vk_shader* fragment_shader, const char* name)
{
    const gpu_color_target_desc color_target{format, blend};

    gpu_graphics_pipeline_desc desc{};
    desc.vertex_shader      = vertex_shader;
    desc.fragment_shader    = fragment_shader;
    desc.color_targets      = &color_target;
    desc.color_target_count = 1;
    desc.name               = name;
    return backend.create_graphics_pipeline(desc);
}

// The composite pass lights the G-buffer into the HDR scene target. Every
// pixel is overwritten, so there is nothing to test or blend against.
vk_graphics_pipeline* create_composite_pipeline(
    vulkan_backend& backend, const target_formats& /*targets*/,
    vk_shader* vertex_shader, vk_shader* fragment_shader)
{
    return create_fullscreen_pipeline(backend, SCENE_COLOR_FORMAT, {},
                                      vertex_shader, fragment_shader,
                                      "composite");
}

// The post pass tonemaps the scene target into the swapchain.
vk_graphics_pipeline* create_post_pipeline(vulkan_backend& backend,
                                           const target_formats& /*targets*/,
                                           vk_shader* vertex_shader,
                                           vk_shader* fragment_shader)
{
    return create_fullscreen_pipeline(
        backend, backend.get_swapchain_texture_format(), {}, vertex_shader,
        fragment_shader, "post");
}

// Shadow casters from the frame's own vertex arena and draw ids: the mesh
// pipeline's vertex layout, of which the shader reads the position and the
// draw id.
vk_graphics_pipeline* create_shadow_pipeline(vulkan_backend&       backend,
                                             const target_formats& targets,
                                             vk_shader* vertex_shader,
                                             vk_shader* fragment_shader)
{
    const gpu_vertex_buffer_desc buffers[2] = {
        {0, sizeof(mesh_vertex), false},
        // Instance-rate draw id, as in create_mesh_pipeline.
        {1, sizeof(uint32_t), true},
    };
    const gpu_vertex_attribute attributes[2] = {
        {0, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof(mesh_vertex, position)},
        {1, 1, VK_FORMAT_R32_UINT, 0},
    };

    gpu_graphics_pipeline_desc desc{};
    desc.vertex_shader          = vertex_shader;
    desc.fragment_shader        = fragment_shader;
    desc.vertex_buffers         = buffers;
    desc.vertex_buffer_count    = 2;
    desc.vertex_attributes      = attributes;
    desc.vertex_attribute_count = 2;
    desc.name                   = "shadow";
    target_shadow_map(desc, targets);
    return backend.create_graphics_pipeline(desc);
}

// Sprites into the shadow atlas: no vertex input, like create_sprite_pipeline.
vk_graphics_pipeline* create_shadow_sprite_pipeline(
    vulkan_backend& backend, const target_formats& targets,
    vk_shader* vertex_shader, vk_shader* fragment_shader)
{
    gpu_graphics_pipeline_desc desc{};
    desc.vertex_shader   = vertex_shader;
    desc.fragment_shader = fragment_shader;
    desc.name            = "shadow sprite";
    target_shadow_map(desc, targets);
    return backend.create_graphics_pipeline(desc);
}

// Particles into the HDR scene target after composite: no vertex input, no
// depth target (soft particles read depth as a texture instead), and
// premultiplied-alpha blending, which is also additive blending for a
// fragment that writes alpha 0 - so one pipeline draws both.
vk_graphics_pipeline* create_particle_pipeline(
    vulkan_backend& backend, const target_formats& /*targets*/,
    vk_shader* vertex_shader, vk_shader* fragment_shader)
{
    gpu_blend_state blend{};
    blend.enable_blend          = true;
    blend.src_color_blendfactor = VK_BLEND_FACTOR_ONE;
    blend.dst_color_blendfactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    blend.color_blend_op        = VK_BLEND_OP_ADD;
    blend.src_alpha_blendfactor = VK_BLEND_FACTOR_ONE;
    blend.dst_alpha_blendfactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    blend.alpha_blend_op        = VK_BLEND_OP_ADD;
    return create_fullscreen_pipeline(backend, SCENE_COLOR_FORMAT, blend,
                                      vertex_shader, fragment_shader,
                                      "particle");
}

// The smoke's march target over the HDR scene target: the fragment writes
// (scattered light, transmittance), and the blend makes that
// light + scene x transmittance. Full screen, no vertex input, no depth.
vk_graphics_pipeline* create_smoke_resolve_pipeline(
    vulkan_backend& backend, const target_formats& /*targets*/,
    vk_shader* vertex_shader, vk_shader* fragment_shader)
{
    gpu_blend_state blend{};
    blend.enable_blend          = true;
    blend.src_color_blendfactor = VK_BLEND_FACTOR_ONE;
    blend.dst_color_blendfactor = VK_BLEND_FACTOR_SRC_ALPHA;
    blend.color_blend_op        = VK_BLEND_OP_ADD;
    blend.src_alpha_blendfactor = VK_BLEND_FACTOR_ZERO;
    blend.dst_alpha_blendfactor = VK_BLEND_FACTOR_ONE;
    blend.alpha_blend_op        = VK_BLEND_OP_ADD;
    return create_fullscreen_pipeline(backend, SCENE_COLOR_FORMAT, blend,
                                      vertex_shader, fragment_shader,
                                      "smoke resolve");
}

// Solid particles into the G-buffer, depth-tested and written like sprites.
vk_graphics_pipeline* create_particle_gbuffer_pipeline(
    vulkan_backend& backend, const target_formats& targets,
    vk_shader* vertex_shader, vk_shader* fragment_shader)
{
    const gbuffer_color_targets color_targets;

    gpu_graphics_pipeline_desc desc{};
    desc.vertex_shader   = vertex_shader;
    desc.fragment_shader = fragment_shader;
    desc.name            = "particle gbuffer";
    target_gbuffer(desc, color_targets, targets);
    return backend.create_graphics_pipeline(desc);
}

// Particles into the shadow atlas: no vertex input, like the sprites.
vk_graphics_pipeline* create_particle_shadow_pipeline(
    vulkan_backend& backend, const target_formats& targets,
    vk_shader* vertex_shader, vk_shader* fragment_shader)
{
    gpu_graphics_pipeline_desc desc{};
    desc.vertex_shader   = vertex_shader;
    desc.fragment_shader = fragment_shader;
    desc.name            = "particle shadow";
    target_shadow_map(desc, targets);
    return backend.create_graphics_pipeline(desc);
}

// Nearest-neighbour and clamped. Pixel art stays crisp at any scale and a
// sprite frame never samples its neighbour on the sheet; a G-buffer read gets
// exactly the texel it asked for.
gpu_sampler create_point_sampler(vulkan_backend& backend)
{
    gpu_sampler_desc info{};
    info.min_filter     = VK_FILTER_NEAREST;
    info.mag_filter     = VK_FILTER_NEAREST;
    info.mipmap_mode    = VK_SAMPLER_MIPMAP_MODE_NEAREST;
    info.address_mode_u = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    info.address_mode_v = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    info.address_mode_w = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    return {backend.device(), backend.create_sampler(info)};
}

// The GPU form of one sprite_draw: the quad stands on the bottom-centre of the
// draw's box, halfway into its depth.
sprite_instance make_sprite_instance(const sprite_draw& draw)
{
    sprite_instance instance{};
    instance.anchor  = {draw.min.x + draw.size.x * 0.5f, draw.min.y,
                        draw.min.z + draw.size.z * 0.5f, 1.0f};
    instance.size    = {draw.quad_size.x, draw.quad_size.y, 0.0f, 0.0f};
    instance.uv_rect = draw.uv_rect;
    instance.tint    = srgb_to_linear(draw.tint);
    return instance;
}

// The model matrix that fits a mesh's own bounds into a world-space box, so a
// model authored at any scale lands exactly where the gameplay box says it is.
// Axes the mesh has no extent along (a flat plane, a single point) are left
// unscaled rather than blowing up to infinity.
float4x4 fit_bounds_to_box(const float3& bounds_min, const float3& bounds_max,
                           const float3& target_min, const float3& target_size)
{
    const float3 extent     = bounds_max - bounds_min;
    const float  size[3]    = {target_size.x, target_size.y, target_size.z};
    const float  source[3]  = {extent.x, extent.y, extent.z};
    const float  origin[3]  = {target_min.x, target_min.y, target_min.z};
    const float  minimum[3] = {bounds_min.x, bounds_min.y, bounds_min.z};

    float4x4 model = float4x4::identity();
    for (int axis = 0; axis < 3; ++axis) {
        const float scale =
            source[axis] > 1e-6f ? size[axis] / source[axis] : 1.0f;
        model.m[axis * 4 + axis] = scale;
        model.m[12 + axis]       = origin[axis] - minimum[axis] * scale;
    }
    return model;
}

// The MATERIAL_ID_* a box's surface material is drawn with.
uint32_t box_material_id(surface_material material)
{
    switch (material) {
        case surface_material::pixel_art:
            return MATERIAL_ID_PIXEL_ART;
        case surface_material::lit:
            break;
    }
    return MATERIAL_ID_LIT;
}

// Per-draw constants for `model`, fitted into the world-space box at
// `box_min`/`box_size`, tinted by `color`, glowing with `emissive` and shaded
// as `material_id` (one of MATERIAL_ID_*).
object_constants make_object_constants(
    const float4x4& model, const float3& box_min, const float3& box_size,
    const float4& color, const float4& emissive, uint32_t material_id)
{
    object_constants constants{};
    constants.model = model;

    float normal_scale[3];
    for (int axis = 0; axis < 3; ++axis) {
        const float scale  = model.m[axis * 4 + axis];
        normal_scale[axis] = scale != 0.0f ? 1.0f / scale : 1.0f;
    }
    constants.normal_scale = {normal_scale[0], normal_scale[1], normal_scale[2],
                              0.0f};
    constants.base_color   = color;
    constants.emissive     = emissive;
    constants.bounds_min   = float4::from(box_min, 1.0f);
    constants.bounds_max   = float4::from(box_min + box_size, 1.0f);
    constants.material_id  = material_id;
    return constants;
}

// Records the draw just pushed as `draw_id` as a shadow caster over the box
// at min/size. The command is rebuilt here rather than read back out of the
// draw list, which lives in write-combined upload memory that is slow to read.
void record_caster(std::vector<shadow_caster>& casters, const gpu_mesh& mesh,
                   const mesh_primitive& primitive, uint32_t draw_id,
                   const float3& min, const float3& size)
{
    casters.push_back({make_draw_command(mesh, primitive, draw_id),
                       bounds3{min, min + size},
                       {}});
}

// Pushes one lit draw per primitive of `mesh`, fitted into the box at
// min/size, each tinted by its material's base colour and glowing with its
// emissive, and records each as a shadow caster. All or nothing: returns
// false, pushing nothing, when the list lacks room for every primitive, so a
// mesh is never drawn half-finished.
bool push_mesh_draws(draw_list& draws, std::vector<shadow_caster>& casters,
                     const gpu_mesh& mesh, const float3& min,
                     const float3& size)
{
    const float4x4 model =
        fit_bounds_to_box(mesh.bounds_min, mesh.bounds_max, min, size);

    if (mesh.primitives.size() > draw_list_remaining(draws))
        return false;

    for (const mesh_primitive& primitive : mesh.primitives) {
        float4 color{1.0f, 1.0f, 1.0f, 1.0f};
        float4 emissive{0.0f, 0.0f, 0.0f, 0.0f};
        if (primitive.material >= 0 &&
            static_cast<size_t>(primitive.material) < mesh.materials.size()) {
            const mesh_material& material = mesh.materials[primitive.material];
            const float*         base     = material.base_color;
            color    = {base[0], base[1], base[2], base[3]};
            emissive = {material.emissive[0], material.emissive[1],
                        material.emissive[2], 0.0f};
        }
        const uint32_t draw_id = draws.count;
        draw_list_push(draws, mesh, primitive,
                       make_object_constants(model, min, size, color, emissive,
                                             MATERIAL_ID_LIT));
        record_caster(casters, mesh, primitive, draw_id, min, size);
    }
    return true;
}

// Pushes one non-emissive draw of the unit cube stretched over min/size, with
// the given surface, and records it as a shadow caster. `color` is sRGB as
// authored and is linearized here. Returns false when the list is full or the
// cube never made it into the arena.
bool push_box_draw(draw_list& draws, std::vector<shadow_caster>& casters,
                   const gpu_mesh& unit_box, const float3& min,
                   const float3& size, const float4& color,
                   surface_material material = surface_material::lit)
{
    if (unit_box.primitives.empty())
        return false;

    const float4x4 model =
        fit_bounds_to_box(unit_box.bounds_min, unit_box.bounds_max, min, size);
    const uint32_t draw_id = draws.count;
    if (!draw_list_push(
            draws, unit_box, unit_box.primitives[0],
            make_object_constants(model, min, size, srgb_to_linear(color),
                                  {0.0f, 0.0f, 0.0f, 0.0f},
                                  box_material_id(material))))
        return false;
    record_caster(casters, unit_box, unit_box.primitives[0], draw_id, min,
                  size);
    return true;
}

// Grows `scene` to take in `box`.
void include_bounds(bounds3& scene, bool& empty, const bounds3& box)
{
    if (empty) {
        scene = box;
        empty = false;
        return;
    }
    scene.min = {std::min(scene.min.x, box.min.x),
                 std::min(scene.min.y, box.min.y),
                 std::min(scene.min.z, box.min.z)};
    scene.max = {std::max(scene.max.x, box.max.x),
                 std::max(scene.max.y, box.max.y),
                 std::max(scene.max.z, box.max.z)};
}

// The world-space box a sprite can cover: its gameplay box, widened to the
// quad standing on it, which is usually larger.
bounds3 sprite_bounds(const sprite_draw& draw)
{
    const float  half_quad = std::max(draw.quad_size.x, draw.size.x) * 0.5f;
    const float3 anchor{draw.min.x + draw.size.x * 0.5f, draw.min.y,
                        draw.min.z + draw.size.z * 0.5f};
    return {{anchor.x - half_quad, anchor.y, anchor.z - half_quad},
            {anchor.x + half_quad,
             anchor.y + std::max(draw.quad_size.y, draw.size.y),
             anchor.z + half_quad}};
}

// The composite pass' view of the cascades fitted for this frame, in the
// atlas `map` holds them in, seen through `cam`.
shadow_constants pack_shadow_constants(const shadow_cascade_set& set,
                                       const shadow_settings&    settings,
                                       const shadow_map& map, const camera& cam)
{
    shadow_constants packed{};
    const float      atlas = static_cast<float>(map.atlas_size());
    const float      tile  = static_cast<float>(map.tile_size());
    for (uint32_t i = 0; i < set.count; ++i) {
        const shadow_cascade& cascade     = set.cascades[i];
        packed.cascade_view_projection[i] = cascade.view_projection;
        packed.cascade_atlas_rect[i]      = {
            tile / atlas, tile / atlas,
            static_cast<float>(map.tile_x(i)) / atlas,
            static_cast<float>(map.tile_y(i)) / atlas};
        packed.cascade_params[i] = {
            cascade.texel_world_size,
            cascade.depth_range > 0.0f ? 1.0f / cascade.depth_range : 0.0f,
            cascade.split_far, 0.0f};
    }
    // Two texels of margin: the soft filter reaches one and a half out.
    packed.bias        = {settings.normal_offset, settings.depth_bias,
                          settings.sprite_offset, 2.0f / tile};
    packed.atlas_texel = {1.0f / atlas, 1.0f / atlas, 0.0f, 0.0f};
    // View depth is minus view-space z: the view matrix' third row, negated.
    const float* view    = cam.view.m;
    packed.view_depth    = {-view[2], -view[6], -view[10], -view[14]};
    packed.cascade_count = set.count;
    packed.soft_filter   = settings.soft_filter ? 1u : 0u;
    return packed;
}

// Fills the sun and sky fields of `composite` from `environment`, seen
// through `cam`. Colours arrive as authored sRGB and are linearized here.
void pack_sun_and_sky(composite_constants&     composite,
                      const light_environment& environment, const camera& cam)
{
    const float sun_scale = std::max(environment.sun_intensity, 0.0f);
    composite.sun_to_light =
        float4::from(-environment.sun_direction.normalized(), 0.0f);
    composite.sun_color =
        float4::from(srgb_to_linear(environment.sun_color) * sun_scale, 0.0f);
    composite.sky_zenith =
        float4::from(srgb_to_linear(environment.sky_zenith), 0.0f);
    composite.sky_horizon =
        float4::from(srgb_to_linear(environment.sky_horizon), 0.0f);
    composite.sky_ground =
        float4::from(srgb_to_linear(environment.sky_ground), 0.0f);

    const float  aspect = cam.viewport_height > 0.0f
                              ? cam.viewport_width / cam.viewport_height
                              : 1.0f;
    const float3 world_up{0.0f, 1.0f, 0.0f};
    float3       forward         = (cam.target - cam.eye).normalized();
    float        tan_half_height = SKY_VIRTUAL_TAN_HALF_HEIGHT;
    float3       up              = world_up;
    if (cam.free_mode) {
        // The real rays, so the sky turns with the camera.
        tan_half_height =
            std::tan(cam.fly_fov_degrees * (3.14159265f / 180.0f) * 0.5f);
        up = forward.cross(world_up).normalized().cross(forward);
    } else {
        // Level, looking the way the camera faces: its downward tilt would
        // put the horizon at the top of the screen.
        forward = float3{forward.x, 0.0f, forward.z}.normalized();
        if (forward.length_squared() == 0.0f)
            forward = {0.0f, 0.0f, -1.0f};
    }
    const float3 right    = forward.cross(up).normalized();
    composite.sky_forward = float4::from(forward, 0.0f);
    composite.sky_right =
        float4::from(right * (tan_half_height * aspect), 0.0f);
    composite.sky_up = float4::from(up * tan_half_height, 0.0f);
}

// Screen pixels one world unit along `axis` covers, measured at the camera's
// target. Exact for the orthographic camera, where it is the same everywhere.
float pixels_per_unit(const camera& cam, const float3& axis)
{
    const float* m         = cam.view_projection.m;
    const auto   to_screen = [&](const float3& p) {
        const float w = m[3] * p.x + m[7] * p.y + m[11] * p.z + m[15];
        return float2{(m[0] * p.x + m[4] * p.y + m[8] * p.z + m[12]) / w *
                          cam.viewport_width * 0.5f,
                      (m[1] * p.x + m[5] * p.y + m[9] * p.z + m[13]) / w *
                          cam.viewport_height * 0.5f};
    };
    const float2 delta = to_screen(cam.target + axis) - to_screen(cam.target);
    return std::sqrt(delta.x * delta.x + delta.y * delta.y);
}

// How much longer an art pixel must be along z than along x to look square on
// screen (see pixel_art_constants::depth_stretch). Only the fixed camera sets
// it: the free camera's slant changes as it flies, and following it would
// make the whole grid crawl, so the last fixed-camera value is kept instead.
void update_pixel_art_stretch(pixel_art_constants& style, const camera& cam)
{
    if (cam.free_mode)
        return;
    const float along_x = pixels_per_unit(cam, {1.0f, 0.0f, 0.0f});
    const float along_z = pixels_per_unit(cam, {0.0f, 0.0f, 1.0f});
    if (along_x > 0.0f && along_z > 0.0f)
        style.depth_stretch = std::clamp(along_x / along_z, 1.0f, 16.0f);
}

// The GPU form of one light_draw. Every type shares gpu_light and reads only
// the fields it needs, so packing is the same for all of them; a type that
// needs more (a spot light's cone, say) adds it to `params` here.
gpu_light make_gpu_light(const light_draw& light)
{
    gpu_light packed{};
    packed.position_range = float4::from(light.position, light.range);
    packed.direction      = float4::from(light.direction, 0.0f);
    packed.color_intensity =
        float4::from(srgb_to_linear(light.color), light.intensity);
    packed.type = static_cast<uint32_t>(light.type);
    return packed;
}

// What one shader stage is compiled from. Its resources are not listed here:
// the pipeline layout is reflected from the compiled SPIR-V, so a shader can
// declare whatever it reads and the binding calls below fill it in.
struct stage_source {
    const char*      file;
    const char*      entry_point;
    gpu_shader_stage stage;
};

using create_pipeline_fn = vk_graphics_pipeline* (*)(vulkan_backend&,
                                                     const target_formats&,
                                                     vk_shader*, vk_shader*);

// Everything needed to build one pipeline from source: its two stages and the
// function that bakes them into pipeline state. Adding a pipeline means one
// more recipe, one create_*_pipeline function, and its members in renderer
// (see docs/recipes.md).
struct pipeline_recipe {
    const char*        name;
    stage_source       vertex;
    stage_source       fragment;
    create_pipeline_fn create;
};

constexpr stage_source vertex_stage(const char* file)
{
    return {file, VERTEX_ENTRY_POINT, gpu_shader_stage::vertex};
}
constexpr stage_source fragment_stage(const char* file,
                                      const char* entry = FRAGMENT_ENTRY_POINT)
{
    return {file, entry, gpu_shader_stage::fragment};
}

// Vertex: the per-frame camera (b0) and the per-draw object constants
// indexed by DrawID. Fragment: the pixel-art style.
constexpr pipeline_recipe MESH_PIPELINE{"mesh", vertex_stage(MESH_SHADER_FILE),
                                        fragment_stage(MESH_SHADER_FILE),
                                        &create_mesh_pipeline};

// Vertex: the camera, the draw's first sprite and the sprite instances.
// Fragment: the sprite sheet.
constexpr pipeline_recipe SPRITE_PIPELINE{
    "sprite", vertex_stage(SPRITE_SHADER_FILE),
    fragment_stage(SPRITE_SHADER_FILE), &create_sprite_pipeline};

// Fragment: the composite constants, the pixel-art style, the shadow
// constants, the particle light volume and the smoke volume; every G-buffer
// target, the shadow
// atlas, the particle light atlases and the smoke's light environment; the
// frame's lights.
constexpr pipeline_recipe COMPOSITE_PIPELINE{
    "composite", vertex_stage(COMPOSITE_SHADER_FILE),
    fragment_stage(COMPOSITE_SHADER_FILE), &create_composite_pipeline};

// Fragment: the post constants and the snap palette; the scene, plus depth,
// normal and material for the world-anchored palette dither.
constexpr pipeline_recipe POST_PIPELINE{"post", vertex_stage(POST_SHADER_FILE),
                                        fragment_stage(POST_SHADER_FILE),
                                        &create_post_pipeline};

// Vertex: the cascade's shadow_pass_constants and the frame's object
// constants.
constexpr pipeline_recipe SHADOW_PIPELINE{
    "shadow", vertex_stage(SHADOW_SHADER_FILE),
    fragment_stage(SHADOW_SHADER_FILE), &create_shadow_pipeline};

// Vertex: the cascade's constants, the draw's first sprite and the sprite
// instances. Fragment: the sprite sheet.
constexpr pipeline_recipe SHADOW_SPRITE_PIPELINE{
    "shadow sprite", vertex_stage(SHADOW_SPRITE_SHADER_FILE),
    fragment_stage(SHADOW_SPRITE_SHADER_FILE), &create_shadow_sprite_pipeline};

// Vertex (shared with the G-buffer pipeline below): the camera, the particle
// draw constants and the light volume; the light-volume atlases and the
// smoke's medium and light environment; render data, effects, draw lists,
// sort keys and lights. Fragment: the draw constants, the particle atlas
// filtered and nearest, and the G-buffer depth.
constexpr pipeline_recipe PARTICLE_PIPELINE{
    "particle", vertex_stage(PARTICLE_SHADER_FILE),
    fragment_stage(PARTICLE_SHADER_FILE), &create_particle_pipeline};

// Fragment: the particle atlas, filtered and nearest.
constexpr pipeline_recipe PARTICLE_GBUFFER_PIPELINE{
    "particle gbuffer", vertex_stage(PARTICLE_SHADER_FILE),
    fragment_stage(PARTICLE_SHADER_FILE, GBUFFER_FRAGMENT_ENTRY_POINT),
    &create_particle_gbuffer_pipeline};

// Vertex: the cascade's constants, the particle draw constants, render data,
// effects and draw lists. Fragment: the particle atlas.
constexpr pipeline_recipe PARTICLE_SHADOW_PIPELINE{
    "particle shadow", vertex_stage(PARTICLE_SHADOW_SHADER_FILE),
    fragment_stage(PARTICLE_SHADOW_SHADER_FILE),
    &create_particle_shadow_pipeline};

// Fragment: the resolve constants, the march target, the depth it marched
// to, and the scene depth.
constexpr pipeline_recipe SMOKE_RESOLVE_PIPELINE{
    "smoke resolve", vertex_stage(SMOKE_RESOLVE_SHADER_FILE),
    fragment_stage(SMOKE_RESOLVE_SHADER_FILE), &create_smoke_resolve_pipeline};

enum class refresh_result { unchanged, rebuilt, failed };

// How a refresh behaves. `force` recompiles even an unchanged file, which is
// what a moved shared header requires; `announce` logs the file that triggered
// the work, which is the point of a reload but only noise during startup, where
// every file is "changed" and the per-file compile log already says as much.
struct refresh_options {
    bool force    = false;
    bool announce = false;
};

// Recompiles one stage when its file changed since it was last compiled, or
// when `force` says a shared header did. An unchanged stage is left alone, so
// editing one .hlsl costs one compile rather than one per stage. The previous
// shader is released only once its replacement exists, so a file that fails to
// compile leaves the pipeline's current stage in place. The shader cache
// (vk_shader_compiler.cpp) makes a forced refresh of an unchanged file cheap:
// it loads the SPIR-V instead of compiling.
refresh_result refresh_stage(vulkan_backend&     backend,
                             const stage_source& source, gpu_shader& shader,
                             int64_t& stamp, refresh_options options)
{
    const int64_t current = get_shader_write_time(source.file);
    const bool    changed = current != stamp;

    if (options.announce) {
        if (changed)
            SDL_Log("Shader reload: %s changed", source.file);
        else if (!shader)
            SDL_Log("Shader reload: retrying %s, which has never compiled",
                    source.file);
    }

    // Stamped before the attempt, not after: a shader that fails to compile
    // should not be retried on every keypress until it is edited again. A stage
    // that has never compiled is the exception - there is no working shader to
    // fall back on, so every reload retries it until it builds.
    stamp = current;

    if (shader && !changed && !options.force)
        return refresh_result::unchanged;

    vk_shader* compiled =
        backend.compile_shader(source.file, source.entry_point, source.stage);
    if (!compiled)
        return refresh_result::failed;

    shader = gpu_shader(backend.device(), compiled);
    return refresh_result::rebuilt;
}

// Refreshes both stages of a pipeline and rebuilds it if either was recompiled.
// The pipeline is only replaced once its successor exists: both stages are
// baked in at creation, so a single changed shader still means a new
// pipeline, but a failed compile costs nothing but the log line.
//
// `targets` are the formats geometry and shadow pipelines render into; they
// are part of the pipeline.
refresh_result refresh_pipeline(vulkan_backend&        backend,
                                const target_formats&  targets,
                                const pipeline_recipe& recipe,
                                pipeline_shaders&      shaders,
                                gpu_graphics_pipeline& pipeline,
                                refresh_options        options)
{
    const refresh_result vertex = refresh_stage(
        backend, recipe.vertex, shaders.vertex, shaders.vertex_stamp, options);
    const refresh_result fragment =
        refresh_stage(backend, recipe.fragment, shaders.fragment,
                      shaders.fragment_stamp, options);

    if (vertex == refresh_result::failed ||
        fragment == refresh_result::failed) {
        SDL_Log("Shader reload failed for %s; keeping the previous pipeline",
                recipe.name);
        return refresh_result::failed;
    }
    if (vertex == refresh_result::unchanged &&
        fragment == refresh_result::unchanged && pipeline)
        return refresh_result::unchanged;

    vk_graphics_pipeline* rebuilt = recipe.create(
        backend, targets, shaders.vertex.get(), shaders.fragment.get());
    if (!rebuilt) {
        SDL_Log("Failed to create %s pipeline", recipe.name);
        return refresh_result::failed;
    }

    // Assigning releases the old pipeline. Safe while a previous frame is
    // still in flight: the backend defers the destruction until the GPU has
    // finished with it.
    pipeline = gpu_graphics_pipeline(backend.device(), rebuilt);
    return refresh_result::rebuilt;
}

// The static draw-id buffer: 0..count-1, one uint per possible draw.
gpu_buffer create_draw_id_buffer(vulkan_backend& backend, uint32_t count)
{
    const uint32_t bytes = static_cast<uint32_t>(count * sizeof(uint32_t));

    gpu_buffer_desc info{};
    info.usage = GPU_BUFFERUSAGE_VERTEX;
    info.size  = bytes;
    gpu_buffer buffer(backend.device(), backend.create_buffer(info));
    if (!buffer)
        return buffer;

    std::vector<uint32_t> draw_ids(count);
    for (uint32_t i = 0; i < count; ++i)
        draw_ids[i] = i;
    upload_to_gpu_buffer(backend.device(), buffer.get(), draw_ids.data(),
                         bytes);
    return buffer;
}

}  // namespace

renderer::renderer(gbuffer&& targets, shadow_map&& shadows, frame_state&& frame,
                   particle_system&& particles, smoke_system&& smoke)
    : m_gbuffer(std::move(targets)),
      m_shadow_map(std::move(shadows)),
      m_frame(std::move(frame)),
      m_particles(std::move(particles)),
      m_smoke(std::move(smoke))
{}

template <typename F>
void renderer::for_each_pipeline(F&& f)
{
    f(MESH_PIPELINE, m_mesh_shaders, m_mesh_pipeline);
    f(SPRITE_PIPELINE, m_sprite_shaders, m_sprite_pipeline);
    f(COMPOSITE_PIPELINE, m_composite_shaders, m_composite_pipeline);
    f(POST_PIPELINE, m_post_shaders, m_post_pipeline);
    f(SHADOW_PIPELINE, m_shadow_shaders, m_shadow_pipeline);
    f(SHADOW_SPRITE_PIPELINE, m_shadow_sprite_shaders,
      m_shadow_sprite_pipeline);
    f(PARTICLE_PIPELINE, m_particle_shaders, m_particle_pipeline);
    f(PARTICLE_GBUFFER_PIPELINE, m_particle_gbuffer_shaders,
      m_particle_gbuffer_pipeline);
    f(PARTICLE_SHADOW_PIPELINE, m_particle_shadow_shaders,
      m_particle_shadow_pipeline);
    f(SMOKE_RESOLVE_PIPELINE, m_smoke_resolve_shaders,
      m_smoke_resolve_pipeline);
}

std::optional<renderer> renderer::create(vulkan_backend&     backend,
                                         const frame_config& config)
{
    // First: the geometry pipelines are built against the depth format the
    // G-buffer picks.
    int window_width = 0, window_height = 0;
    backend.get_window_size_in_pixels(&window_width, &window_height);
    std::optional<gbuffer> targets =
        gbuffer::create(backend, static_cast<uint32_t>(window_width),
                        static_cast<uint32_t>(window_height));
    if (!targets)
        return std::nullopt;

    // The shadow pipelines are built against the depth format the atlas
    // picks; the resolution can change later, the format cannot.
    const shadow_settings     default_shadows{};
    std::optional<shadow_map> shadows =
        shadow_map::create(backend, default_shadows.resolution);
    if (!shadows)
        return std::nullopt;

    // Capacities come from `config` rather than constants baked in here, so
    // the caller decides how much the scene may draw.
    std::optional<frame_state> frame = frame_state::create(backend, config);
    if (!frame)
        return std::nullopt;

    std::optional<particle_system> particles =
        particle_system::create(backend, config);
    if (!particles)
        return std::nullopt;

    std::optional<smoke_system> smoke =
        smoke_system::create(backend, config, static_cast<float>(window_width));
    if (!smoke)
        return std::nullopt;

    // The post pass encodes to sRGB itself, which is only right on a plain
    // UNORM swapchain - the backend picks one (and warns when it cannot).
    renderer r(std::move(*targets), std::move(*shadows), std::move(*frame),
               std::move(*particles), std::move(*smoke));
    r.m_shared_header_stamp = get_shared_header_write_time();

    // Everything in the scene draws through these, boxes included, so unlike a
    // later reload a failed compile here has nothing to fall back on.
    const target_formats formats{r.m_gbuffer.depth_format(),
                                 r.m_shadow_map.format()};
    bool                 built = true;
    r.for_each_pipeline([&](const pipeline_recipe& recipe,
                            pipeline_shaders&      shaders,
                            gpu_graphics_pipeline& pipeline) {
        built =
            built && refresh_pipeline(backend, formats, recipe, shaders,
                                      pipeline, {}) != refresh_result::failed;
    });
    if (!built)
        return std::nullopt;

    r.m_sprite_sampler  = create_point_sampler(backend);
    r.m_gbuffer_sampler = create_point_sampler(backend);
    if (!r.m_sprite_sampler || !r.m_gbuffer_sampler) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                     "renderer: failed to create samplers");
        return std::nullopt;
    }

    r.m_draw_id_buffer = create_draw_id_buffer(backend, r.m_frame.max_draws());
    if (!r.m_draw_id_buffer) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                     "renderer: failed to create draw-id buffer");
        return std::nullopt;
    }
    r.m_sprite_runs.reserve(r.m_frame.max_sprites());
    r.m_shadow_casters.reserve(r.m_frame.max_draws());

    return r;
}

bool renderer::reload_shaders(vulkan_backend& backend)
{
    // A changed shared header invalidates every stage, since any shader may
    // #include it, so it is checked up front and forces a full recompile.
    const int64_t headers         = get_shared_header_write_time();
    const bool    headers_changed = headers != m_shared_header_stamp;
    if (headers_changed) {
        m_shared_header_stamp = headers;
        SDL_Log("Shader reload: shared headers changed");
    }

    const refresh_options options{headers_changed, /*announce=*/true};
    const target_formats  formats{m_gbuffer.depth_format(),
                                  m_shadow_map.format()};
    bool                  any_rebuilt   = false;
    bool                  all_unchanged = true;
    for_each_pipeline([&](const pipeline_recipe& recipe,
                          pipeline_shaders&      shaders,
                          gpu_graphics_pipeline& pipeline) {
        const refresh_result result = refresh_pipeline(
            backend, formats, recipe, shaders, pipeline, options);
        if (result == refresh_result::rebuilt) {
            SDL_Log("Reloaded %s pipeline", recipe.name);
            any_rebuilt = true;
        }
        if (result != refresh_result::unchanged)
            all_unchanged = false;
    });

    if (m_particles.reload_shaders(backend, headers_changed)) {
        SDL_Log("Reloaded particle kernels");
        any_rebuilt   = true;
        all_unchanged = false;
    }
    if (m_smoke.reload_shaders(backend, headers_changed)) {
        SDL_Log("Reloaded smoke kernels");
        any_rebuilt   = true;
        all_unchanged = false;
    }

    if (all_unchanged)
        SDL_Log("Shader reload: no shader files changed");
    return any_rebuilt;
}

void renderer::begin_frame(vulkan_backend& backend, imgui_overlay& overlay,
                           const camera_focus&       focus,
                           const input::app_actions& actions,
                           float                     delta_seconds)
{
    overlay.new_frame();

    // The window's size rather than the swapchain's, which is only known once
    // draw() acquires it; the two match outside the frame a resize lands in.
    int window_width = 0, window_height = 0;
    backend.get_window_size_in_pixels(&window_width, &window_height);
    camera_update(m_camera, focus, actions, delta_seconds,
                  static_cast<float>(window_width),
                  static_cast<float>(window_height));
}

void renderer::draw_post(vulkan_backend& backend, vk_render_pass* pass) const
{
    backend.bind_graphics_pipeline(pass, m_post_pipeline.get());

    // Slot order matches the LUMI_* slots declared in post/post.hlsl.
    vk_sampler* const                 sampler    = m_gbuffer_sampler.get();
    const gpu_texture_sampler_binding bindings[] = {
        {m_gbuffer.scene(), sampler},
        {m_gbuffer.depth(), sampler},
        {m_gbuffer.normal(), sampler},
        {m_gbuffer.material(), sampler},
    };
    backend.bind_fragment_samplers(pass, 0, bindings, SDL_arraysize(bindings));
    backend.draw_primitives(pass, FULLSCREEN_TRIANGLE_VERTEX_COUNT, 1, 0, 0);
}

uint32_t renderer::pack_palette(const assets& asset_store)
{
    if (!m_tonemap.palette_snap)
        return 0;
    const palette_data* palette = asset_store.get_palette(m_tonemap.palette);
    if (!palette)
        return 0;

    // Converted only when the selection changes: OKLab needs cube roots, and
    // the palette is the same every frame.
    if (m_tonemap.palette != m_packed_palette) {
        for (uint32_t i = 0; i < palette->count(); ++i) {
            const float3 srgb           = palette->color(i);
            m_palette_constants.srgb[i] = float4::from(srgb, 1.0f);
            m_palette_constants.oklab[i] =
                float4::from(linear_to_oklab(srgb_to_linear(srgb)), 0.0f);
        }
        m_packed_palette = m_tonemap.palette;
    }
    return palette->count();
}

void renderer::draw_composite(vulkan_backend& backend,
                              vk_render_pass* pass) const
{
    backend.bind_graphics_pipeline(pass, m_composite_pipeline.get());

    // Slot order matches the LUMI_* slots in lighting/composite.hlsl. The atlas
    // is bound even when no cascade was drawn this frame: the shader declares
    // it, and a cascade count of 0 keeps it from being read.
    vk_sampler* const                 sampler = m_gbuffer_sampler.get();
    const gpu_texture_sampler_binding gbuffer_bindings[] = {
        {m_gbuffer.albedo(), sampler},
        {m_gbuffer.emissive(), sampler},
        {m_gbuffer.material(), sampler},
        {m_gbuffer.normal(), sampler},
        {m_gbuffer.depth(), sampler},
        {m_shadow_map.atlas(), m_shadow_map.sampler()},
        {m_particles.light_texture(0), m_particles.linear_sampler()},
        {m_particles.light_texture(1), m_particles.linear_sampler()},
        {m_particles.light_texture(2), m_particles.linear_sampler()},
        {m_smoke.light_env_texture(), m_smoke.linear_sampler()},
    };
    backend.bind_fragment_samplers(pass, 0, gbuffer_bindings,
                                   SDL_arraysize(gbuffer_bindings));

    // Bound even with no lights this frame: the shader declares the buffer,
    // and light_count keeps it from reading any of it.
    vk_buffer* const light_buffers[] = {m_frame.light_buffer()};
    backend.bind_fragment_storage_buffers(pass, 0, light_buffers, 1);

    backend.draw_primitives(pass, FULLSCREEN_TRIANGLE_VERTEX_COUNT, 1, 0, 0);
}

particle_draw_constants renderer::particle_constants(
    const composite_constants& composite, uint32_t light_count, bool sorted,
    uint32_t list_offset) const
{
    particle_draw_constants constants{};
    constants.ambient_sky    = composite.ambient_sky;
    constants.ambient_ground = composite.ambient_ground;
    constants.sun_to_light   = composite.sun_to_light;
    constants.sun_color      = composite.sun_color;
    constants.pixel_cell = {m_pixel_art.pixel_size, m_pixel_art.pixel_size,
                            m_pixel_art.pixel_size * m_pixel_art.depth_stretch,
                            m_pixel_art.pixel_size};
    constants.depth_params = {m_camera.near_plane, m_camera.far_plane,
                              m_camera.free_mode ? 0.0f : 1.0f, 0.0f};
    constants.list         = {
        sorted ? 1u : 0u, light_count, list_offset,
        m_gbuffer_view == GBUFFER_VIEW_PARTICLE_OVERDRAW ? 1u : 0u};
    return constants;
}

smoke_volume_constants renderer::smoke_volume() const
{
    smoke_volume_constants constants{};
    constants.origin     = m_smoke.volume_origin();
    constants.inv_extent = m_smoke.volume_inv_extent();
    constants.medium     = {
        m_smoke.extinction(),
        std::clamp(m_smoke_settings.scene_occlusion, 0.0f, 1.0f), 0.0f, 0.0f};
    // Towards the camera: one direction for the orthographic game camera,
    // the eye for the perspective free camera.
    constants.view = float4::from((m_camera.eye - m_camera.target).normalized(),
                                  m_camera.free_mode ? 1.0f : 0.0f);
    return constants;
}

void renderer::bind_particle_vertex_inputs(vulkan_backend& backend,
                                           vk_render_pass* pass) const
{
    vk_sampler* const                 linear   = m_particles.linear_sampler();
    const gpu_texture_sampler_binding volume[] = {
        {m_particles.light_texture(0), linear},
        {m_particles.light_texture(1), linear},
        {m_particles.light_texture(2), linear},
        {m_smoke.medium_texture(), m_smoke.linear_sampler()},
        {m_smoke.light_env_texture(), m_smoke.linear_sampler()},
    };
    backend.bind_vertex_samplers(pass, 0, volume, SDL_arraysize(volume));

    // Slot order matches particles/draw.hlsl's vertex storage buffers.
    vk_buffer* const buffers[] = {
        m_particles.render_buffer(), m_particles.effect_buffer(),
        m_particles.draw_lists(), m_particles.sort_keys(),
        m_frame.light_buffer()};
    backend.bind_vertex_storage_buffers(pass, 0, buffers,
                                        SDL_arraysize(buffers));
}

void renderer::draw_solid_particles(
    vulkan_backend& backend, vk_command_buffer* cmd_buf, vk_render_pass* pass,
    const particle_draw_constants& constants) const
{
    backend.bind_graphics_pipeline(pass, m_particle_gbuffer_pipeline.get());
    bind_particle_vertex_inputs(backend, pass);
    const gpu_texture_sampler_binding atlas[] = {
        {m_particles.atlas(), m_particles.linear_sampler()},
        {m_particles.atlas(), m_particles.point_sampler()},
    };
    backend.bind_fragment_samplers(pass, 0, atlas, SDL_arraysize(atlas));

    const particle_light_constants& volume = m_particles.light_constants();
    const smoke_volume_constants    smoke  = smoke_volume();
    backend.push_vertex_uniform_data(cmd_buf, 1, &constants, sizeof(constants));
    backend.push_vertex_uniform_data(cmd_buf, 2, &volume, sizeof(volume));
    backend.push_vertex_uniform_data(cmd_buf, 3, &smoke, sizeof(smoke));
    backend.draw_primitives_indirect(
        pass, m_particles.args(), PARTICLE_ARGS_DRAW_SOLID * PARTICLE_ARG_BYTES,
        1);
}

void renderer::draw_particles(vulkan_backend&            backend,
                              vk_command_buffer*         cmd_buf,
                              const composite_constants& composite,
                              uint32_t                   light_count) const
{
    // The G-buffer views show one target as it is; particles would only
    // get in the way, except in the views about them.
    if (!m_particles.active() ||
        (m_gbuffer_view != GBUFFER_VIEW_FINAL &&
         m_gbuffer_view != GBUFFER_VIEW_PARTICLE_OVERDRAW))
        return;

    gpu_color_target scene_target{};
    scene_target.texture  = m_gbuffer.scene();
    scene_target.load_op  = gpu_load_op::load;
    scene_target.store_op = gpu_store_op::store;
    vk_render_pass* pass =
        backend.begin_render_pass(cmd_buf, &scene_target, 1, nullptr);

    backend.bind_graphics_pipeline(pass, m_particle_pipeline.get());
    bind_particle_vertex_inputs(backend, pass);
    const gpu_texture_sampler_binding fragment[] = {
        {m_particles.atlas(), m_particles.linear_sampler()},
        {m_particles.atlas(), m_particles.point_sampler()},
        {m_gbuffer.depth(), m_gbuffer_sampler.get()},
    };
    backend.bind_fragment_samplers(pass, 0, fragment, SDL_arraysize(fragment));
    const particle_light_constants& volume = m_particles.light_constants();
    const smoke_volume_constants    smoke  = smoke_volume();
    backend.push_vertex_uniform_data(cmd_buf, 2, &volume, sizeof(volume));
    backend.push_vertex_uniform_data(cmd_buf, 3, &smoke, sizeof(smoke));

    // Alpha first, back to front over the scene, then the additive glow on
    // top of everything.
    const auto draw_list = [&](bool sorted, uint32_t args) {
        const particle_draw_constants constants =
            particle_constants(composite, light_count, sorted, 0);
        backend.push_vertex_uniform_data(cmd_buf, 1, &constants,
                                         sizeof(constants));
        backend.push_fragment_uniform_data(cmd_buf, 0, &constants,
                                           sizeof(constants));
        backend.draw_primitives_indirect(pass, m_particles.args(),
                                         args * PARTICLE_ARG_BYTES, 1);
    };
    draw_list(true, PARTICLE_ARGS_DRAW_ALPHA);
    draw_list(false, PARTICLE_ARGS_DRAW_ADDITIVE);

    backend.end_render_pass(pass);
}

void renderer::draw_smoke(vulkan_backend&    backend,
                          vk_command_buffer* cmd_buf) const
{
    // Over the final image and in the smoke's own views; the other views
    // show one target as it is.
    const bool smoke_view = m_gbuffer_view >= GBUFFER_VIEW_SMOKE_DENSITY &&
                            m_gbuffer_view <= GBUFFER_VIEW_SMOKE_VELOCITY;
    if (!m_smoke.active() || m_smoke.march_width() == 0 ||
        (m_gbuffer_view != GBUFFER_VIEW_FINAL && !smoke_view))
        return;

    const float march_w = static_cast<float>(m_smoke.march_width());
    const float march_h = static_cast<float>(m_smoke.march_height());
    const float full_w  = std::max(m_camera.viewport_width, 1.0f);
    const float full_h  = std::max(m_camera.viewport_height, 1.0f);
    const bool  pixel   = m_smoke_settings.pixel_look;
    const smoke_resolve_constants constants{
        {march_w, march_h, 1.0f / march_w, 1.0f / march_h},
        {full_w, full_h, 1.0f / full_w, 1.0f / full_h},
        {static_cast<float>(m_gbuffer_view), pixel ? 1.0f : 0.0f,
         pixel ? m_pixel_art.light_bands : 0.0f, m_pixel_art.dither}};
    backend.push_fragment_uniform_data(cmd_buf, 0, &constants,
                                       sizeof(constants));

    gpu_color_target scene_target{};
    scene_target.texture  = m_gbuffer.scene();
    scene_target.load_op  = gpu_load_op::load;
    scene_target.store_op = gpu_store_op::store;
    vk_render_pass* pass =
        backend.begin_render_pass(cmd_buf, &scene_target, 1, nullptr);
    backend.bind_graphics_pipeline(pass, m_smoke_resolve_pipeline.get());
    vk_sampler* const                 point      = m_smoke.point_sampler();
    const gpu_texture_sampler_binding bindings[] = {
        {m_smoke.march_texture(), point},
        {m_smoke.march_depth_texture(), point},
        {m_gbuffer.depth(), m_gbuffer_sampler.get()},
    };
    backend.bind_fragment_samplers(pass, 0, bindings, SDL_arraysize(bindings));
    backend.draw_primitives(pass, FULLSCREEN_TRIANGLE_VERTEX_COUNT, 1, 0, 0);
    backend.end_render_pass(pass);
}

void renderer::build_shadow_draws(const light_environment& environment,
                                  const bounds3& scene, bool scene_empty,
                                  shadow_draw_list& shadow_draws)
{
    m_shadow_stats = {};
    if (scene_empty || !environment.sun_casts_shadow ||
        environment.sun_intensity <= 0.0f ||
        m_shadow_settings.cascade_count == 0)
        return;

    shadow_fit_input fit;
    fit.view                      = m_camera.view;
    fit.view_projection           = m_camera.view_projection;
    fit.near_plane                = m_camera.near_plane;
    fit.far_plane                 = m_camera.far_plane;
    fit.light_direction           = environment.sun_direction;
    fit.scene                     = scene;
    fit.cascade_count             = m_shadow_settings.cascade_count;
    fit.resolution                = m_shadow_map.tile_size();
    fit.split_lambda              = m_shadow_settings.split_lambda;
    fit.max_distance              = m_shadow_settings.max_distance;
    m_shadow_stats.cascades       = fit_shadow_cascades(fit);
    const shadow_cascade_set& set = m_shadow_stats.cascades;

    // Culled per cascade by footprint, so each cascade redraws only the
    // casters whose shadow can land in it - not the whole level every time.
    for (shadow_caster& caster : m_shadow_casters)
        caster.footprint = light_space_footprint(set.light_view, caster.bounds);
    for (uint32_t c = 0; c < set.count; ++c) {
        shadow_draws.first[c] = shadow_draws.count;
        for (const shadow_caster& caster : m_shadow_casters)
            if (footprint_overlaps(set.cascades[c], caster.footprint))
                shadow_draw_list_push(shadow_draws, caster.command);
        shadow_draws.size[c]    = shadow_draws.count - shadow_draws.first[c];
        m_shadow_stats.draws[c] = shadow_draws.size[c];
    }
}

void renderer::draw_shadows(vulkan_backend& backend, vk_command_buffer* cmd_buf,
                            const render_resources&  resources,
                            const shadow_draw_list&  shadow_draws,
                            const light_environment& environment) const
{
    const shadow_cascade_set& set = m_shadow_stats.cascades;
    if (set.count == 0)
        return;

    // One pass for every cascade: one clear of the whole atlas, then each
    // cascade's draws confined to its tile by viewport and scissor.
    const gpu_zone   zone(backend, cmd_buf, "Shadows");
    gpu_depth_target atlas{};
    atlas.texture     = m_shadow_map.atlas();
    atlas.clear_depth = 1.0f;
    atlas.load_op     = gpu_load_op::clear;
    atlas.store_op    = gpu_store_op::store;
    vk_render_pass* pass =
        backend.begin_render_pass(cmd_buf, nullptr, 0, &atlas);

    const uint32_t tile          = m_shadow_map.tile_size();
    const auto     enter_cascade = [&](uint32_t c) {
        const uint32_t x = m_shadow_map.tile_x(c);
        const uint32_t y = m_shadow_map.tile_y(c);
        backend.set_viewport(pass, static_cast<float>(x), static_cast<float>(y),
                             static_cast<float>(tile),
                             static_cast<float>(tile));
        backend.set_scissor(pass, static_cast<int>(x), static_cast<int>(y),
                            static_cast<int>(tile), static_cast<int>(tile));
        const shadow_pass_constants constants{
            set.cascades[c].view_projection,
            float4::from(environment.sun_direction, 0.0f)};
        backend.push_vertex_uniform_data(cmd_buf, 0, &constants,
                                         sizeof(constants));
    };

    // Meshes and boxes first, then sprites: two pipeline binds in all, with
    // each cascade's tile and matrix switched in between.
    if (shadow_draws.count > 0) {
        const gpu_zone mesh_zone(backend, cmd_buf, "Shadow meshes");
        backend.bind_graphics_pipeline(pass, m_shadow_pipeline.get());

        gpu_buffer_binding vertex_bindings[2]{};
        vertex_bindings[0].buffer = resources.vertex_arena();
        vertex_bindings[1].buffer = m_draw_id_buffer.get();
        backend.bind_vertex_buffers(pass, 0, vertex_bindings, 2);

        gpu_buffer_binding index_binding{};
        index_binding.buffer = resources.index_arena();
        backend.bind_index_buffer(pass, index_binding);

        vk_buffer* const object_buffers[] = {m_frame.object_buffer()};
        backend.bind_vertex_storage_buffers(pass, 0, object_buffers, 1);

        for (uint32_t c = 0; c < set.count; ++c) {
            if (shadow_draws.size[c] == 0)
                continue;
            enter_cascade(c);
            backend.draw_indexed_primitives_indirect(
                pass, m_frame.shadow_indirect_buffer(),
                static_cast<uint32_t>(shadow_draws.first[c] *
                                      sizeof(gpu_indexed_indirect_command)),
                shadow_draws.size[c]);
        }
    }

    if (!m_sprite_runs.empty()) {
        const gpu_zone sprite_zone(backend, cmd_buf, "Shadow sprites");
        backend.bind_graphics_pipeline(pass, m_shadow_sprite_pipeline.get());

        vk_buffer* const sprite_buffers[] = {m_frame.sprite_buffer()};
        backend.bind_vertex_storage_buffers(pass, 0, sprite_buffers, 1);

        for (uint32_t c = 0; c < set.count; ++c) {
            enter_cascade(c);
            for (const sprite_run& run : m_sprite_runs) {
                gpu_texture_sampler_binding sampler_binding{};
                sampler_binding.texture = run.texture;
                sampler_binding.sampler = m_sprite_sampler.get();
                backend.bind_fragment_samplers(pass, 0, &sampler_binding, 1);

                const sprite_batch_constants batch{run.first, 0, 0, 0};
                backend.push_vertex_uniform_data(cmd_buf, 1, &batch,
                                                 sizeof(batch));
                backend.draw_primitives(pass, SPRITE_QUAD_VERTEX_COUNT,
                                        run.count, 0, 0);
            }
        }
    }

    // Particles that cast shadows: the whole shadow list into every
    // cascade; the viewport and scissor keep each to its tile.
    if (m_particles.active()) {
        const gpu_zone particle_zone(backend, cmd_buf, "Shadow particles");
        backend.bind_graphics_pipeline(pass, m_particle_shadow_pipeline.get());
        vk_buffer* const buffers[] = {m_particles.render_buffer(),
                                      m_particles.effect_buffer(),
                                      m_particles.draw_lists()};
        backend.bind_vertex_storage_buffers(pass, 0, buffers,
                                            SDL_arraysize(buffers));
        const gpu_texture_sampler_binding atlas{m_particles.atlas(),
                                                m_particles.linear_sampler()};
        backend.bind_fragment_samplers(pass, 0, &atlas, 1);

        particle_draw_constants constants{};
        constants.list = {0u, 0u, 2 * m_particles.pool_size(), 0u};
        for (uint32_t c = 0; c < set.count; ++c) {
            enter_cascade(c);
            backend.push_vertex_uniform_data(cmd_buf, 1, &constants,
                                             sizeof(constants));
            backend.draw_primitives_indirect(
                pass, m_particles.args(),
                PARTICLE_ARGS_DRAW_SHADOW * PARTICLE_ARG_BYTES, 1);
        }
    }

    backend.end_render_pass(pass);
}

bool renderer::draw(vulkan_backend& backend, imgui_overlay& overlay,
                    render_resources& resources, assets& asset_store,
                    const render_list& list, profiler& prof,
                    const std::string* screenshot_path)
{
    vk_command_buffer* cmd_buf = nullptr;
    {
        // Waits for the GPU to finish the frame that last used this slot:
        // how long the CPU sits idle because the GPU is behind.
        const profiler_scope wait(prof, "Wait for GPU");
        cmd_buf = backend.acquire_command_buffer();
    }
    if (!cmd_buf) {
        overlay.prepare();
        return screenshot_path == nullptr;
    }

    vk_texture* swapchain_texture = nullptr;
    uint32_t    window_width = 0, window_height = 0;
    bool        acquired = false;
    {
        const profiler_scope acquire(prof, "Acquire swapchain");
        acquired = backend.wait_and_acquire_swapchain_texture(
            cmd_buf, &swapchain_texture, &window_width, &window_height);
    }
    // Without a swapchain image (a hidden run, or a swapchain being rebuilt)
    // the frame still renders, into the offscreen targets, so the GPU
    // particles and smoke keep advancing and a screenshot can be taken; it
    // just is not shown. A minimized window has no size to render at.
    if (!acquired || window_width == 0 || window_height == 0 ||
        !m_gbuffer.resize(backend, window_width, window_height)) {
        overlay.prepare();
        backend.cancel_command_buffer(cmd_buf);
        return screenshot_path == nullptr;
    }

    const profiler_scope record(prof, "Record frame");
    // Closed by hand before the submit: a zone must end inside its command
    // buffer.
    std::optional<gpu_zone> frame_zone;
    frame_zone.emplace(backend, cmd_buf, "Frame");
    // A resolution the device cannot allocate falls back to the one in use.
    if (!m_shadow_map.resize(backend, m_shadow_settings.resolution))
        m_shadow_settings.resolution = m_shadow_map.tile_size();

    // Every draw is written straight into the mapped upload arena: meshes get
    // one draw per primitive, boxes one draw of the unit cube. Whenever a mesh
    // cannot be drawn - a failed upload, or not enough room left for all of its
    // primitives - it is drawn as a box in its fallback colour instead, so the
    // entity stays visible. Only when even that does not fit is a draw dropped.
    // Every mesh and box draw is also recorded as a shadow caster.
    sprite_list      sprites;
    light_list       lights;
    shadow_draw_list shadow_draws;
    draw_list draws = m_frame.begin(backend, sprites, lights, shadow_draws);
    const gpu_mesh& unit_box = resources.unit_box();
    m_shadow_casters.clear();

    uint32_t dropped_draws     = 0;
    bool     meshes_overflowed = false;

    for (const box_draw& box : list.boxes)
        if (!push_box_draw(draws, m_shadow_casters, unit_box, box.min, box.size,
                           box.color, box.material))
            ++dropped_draws;

    for (const mesh_draw& draw : list.meshes) {
        const gpu_mesh* mesh = draw.mesh.valid() ? resources.get_or_upload_mesh(
                                                       asset_store, draw.mesh)
                                                 : nullptr;

        if (mesh) {
            if (push_mesh_draws(draws, m_shadow_casters, *mesh, draw.min,
                                draw.size))
                continue;
            meshes_overflowed = true;
        }

        if (!push_box_draw(draws, m_shadow_casters, unit_box, draw.min,
                           draw.size, draw.fallback_color))
            ++dropped_draws;
    }

    // Sprites are batched into one instanced draw per run of consecutive
    // sprites sharing a texture. Runs are not merged across the list: an
    // extraction pass that interleaves textures gets one draw per switch,
    // which is correct, just less batched. A sprite that cannot be drawn
    // falls back to a box, like a mesh does.
    uint32_t dropped_sprites = 0;
    m_sprite_runs.clear();
    for (const sprite_draw& draw : list.sprites) {
        vk_texture* texture =
            draw.texture.valid()
                ? resources.get_or_upload_texture(asset_store, draw.texture)
                : nullptr;

        if (texture && sprite_list_push(sprites, make_sprite_instance(draw))) {
            if (!m_sprite_runs.empty() &&
                m_sprite_runs.back().texture == texture)
                ++m_sprite_runs.back().count;
            else
                m_sprite_runs.push_back({texture, sprites.count - 1, 1});
            continue;
        }
        if (texture)
            ++dropped_sprites;

        if (!push_box_draw(draws, m_shadow_casters, unit_box, draw.min,
                           draw.size, draw.fallback_color))
            ++dropped_draws;
    }

    if (dropped_sprites > 0)
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                     "renderer: more sprites than the frame holds "
                     "(%u); drew %u as boxes",
                     m_frame.max_sprites(), dropped_sprites);
    if (meshes_overflowed)
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                     "renderer: mesh primitives exceed the frame's "
                     "draw capacity (%u); drew the meshes that did not fit as "
                     "boxes",
                     m_frame.max_draws());
    if (dropped_draws > 0)
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                     "renderer: more draws than the frame holds "
                     "(%u); dropped %u",
                     m_frame.max_draws(), dropped_draws);

    uint32_t dropped_lights = 0;
    for (const light_draw& light : list.lights)
        if (!light_list_push(lights, make_gpu_light(light)))
            ++dropped_lights;
    if (dropped_lights > 0)
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                     "renderer: more lights than the frame holds "
                     "(%u); dropped %u",
                     m_frame.max_lights(), dropped_lights);

    // Everything that casts or receives the sun's shadow, which is what the
    // cascades are fitted around.
    bounds3 scene{};
    bool    scene_empty = true;
    for (const shadow_caster& caster : m_shadow_casters)
        include_bounds(scene, scene_empty, caster.bounds);
    for (const sprite_draw& draw : list.sprites)
        include_bounds(scene, scene_empty, sprite_bounds(draw));
    build_shadow_draws(list.environment, scene, scene_empty, shadow_draws);

    m_frame.upload(draws, sprites, lights, shadow_draws);

    // The particles' CPU half: their spawns and fields, and last frame's
    // camera and G-buffer for collision. That G-buffer only matches last
    // frame's camera if it was not just recreated at a new size.
    particle_view particles;
    particles.view_projection = m_camera.view_projection;
    const float* view_matrix  = m_camera.view.m;
    particles.view_depth = {-view_matrix[2], -view_matrix[6], -view_matrix[10],
                            -view_matrix[14]};
    particles.previous_view_projection = m_previous_view_projection;
    particles.previous_inverse_view_projection =
        m_previous_view_projection.inverse();
    particles.previous_view_depth = m_previous_view_depth;
    particles.previous_valid =
        m_previous_width == window_width && m_previous_height == window_height;
    particles.depth         = m_gbuffer.depth();
    particles.normal        = m_gbuffer.normal();
    particles.material      = m_gbuffer.material();
    particles.point_sampler = m_gbuffer_sampler.get();
    particles.width         = window_width;
    particles.height        = window_height;

    // The smoke's domain follows the game camera - even while the free
    // camera flies - and is placed first, since the particles splat into it.
    // The particle light volume centres on the same point: the free camera's
    // target sits one unit in front of its eye, so following it would slide
    // the volume (only a few cells deep) off the emitters as the camera
    // moves, and the smoke they light would go dark at some distance.
    const light_environment& env = list.environment;
    smoke_view               smoke;
    smoke.focus     = game_camera_target(m_camera, list.focus,
                                         static_cast<float>(window_width));
    particles.focus = smoke.focus;
    m_smoke.fit_view(backend, m_smoke_settings,
                     static_cast<float>(window_width));
    particles.smoke = m_smoke.place(m_smoke_settings, smoke.focus);
    {
        const profiler_scope zone(prof, "Prepare particles");
        m_particles.prepare(backend, asset_store, list, m_particle_settings,
                            particles);
    }

    smoke.inverse_view_projection = m_camera.view_projection.inverse();
    smoke.width                   = window_width;
    smoke.height                  = window_height;
    smoke.pixel_size              = m_pixel_art.pixel_size;
    smoke.view                    = m_gbuffer_view;
    smoke.sun_to_light            = -env.sun_direction.normalized();
    smoke.sun_color =
        srgb_to_linear(env.sun_color) * std::max(env.sun_intensity, 0.0f);
    smoke.ambient_sky    = srgb_to_linear(env.ambient_sky);
    smoke.ambient_ground = srgb_to_linear(env.ambient_ground);
    {
        const profiler_scope zone(prof, "Prepare smoke");
        m_smoke.prepare(backend, list, m_smoke_settings,
                        m_particles.smoke_seconds_left(), smoke);
    }

    {
        const gpu_zone upload_zone(backend, cmd_buf, "Upload");
        vk_copy_pass*  copy_pass = backend.begin_copy_pass(cmd_buf);
        m_frame.flush(backend, copy_pass);
        m_particles.upload(backend, copy_pass);
        m_smoke.upload(backend, copy_pass);
        backend.end_copy_pass(copy_pass);
    }

    // Ends ImGui's frame: all of this frame's UI has been built by now.
    overlay.prepare();

    // ---- Particles: emit, simulate, light, sort - all on the GPU. ---------
    // Before the shadow and geometry passes, which draw particle shadows and
    // solid particles; collision reads last frame's G-buffer, which the
    // geometry pass is about to overwrite.
    // The smoke's fields are cleared first when it starts, so this frame's
    // volume particles splat into a clean accumulator; its step runs on what
    // they splatted.
    {
        const gpu_zone zone(backend, cmd_buf, "Smoke clear");
        m_smoke.begin(backend, cmd_buf);
    }
    {
        const gpu_zone zone(backend, cmd_buf, "Particles");
        m_particles.simulate(backend, cmd_buf);
    }
    {
        const gpu_zone zone(backend, cmd_buf, "Smoke simulate");
        m_smoke.simulate(backend, cmd_buf);
    }

    update_pixel_art_stretch(m_pixel_art, m_camera);

    // ---- Shadow pass: every caster into the sun's cascades. ----------------
    // First, since it pushes its own vertex uniforms into slot 0, which the
    // camera then takes over for the passes below.
    draw_shadows(backend, cmd_buf, resources, shadow_draws, list.environment);

    // ---- Smoke light: after the shadow pass, whose atlas shades it. --------
    const shadow_constants shadow = pack_shadow_constants(
        m_shadow_stats.cascades, m_shadow_settings, m_shadow_map, m_camera);
    smoke_light_inputs smoke_light;
    smoke_light.shadow_atlas     = m_shadow_map.atlas();
    smoke_light.shadow_sampler   = m_shadow_map.sampler();
    smoke_light.shadow           = &shadow;
    smoke_light.lights           = m_frame.light_buffer();
    smoke_light.light_count      = lights.count;
    smoke_light.particle_light   = {m_particles.light_texture(0),
                                    m_particles.light_texture(1),
                                    m_particles.light_texture(2)};
    smoke_light.particle_sampler = m_particles.linear_sampler();
    smoke_light.particle_volume  = &m_particles.light_constants();
    {
        const gpu_zone zone(backend, cmd_buf, "Smoke light");
        m_smoke.light(backend, cmd_buf, smoke_light);
    }

    const camera_constants camera_gpu = camera_gpu_constants(m_camera);
    backend.push_vertex_uniform_data(cmd_buf, 0, &camera_gpu,
                                     sizeof(camera_gpu));

    // ---- Geometry pass: meshes, boxes and sprites into the G-buffer. -------
    // Every target clears to zero, which for the material id is
    // MATERIAL_ID_NONE: the composite pass reads that as background.
    gpu_color_target gbuffer_targets[GBUFFER_COLOR_TARGET_COUNT]{};
    gbuffer_targets[GBUFFER_ALBEDO_TARGET].texture   = m_gbuffer.albedo();
    gbuffer_targets[GBUFFER_EMISSIVE_TARGET].texture = m_gbuffer.emissive();
    gbuffer_targets[GBUFFER_MATERIAL_TARGET].texture = m_gbuffer.material();
    gbuffer_targets[GBUFFER_NORMAL_TARGET].texture   = m_gbuffer.normal();
    for (gpu_color_target& target : gbuffer_targets) {
        target.load_op  = gpu_load_op::clear;  // clear_color is zero
        target.store_op = gpu_store_op::store;
    }

    // Stored, unlike before the G-buffer: later passes read depth back.
    gpu_depth_target depth_target{};
    depth_target.texture     = m_gbuffer.depth();
    depth_target.clear_depth = 1.0f;
    depth_target.load_op     = gpu_load_op::clear;
    depth_target.store_op    = gpu_store_op::store;

    std::optional<gpu_zone> geometry_zone;
    geometry_zone.emplace(backend, cmd_buf, "Geometry");
    vk_render_pass* render_pass = backend.begin_render_pass(
        cmd_buf, gbuffer_targets, GBUFFER_COLOR_TARGET_COUNT, &depth_target);

    if (draws.count > 0) {
        const gpu_zone zone(backend, cmd_buf, "Meshes");
        backend.bind_graphics_pipeline(render_pass, m_mesh_pipeline.get());
        backend.push_fragment_uniform_data(cmd_buf, 0, &m_pixel_art,
                                           sizeof(m_pixel_art));

        gpu_buffer_binding vertex_bindings[2]{};
        vertex_bindings[0].buffer = resources.vertex_arena();
        vertex_bindings[1].buffer = m_draw_id_buffer.get();
        backend.bind_vertex_buffers(render_pass, 0, vertex_bindings, 2);

        gpu_buffer_binding index_binding{};
        index_binding.buffer = resources.index_arena();
        backend.bind_index_buffer(render_pass, index_binding);

        vk_buffer* const object_buffers[] = {m_frame.object_buffer()};
        backend.bind_vertex_storage_buffers(render_pass, 0, object_buffers, 1);

        backend.draw_indexed_primitives_indirect(
            render_pass, m_frame.indirect_buffer(), 0, draws.count);
    }

    if (!m_sprite_runs.empty()) {
        const gpu_zone zone(backend, cmd_buf, "Sprites");
        backend.bind_graphics_pipeline(render_pass, m_sprite_pipeline.get());

        vk_buffer* const sprite_buffers[] = {m_frame.sprite_buffer()};
        backend.bind_vertex_storage_buffers(render_pass, 0, sprite_buffers, 1);

        for (const sprite_run& run : m_sprite_runs) {
            gpu_texture_sampler_binding sampler_binding{};
            sampler_binding.texture = run.texture;
            sampler_binding.sampler = m_sprite_sampler.get();
            backend.bind_fragment_samplers(render_pass, 0, &sampler_binding, 1);

            const sprite_batch_constants batch{run.first, 0, 0, 0};
            backend.push_vertex_uniform_data(cmd_buf, 1, &batch, sizeof(batch));
            backend.draw_primitives(render_pass, SPRITE_QUAD_VERTEX_COUNT,
                                    run.count, 0, 0);
        }
    }

    if (m_particles.active()) {
        const gpu_zone zone(backend, cmd_buf, "Solid particles");
        draw_solid_particles(
            backend, cmd_buf, render_pass,
            particle_constants({}, 0, false, m_particles.pool_size()));
    }

    backend.end_render_pass(render_pass);
    geometry_zone.reset();

    // ---- Composite pass: lights the G-buffer into the HDR scene target. -----
    const light_environment& environment = list.environment;

    composite_constants composite{};
    composite.inverse_view_projection = m_camera.view_projection.inverse();
    composite.ambient_sky =
        float4::from(srgb_to_linear(environment.ambient_sky), 0.0f);
    composite.ambient_ground =
        float4::from(srgb_to_linear(environment.ambient_ground), 0.0f);
    pack_sun_and_sky(composite, environment, m_camera);
    composite.view        = m_gbuffer_view;
    composite.light_count = lights.count;
    backend.push_fragment_uniform_data(cmd_buf, 0, &composite,
                                       sizeof(composite));
    backend.push_fragment_uniform_data(cmd_buf, 1, &m_pixel_art,
                                       sizeof(m_pixel_art));
    backend.push_fragment_uniform_data(cmd_buf, 2, &shadow, sizeof(shadow));
    const particle_light_constants& particle_light =
        m_particles.light_constants();
    backend.push_fragment_uniform_data(cmd_buf, 3, &particle_light,
                                       sizeof(particle_light));
    const smoke_volume_constants smoke_volume_gpu = smoke_volume();
    backend.push_fragment_uniform_data(cmd_buf, 4, &smoke_volume_gpu,
                                       sizeof(smoke_volume_gpu));

    // The full-screen triangle overwrites every pixel, so no target's old
    // contents are ever loaded, here or in the post pass.
    {
        const gpu_zone   zone(backend, cmd_buf, "Composite");
        gpu_color_target scene_target{};
        scene_target.texture  = m_gbuffer.scene();
        scene_target.load_op  = gpu_load_op::dont_care;
        scene_target.store_op = gpu_store_op::store;
        vk_render_pass* composite_pass =
            backend.begin_render_pass(cmd_buf, &scene_target, 1, nullptr);
        draw_composite(backend, composite_pass);
        backend.end_render_pass(composite_pass);
    }

    // ---- Smoke: marched, then laid over the lit scene. ---------------------
    {
        const gpu_zone zone(backend, cmd_buf, "Smoke march");
        m_smoke.march(backend, cmd_buf, m_gbuffer.depth(),
                      m_gbuffer_sampler.get());
    }
    {
        const gpu_zone zone(backend, cmd_buf, "Smoke resolve");
        draw_smoke(backend, cmd_buf);
    }

    // ---- Particles: additive and alpha over the lit scene. ---------------
    {
        const gpu_zone zone(backend, cmd_buf, "Particle draw");
        draw_particles(backend, cmd_buf, composite, lights.count);
    }

    // ---- Post pass: tonemaps the scene into the swapchain, then the overlay.
    post_constants post{};
    post.inverse_view_projection = composite.inverse_view_projection;
    post.cell_size = {m_pixel_art.pixel_size, m_pixel_art.pixel_size,
                      m_pixel_art.pixel_size * m_pixel_art.depth_stretch, 0.0f};
    post.exposure  = std::exp2(m_tonemap.exposure_ev);
    post.tonemap   = static_cast<uint32_t>(m_tonemap.op);
    post.agx_look  = static_cast<uint32_t>(m_tonemap.look);
    post.view      = m_gbuffer_view;
    post.palette_count  = pack_palette(asset_store);
    post.palette_dither = m_tonemap.palette_dither;
    post.output_dither  = m_tonemap.output_dither;
    // Pushed once for the command buffer: the swapchain draw and the
    // screenshot's draw below both read it.
    backend.push_fragment_uniform_data(cmd_buf, 0, &post, sizeof(post));
    backend.push_fragment_uniform_data(cmd_buf, 1, &m_palette_constants,
                                       sizeof(m_palette_constants));

    if (swapchain_texture) {
        const gpu_zone   zone(backend, cmd_buf, "Post + UI");
        gpu_color_target swapchain_target{};
        swapchain_target.texture  = swapchain_texture;
        swapchain_target.load_op  = gpu_load_op::dont_care;
        swapchain_target.store_op = gpu_store_op::store;

        vk_render_pass* post_pass =
            backend.begin_render_pass(cmd_buf, &swapchain_target, 1, nullptr);
        draw_post(backend, post_pass);
        // Drawn last so the overlay always ends up on top of the scene.
        overlay.render(post_pass);
        backend.end_render_pass(post_pass);
    }

    // What next frame's particle collision reads last frame's G-buffer
    // through.
    m_previous_view_projection = m_camera.view_projection;
    m_previous_view_depth      = particles.view_depth;
    m_previous_width           = window_width;
    m_previous_height          = window_height;

    frame_zone.reset();
    if (!screenshot_path) {
        const profiler_scope submit(prof, "Submit + present");
        backend.submit_command_buffer(cmd_buf);
        return true;
    }

    // The screenshot gets its own post pass into an offscreen target of the
    // swapchain's format (the pipeline is built for it), without the
    // overlay: the FPS counter would make every capture differ.
    const VkFormat   format = backend.get_swapchain_texture_format();
    gpu_texture_desc capture_info{};
    capture_info.type   = gpu_texture_type::tex2d;
    capture_info.format = format;
    capture_info.usage =
        GPU_TEXTUREUSAGE_COLOR_TARGET | GPU_TEXTUREUSAGE_SAMPLER;
    capture_info.width  = window_width;
    capture_info.height = window_height;
    capture_info.name   = "screenshot";
    const gpu_texture capture(backend.device(),
                              backend.create_texture(capture_info));
    if (!capture) {
        SDL_Log("screenshot: create target failed");
        backend.submit_command_buffer(cmd_buf);
        return false;
    }

    gpu_color_target capture_target{};
    capture_target.texture  = capture.get();
    capture_target.load_op  = gpu_load_op::dont_care;
    capture_target.store_op = gpu_store_op::store;
    vk_render_pass* capture_pass =
        backend.begin_render_pass(cmd_buf, &capture_target, 1, nullptr);
    draw_post(backend, capture_pass);
    if (m_screenshot_overlay)
        overlay.render(capture_pass);
    backend.end_render_pass(capture_pass);

    return submit_and_save_png(backend, cmd_buf, capture.get(), format,
                               window_width, window_height, *screenshot_path);
}

}  // namespace lumi
