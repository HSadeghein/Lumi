#pragma once

// The renderer's view of the GPU: opaque object types, the descriptions they
// are created from, and the structs commands take. Vulkan does the work
// (render/vk_*.cpp, on vulkan_raii.hpp); this header only needs the plain C
// enums from vulkan_core.h, so the renderer, the editor and the app never
// pay for parsing vulkan-hpp.
//
// The binding model is bindless (see shared/shader_shared.h): every texture,
// sampler and storage buffer sits in one global descriptor set from creation
// on, and every pipeline shares one layout. The bind_* calls still take slot
// numbers - per stage, each kind of resource (texture/sampler pairs, storage
// buffers, uniform blocks, ...) numbered from 0 - but binding only records
// the resource's heap index for the shader to read; no descriptor set is
// allocated or written per draw.

#include <cstdint>

#include <vulkan/vulkan_core.h>

namespace lumi {

// ---- Opaque objects ---------------------------------------------------------
// Created by vulkan_backend, released through gpu_resource (RAII, see
// render/gpu_resource.hpp). A raw pointer to one is a non-owning reference
// that stays valid until its owner releases it; the object itself lives on
// until the GPU has finished every frame that used it.
struct gpu_device;
struct vk_buffer;
struct vk_texture;
struct vk_sampler;
struct vk_shader;
struct vk_graphics_pipeline;
struct vk_compute_pipeline;
// The frame's command buffer and the passes recorded into it.
struct vk_command_buffer;
struct vk_render_pass;
struct vk_compute_pass;
struct vk_copy_pass;

void gpu_release_buffer(gpu_device* device, vk_buffer* buffer);
void gpu_release_texture(gpu_device* device, vk_texture* texture);
void gpu_release_sampler(gpu_device* device, vk_sampler* sampler);
void gpu_release_shader(gpu_device* device, vk_shader* shader);
void gpu_release_graphics_pipeline(gpu_device*           device,
                                   vk_graphics_pipeline* pipeline);
void gpu_release_compute_pipeline(gpu_device*          device,
                                  vk_compute_pipeline* pipeline);

// Blocks until the GPU has finished everything submitted, for code that
// tears down objects the backend does not track (ImGui's).
void gpu_wait_idle(gpu_device* device);

// ---- Limits -----------------------------------------------------------------
// Slots per stage (the BINDLESS_*_SLOTS of shared/shader_shared.h, which
// vk_commands.cpp static_asserts these match): uniform blocks, texture/sampler
// pairs and storage buffers; and the read-write textures and buffers of a
// compute pass.
inline constexpr uint32_t GPU_MAX_UNIFORM_SLOTS         = 16;
inline constexpr uint32_t GPU_MAX_SAMPLER_SLOTS         = 16;
inline constexpr uint32_t GPU_MAX_STORAGE_BUFFER_SLOTS  = 16;
inline constexpr uint32_t GPU_MAX_STORAGE_TEXTURE_SLOTS = 8;
inline constexpr uint32_t GPU_MAX_COLOR_TARGETS         = 8;
// Frames the CPU may record ahead of the GPU.
inline constexpr uint32_t GPU_FRAMES_IN_FLIGHT = 2;

// ---- Buffers ----------------------------------------------------------------
using gpu_buffer_usage                                     = uint32_t;
inline constexpr gpu_buffer_usage GPU_BUFFERUSAGE_VERTEX   = 1u << 0;
inline constexpr gpu_buffer_usage GPU_BUFFERUSAGE_INDEX    = 1u << 1;
inline constexpr gpu_buffer_usage GPU_BUFFERUSAGE_INDIRECT = 1u << 2;
// Read (StructuredBuffer) or written (RWStructuredBuffer) by any stage.
inline constexpr gpu_buffer_usage GPU_BUFFERUSAGE_STORAGE = 1u << 3;

// GPU-only memory; filled by copies (see upload_arena, gpu_upload.hpp) or by
// the GPU itself.
struct gpu_buffer_desc {
    gpu_buffer_usage usage = 0;
    uint32_t         size  = 0;
    // Shown by capture tools (RenderDoc) and in validation messages.
    const char* name = nullptr;
};

// How the CPU reaches a host-visible buffer.
enum class gpu_transfer_usage : uint32_t {
    // Written by the CPU, read by copies. Holds GPU_FRAMES_IN_FLIGHT copies
    // of its size: mapping it with `cycle` hands out the current frame's
    // copy, so the CPU never writes what the GPU may still be reading.
    upload,
    // Written by copies, read by the CPU once the GPU is done (screenshots).
    download,
};

// ---- Textures ---------------------------------------------------------------
enum class gpu_texture_type : uint32_t { tex2d, tex3d };

using gpu_texture_usage = uint32_t;
// Sampled by any stage. Textures with this usage rest in a read-only layout
// between passes, so they can be bound for sampling at any time.
inline constexpr gpu_texture_usage GPU_TEXTUREUSAGE_SAMPLER      = 1u << 0;
inline constexpr gpu_texture_usage GPU_TEXTUREUSAGE_COLOR_TARGET = 1u << 1;
inline constexpr gpu_texture_usage GPU_TEXTUREUSAGE_DEPTH_TARGET = 1u << 2;
// Written (RWTexture) by compute passes.
inline constexpr gpu_texture_usage GPU_TEXTUREUSAGE_STORAGE = 1u << 3;

struct gpu_texture_desc {
    gpu_texture_type  type   = gpu_texture_type::tex2d;
    VkFormat          format = VK_FORMAT_UNDEFINED;
    gpu_texture_usage usage  = 0;
    uint32_t          width  = 1;
    uint32_t          height = 1;
    uint32_t          depth  = 1;  // 3D textures only
    const char*       name   = nullptr;
};

struct gpu_sampler_desc {
    VkFilter             min_filter     = VK_FILTER_NEAREST;
    VkFilter             mag_filter     = VK_FILTER_NEAREST;
    VkSamplerMipmapMode  mipmap_mode    = VK_SAMPLER_MIPMAP_MODE_NEAREST;
    VkSamplerAddressMode address_mode_u = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    VkSamplerAddressMode address_mode_v = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    VkSamplerAddressMode address_mode_w = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    bool                 enable_compare = false;
    VkCompareOp          compare_op     = VK_COMPARE_OP_NEVER;
};

// ---- Shaders and pipelines --------------------------------------------------
enum class gpu_shader_stage : uint32_t { vertex, fragment, compute };

struct gpu_vertex_buffer_desc {
    uint32_t slot         = 0;
    uint32_t pitch        = 0;
    bool     per_instance = false;
};

struct gpu_vertex_attribute {
    uint32_t location    = 0;
    uint32_t buffer_slot = 0;
    VkFormat format      = VK_FORMAT_UNDEFINED;
    uint32_t offset      = 0;
};

struct gpu_blend_state {
    bool          enable_blend          = false;
    VkBlendFactor src_color_blendfactor = VK_BLEND_FACTOR_ONE;
    VkBlendFactor dst_color_blendfactor = VK_BLEND_FACTOR_ZERO;
    VkBlendOp     color_blend_op        = VK_BLEND_OP_ADD;
    VkBlendFactor src_alpha_blendfactor = VK_BLEND_FACTOR_ONE;
    VkBlendFactor dst_alpha_blendfactor = VK_BLEND_FACTOR_ZERO;
    VkBlendOp     alpha_blend_op        = VK_BLEND_OP_ADD;
};

struct gpu_color_target_desc {
    VkFormat        format = VK_FORMAT_UNDEFINED;
    gpu_blend_state blend{};
};

// Everything a graphics pipeline bakes in. Viewport and scissor are dynamic
// (set per pass, see vulkan_backend::set_viewport).
struct gpu_graphics_pipeline_desc {
    vk_shader* vertex_shader   = nullptr;
    vk_shader* fragment_shader = nullptr;

    const gpu_vertex_buffer_desc* vertex_buffers         = nullptr;
    uint32_t                      vertex_buffer_count    = 0;
    const gpu_vertex_attribute*   vertex_attributes      = nullptr;
    uint32_t                      vertex_attribute_count = 0;

    VkPrimitiveTopology topology   = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    VkCullModeFlags     cull_mode  = VK_CULL_MODE_NONE;
    VkFrontFace         front_face = VK_FRONT_FACE_COUNTER_CLOCKWISE;
    // Off by default, as SDL_GPU had it: geometry nearer than the near plane
    // is clamped onto it rather than cut away. The shadow pass relies on
    // this ("pancaking").
    bool  enable_depth_clip          = false;
    bool  enable_depth_bias          = false;
    float depth_bias_constant_factor = 0.0f;
    float depth_bias_slope_factor    = 0.0f;

    bool        enable_depth_test  = false;
    bool        enable_depth_write = false;
    VkCompareOp compare_op         = VK_COMPARE_OP_LESS_OR_EQUAL;

    const gpu_color_target_desc* color_targets      = nullptr;
    uint32_t                     color_target_count = 0;
    VkFormat                     depth_format       = VK_FORMAT_UNDEFINED;

    const char* name = nullptr;
};

// ---- Commands -----------------------------------------------------------------
enum class gpu_load_op : uint32_t { load, clear, dont_care };
enum class gpu_store_op : uint32_t { store, dont_care };

struct gpu_color_target {
    vk_texture*  texture  = nullptr;
    gpu_load_op  load_op  = gpu_load_op::load;
    gpu_store_op store_op = gpu_store_op::store;
    float        clear_color[4]{};
};

struct gpu_depth_target {
    vk_texture*  texture     = nullptr;
    gpu_load_op  load_op     = gpu_load_op::load;
    gpu_store_op store_op    = gpu_store_op::store;
    float        clear_depth = 1.0f;
};

struct gpu_texture_sampler_binding {
    vk_texture* texture = nullptr;
    vk_sampler* sampler = nullptr;
};

struct gpu_buffer_binding {
    vk_buffer* buffer = nullptr;
    uint32_t   offset = 0;
};

// The records indirect draws read, laid out exactly as Vulkan reads them.
using gpu_indexed_indirect_command = VkDrawIndexedIndirectCommand;
using gpu_indirect_command         = VkDrawIndirectCommand;

// What one frame's command buffer did, for the profiler panel.
struct gpu_frame_stats {
    uint32_t render_passes  = 0;
    uint32_t compute_passes = 0;
    uint32_t copy_passes    = 0;
    uint32_t draws          = 0;
    uint32_t indirect_draws = 0;
    uint32_t dispatches     = 0;
    uint32_t pipeline_binds = 0;
    // Stage binding tables written (gpu_stage_bindings): one per stage whose
    // bindings changed since its last draw or dispatch.
    uint32_t binding_tables = 0;
    uint32_t barriers       = 0;
    uint32_t uniform_bytes  = 0;
    uint32_t copy_bytes     = 0;
};

// One Vulkan memory heap: what this process uses of it and what the driver
// says it may use.
struct gpu_memory_heap {
    uint64_t usage        = 0;
    uint64_t budget       = 0;
    uint64_t size         = 0;
    bool     device_local = false;
};
inline constexpr uint32_t GPU_MAX_MEMORY_HEAPS = 16;

struct gpu_memory_stats {
    gpu_memory_heap heaps[GPU_MAX_MEMORY_HEAPS]{};
    uint32_t        heap_count       = 0;
    uint32_t        allocation_count = 0;
    uint64_t        allocated_bytes  = 0;
};

}  // namespace lumi
