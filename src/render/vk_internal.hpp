#pragma once

// The Vulkan side of vulkan_backend: the full definitions of the objects
// gpu.hpp only declares, and the device state they all live in. Included by
// render/vk_*.cpp and the two other files that must reach raw Vulkan
// (imgui_overlay.cpp for ImGui's Vulkan backend, and nothing else) - never
// from a header, so nothing else compiles vulkan_raii.hpp.
//
// The VULKAN_HPP_* configuration (no exceptions, std::expected results,
// out-of-date swapchains reported as results) is set for the whole target in
// CMakeLists.txt, so every file that includes vulkan-hpp agrees on it.

#include <array>
#include <atomic>
#include <cstdint>
#include <expected>
#include <memory>
#include <string>
#include <vector>

#include <vulkan/vulkan_raii.hpp>

#include <vma/vk_mem_alloc.h>

#include "core/profiler.hpp"
#include "core/spirv_reflect.hpp"
#include "render/gpu.hpp"
#include "render/vulkan_backend.hpp"
#include "shared/shader_shared.h"

namespace lumi {

// ---- Logging helpers ---------------------------------------------------------

// Logs `what` failed with `result`; returns false so callers can
// `return vk_failed(...)`.
bool vk_failed(const char* what, vk::Result result);

// vkDeviceWaitIdle, logging a failure (a lost device) instead of ignoring it.
struct gpu_device;
void wait_device_idle(gpu_device& device);

// Moves the value out of a vulkan-hpp result, or logs and returns false.
template <typename T>
bool vk_take(std::expected<T, vk::Result>&& result, T& out, const char* what)
{
    if (!result)
        return vk_failed(what, result.error());
    out = std::move(*result);
    return true;
}

// ---- Objects -----------------------------------------------------------------

// Owns the VMA allocator. Move-only RAII; destroyed after every allocation
// made from it (it is declared before them in gpu_device).
class vma_allocator {
   public:
    vma_allocator() = default;
    explicit vma_allocator(VmaAllocator allocator) : m_allocator(allocator) {}
    vma_allocator(const vma_allocator&)            = delete;
    vma_allocator& operator=(const vma_allocator&) = delete;
    vma_allocator(vma_allocator&& other) noexcept
        : m_allocator(std::exchange(other.m_allocator, nullptr))
    {}
    vma_allocator& operator=(vma_allocator&& other) noexcept
    {
        if (this != &other) {
            if (m_allocator)
                vmaDestroyAllocator(m_allocator);
            m_allocator = std::exchange(other.m_allocator, nullptr);
        }
        return *this;
    }
    ~vma_allocator()
    {
        if (m_allocator)
            vmaDestroyAllocator(m_allocator);
    }
    [[nodiscard]] VmaAllocator get() const { return m_allocator; }

   private:
    VmaAllocator m_allocator = nullptr;
};

// ---- Bindless heap -------------------------------------------------------------
//
// The one descriptor set every pipeline uses (see shared/shader_shared.h):
// an array per kind of resource. Each resource is written into its array once,
// when it is created, and gives its slot back when it is freed. Slot 0 of each
// array holds a dummy, so an unbound slot - which reads index 0 - is harmless.

// The heap's arrays, in BINDLESS_* binding order.
//
// Adding a value touches: BINDLESS_* and gpu_stage_bindings
// (shared/shader_shared.h), BINDLESS_CAPACITY and BINDLESS_TYPES below, and
// write_bindless_dummies (vk_device.cpp).
enum class bindless_array : uint32_t {
    textures_2d         = BINDLESS_TEXTURES_2D,
    textures_3d         = BINDLESS_TEXTURES_3D,
    samplers            = BINDLESS_SAMPLERS,
    storage_textures_2d = BINDLESS_STORAGE_TEXTURES_2D,
    storage_textures_3d = BINDLESS_STORAGE_TEXTURES_3D,
    buffers             = BINDLESS_BUFFERS,
};
inline constexpr uint32_t BINDLESS_ARRAY_COUNT = BINDLESS_BINDING_COUNT;

// Descriptors per array, dummy included: several times what the engine has
// alive at once today. Running out logs and hands out the dummy.
inline constexpr uint32_t BINDLESS_CAPACITY[BINDLESS_ARRAY_COUNT] = {
    4096,  // textures_2d
    256,   // textures_3d
    256,   // samplers
    256,   // storage_textures_2d
    256,   // storage_textures_3d
    4096,  // buffers
};
inline constexpr VkDescriptorType BINDLESS_TYPES[BINDLESS_ARRAY_COUNT] = {
    VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE,
    VK_DESCRIPTOR_TYPE_SAMPLER,       VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
    VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
};

// The free slots of one array. Slot 0 is the dummy and never handed out.
struct bindless_slots {
    // Freed slots, a stack of free_count entries. Sized to the capacity at
    // creation, so freeing - which runs in destructors - never allocates.
    std::vector<uint32_t> free;
    uint32_t              free_count = 0;
    uint32_t              next       = 1;
    uint32_t              used       = 0;
};

// The set, its layout and the one pipeline layout every pipeline shares (the
// set plus gpu_bindless_push). Lives in gpu_device; textures, buffers and
// samplers keep a pointer to it to give their slots back.
struct bindless_heap {
    vk::raii::DescriptorSetLayout set_layout{nullptr};
    vk::raii::DescriptorPool      pool{nullptr};
    VkDescriptorSet               set = VK_NULL_HANDLE;  // freed with the pool
    vk::raii::PipelineLayout      pipeline_layout{nullptr};
    bindless_slots                slots[BINDLESS_ARRAY_COUNT];
    // What a freed slot points at again: its array's dummy.
    VkDescriptorImageInfo  dummy_images[BINDLESS_ARRAY_COUNT]{};
    VkDescriptorBufferInfo dummy_buffer{};
    // For the writes destructors make, which have no gpu_device at hand.
    VkDevice                   device                 = VK_NULL_HANDLE;
    PFN_vkUpdateDescriptorSets update_descriptor_sets = nullptr;
};

// Takes a free slot of `array` and writes a descriptor into it: `image` for
// textures and samplers, `buffer` for buffers. Returns 0 (the dummy) after
// logging when the array is full.
uint32_t bindless_add(bindless_heap& heap, bindless_array array,
                      const VkDescriptorImageInfo*  image,
                      const VkDescriptorBufferInfo* buffer);
// Points the slot back at the dummy and frees it. Runs from the resource's
// destructor, which collect_retired calls only once the GPU is done with it,
// so no frame in flight still reads the slot.
void bindless_remove(bindless_heap& heap, bindless_array array,
                     uint32_t index) noexcept;

struct vk_buffer {
    VmaAllocator  allocator  = nullptr;
    VkBuffer      buffer     = VK_NULL_HANDLE;
    VmaAllocation allocation = nullptr;
    // Host-visible buffers stay mapped for their whole life.
    uint8_t* mapped = nullptr;
    // Bytes per copy; an upload transfer buffer holds GPU_FRAMES_IN_FLIGHT.
    VkDeviceSize     size   = 0;
    uint32_t         copies = 1;
    gpu_buffer_usage usage  = 0;
    // The stages and accesses of its last use recorded so far, which the
    // next barrier waits on (see barrier_batch in vk_commands.cpp).
    VkPipelineStageFlags2 stages = VK_PIPELINE_STAGE_2_NONE;
    VkAccessFlags2        access = VK_ACCESS_2_NONE;
    // Its slot in the heap's buffer array when it is a storage buffer (heap
    // set); 0 otherwise.
    bindless_heap* heap  = nullptr;
    uint32_t       index = 0;

    vk_buffer()                            = default;
    vk_buffer(const vk_buffer&)            = delete;
    vk_buffer& operator=(const vk_buffer&) = delete;
    vk_buffer(vk_buffer&&)                 = delete;
    vk_buffer& operator=(vk_buffer&&)      = delete;
    ~vk_buffer()
    {
        if (heap)
            bindless_remove(*heap, bindless_array::buffers, index);
        if (buffer)
            vmaDestroyBuffer(allocator, buffer, allocation);
    }
};

struct vk_texture {
    VmaAllocator        allocator  = nullptr;
    VkImage             image      = VK_NULL_HANDLE;
    VmaAllocation       allocation = nullptr;  // null for swapchain images
    vk::raii::ImageView view{nullptr};
    VkFormat            format = VK_FORMAT_UNDEFINED;
    VkImageAspectFlags  aspect = VK_IMAGE_ASPECT_COLOR_BIT;
    gpu_texture_type    type   = gpu_texture_type::tex2d;
    gpu_texture_usage   usage  = 0;
    uint32_t            width  = 0;
    uint32_t            height = 0;
    uint32_t            depth  = 1;
    // The layout the image is in now, as recorded so far, and the one a
    // sampleable texture returns to after every pass that writes it.
    VkImageLayout layout      = VK_IMAGE_LAYOUT_UNDEFINED;
    VkImageLayout rest_layout = VK_IMAGE_LAYOUT_UNDEFINED;
    // The stages and accesses of its last use, as for vk_buffer.
    VkPipelineStageFlags2 stages = VK_PIPELINE_STAGE_2_NONE;
    VkAccessFlags2        access = VK_ACCESS_2_NONE;
    // Its slots in the heap (heap set), for the usages it has: in the 2D or
    // 3D texture array to be sampled (in its rest layout), in the storage one
    // to be written (GENERAL). 0 otherwise.
    bindless_heap* heap          = nullptr;
    uint32_t       sampled_index = 0;
    uint32_t       storage_index = 0;

    vk_texture()                             = default;
    vk_texture(const vk_texture&)            = delete;
    vk_texture& operator=(const vk_texture&) = delete;
    vk_texture(vk_texture&&)                 = delete;
    vk_texture& operator=(vk_texture&&)      = delete;
    ~vk_texture()
    {
        if (heap) {  // before the view the slots point at
            const bool volume = type == gpu_texture_type::tex3d;
            if (usage & GPU_TEXTUREUSAGE_SAMPLER)
                bindless_remove(*heap,
                                volume ? bindless_array::textures_3d
                                       : bindless_array::textures_2d,
                                sampled_index);
            if (usage & GPU_TEXTUREUSAGE_STORAGE)
                bindless_remove(*heap,
                                volume ? bindless_array::storage_textures_3d
                                       : bindless_array::storage_textures_2d,
                                storage_index);
        }
        view.clear();  // before the image it views
        if (allocation)
            vmaDestroyImage(allocator, image, allocation);
    }
};

struct vk_sampler {
    vk::raii::Sampler sampler{nullptr};
    bindless_heap*    heap  = nullptr;
    uint32_t          index = 0;  // in the heap's sampler array

    vk_sampler()                             = default;
    vk_sampler(const vk_sampler&)            = delete;
    vk_sampler& operator=(const vk_sampler&) = delete;
    vk_sampler(vk_sampler&&)                 = delete;
    vk_sampler& operator=(vk_sampler&&)      = delete;
    ~vk_sampler()
    {
        if (heap)  // before the sampler the slot points at
            bindless_remove(*heap, bindless_array::samplers, index);
    }
};

struct vk_shader {
    vk::raii::ShaderModule module{nullptr};
    gpu_shader_stage       stage = gpu_shader_stage::vertex;
    std::string            entry_point;
    std::string            name;  // "file.hlsl (entry)", for logs and tools
    spirv_reflection       reflection{};
};

// Both kinds use the heap's one pipeline layout.
struct vk_graphics_pipeline {
    vk::raii::Pipeline pipeline{nullptr};
    std::string        name;
};

struct vk_compute_pipeline {
    vk::raii::Pipeline pipeline{nullptr};
    std::string        name;
};

// ---- Command recording -------------------------------------------------------

// What one stage has bound right now, as the heap indices its shaders read
// (see shared/shader_shared.h). Textures and buffers are cleared at every
// pass; uniforms persist for the whole command buffer.
struct stage_state {
    gpu_stage_bindings bindings{};
    // Changed since it was last written to the uniform ring; `section` is
    // where that copy is (its element index there).
    bool     dirty   = true;
    uint32_t section = 0;
};

enum class pass_kind : uint32_t { none, render, compute, copy };

// Buffers one pass may write: a compute pass's storage buffers, or a copy
// pass's destinations (a copy pass with more returns the first ones to rest
// early, which costs a barrier, nothing else).
inline constexpr uint32_t MAX_PASS_BUFFERS = 32;
static_assert(MAX_PASS_BUFFERS >= GPU_MAX_STORAGE_BUFFER_SLOTS);

struct vk_render_pass {
    vk_command_buffer* cmd = nullptr;
};
struct vk_compute_pass {
    vk_command_buffer* cmd = nullptr;
};
struct vk_copy_pass {
    vk_command_buffer* cmd = nullptr;
};

struct vk_command_buffer {
    gpu_device*     device    = nullptr;
    VkCommandBuffer cmd       = VK_NULL_HANDLE;
    bool            recording = false;

    pass_kind       pass = pass_kind::none;
    vk_render_pass  render{};
    vk_compute_pass compute{};
    vk_copy_pass    copy{};
    // What the open pass writes, returned to rest at its end so any later
    // pass can read it without a barrier of its own.
    vk_texture* pass_textures[GPU_MAX_COLOR_TARGETS + 1 +
                              GPU_MAX_STORAGE_TEXTURE_SLOTS]{};
    uint32_t    pass_texture_count = 0;
    vk_buffer*  pass_buffers[MAX_PASS_BUFFERS]{};
    uint32_t    pass_buffer_count = 0;
    VkExtent2D  render_extent{};

    // Whether the heap's set is bound for graphics / compute, and the push
    // constants last recorded (meaningful once `pushed`).
    bool              heap_bound[2]{};
    bool              pushed = false;
    gpu_bindless_push push{};

    stage_state vertex{};
    stage_state fragment{};
    stage_state compute_stage{};

    vk_texture* swapchain_texture = nullptr;
    uint32_t    image_index       = 0;

    uint32_t zone_stack[PROFILER_MAX_DEPTH]{};
    uint32_t zone_depth = 0;

    gpu_frame_stats stats{};
};

// Timestamp queries per frame: 0 and 1 are the frame's first and last
// command, then two per zone.
inline constexpr uint32_t GPU_FRAME_BEGIN_QUERY = 0;
inline constexpr uint32_t GPU_FRAME_END_QUERY   = 1;
inline constexpr uint32_t GPU_TIMESTAMP_QUERIES = 2 + 2 * PROFILER_MAX_ZONES;

// One GPU timing zone recorded this frame: two timestamp queries.
struct gpu_zone_record {
    const char* name        = nullptr;
    uint32_t    depth       = 0;
    uint32_t    begin_query = 0;
    uint32_t    end_query   = 0;
};

// The zeroed block at the start of each uniform ring. An unbound uniform slot
// reads element 0 of its block type there, so it must be at least as large
// as the largest uniform block (palette_constants, about 2 KB).
inline constexpr VkDeviceSize UNIFORM_RING_ZERO_BYTES = 4096;

// Everything one frame in flight needs of its own.
struct frame_slot {
    vk::raii::CommandPool   pool{nullptr};
    vk::raii::CommandBuffer cmd{nullptr};
    vk::raii::Semaphore     image_acquired{nullptr};
    vk::raii::QueryPool     timestamps{nullptr};
    // Uniform blocks and binding tables written this frame, bump-allocated
    // and read by shaders as a heap storage buffer. Starts with a zeroed
    // block that unbound uniform slots read (see vk_commands.cpp).
    std::unique_ptr<vk_buffer> uniform_ring;
    VkDeviceSize               uniform_cursor = 0;
    // The timeline value this slot's last submit signals.
    uint64_t submitted_value = 0;
    // GPU zones recorded into this slot's command buffer, read back when the
    // slot comes round again.
    gpu_zone_record   zones[PROFILER_MAX_ZONES]{};
    uint32_t          zone_count  = 0;
    uint32_t          query_count = 0;
    uint64_t          frame_index = 0;
    vk_command_buffer state{};
};

// An object released while the GPU may still be using it, freed once the
// timeline passes `value`.
struct retired_object {
    uint64_t value         = 0;
    void*    object        = nullptr;
    void (*destroy)(void*) = nullptr;
};
inline constexpr uint32_t MAX_RETIRED_OBJECTS = 4096;

// The shader compiler and its cache; defined in vk_shader_compiler.cpp so
// the DXC and Windows headers stay there.
struct shader_compiler;
// Null (after logging) when DXC cannot be loaded.
shader_compiler* create_shader_compiler();
void             destroy_shader_compiler(shader_compiler* compiler);
struct shader_compiler_deleter {
    void operator()(shader_compiler* compiler) const
    {
        destroy_shader_compiler(compiler);
    }
};
// Compiles (or loads from the cache) one entry point to SPIR-V words.
bool compile_hlsl_to_spirv(shader_compiler& compiler, const char* file_name,
                           const char* entry_point, gpu_shader_stage stage,
                           std::vector<uint32_t>& spirv, bool& from_cache);

// The whole device, in declaration order = creation order; destroyed in
// reverse. vulkan_backend owns it through a unique_ptr so its address never
// changes.
struct gpu_device {
    explicit gpu_device(PFN_vkGetInstanceProcAddr get_instance_proc_addr)
        : context(get_instance_proc_addr)
    {}
    gpu_device(const gpu_device&)            = delete;
    gpu_device& operator=(const gpu_device&) = delete;
    gpu_device(gpu_device&&)                 = delete;
    gpu_device& operator=(gpu_device&&)      = delete;
    ~gpu_device()                            = default;

    vk::raii::Context                context;
    vk::raii::Instance               instance{nullptr};
    vk::raii::DebugUtilsMessengerEXT messenger{nullptr};
    vk::raii::SurfaceKHR             surface{nullptr};
    vk::raii::PhysicalDevice         physical{nullptr};
    vk::raii::Device                 device{nullptr};
    vk::raii::Queue                  queue{nullptr};
    uint32_t                         queue_family = 0;
    vma_allocator                    allocator;
    vk::raii::PipelineCache          pipeline_cache{nullptr};
    vk::raii::Semaphore              timeline{nullptr};
    uint64_t                         timeline_value = 0;  // last signalled

    // Load-time work outside the frame: uploads and layout set-up.
    vk::raii::CommandPool   immediate_pool{nullptr};
    vk::raii::CommandBuffer immediate_cmd{nullptr};
    vk::raii::Fence         immediate_fence{nullptr};

    // Declared before everything that takes a slot in it, so it outlives
    // them all.
    bindless_heap heap;

    // Slot 0 of each heap array, which a shader reads for anything it
    // declares but nothing bound: a half-bound draw reads zeros instead of
    // garbage. They take no slots of their own.
    std::unique_ptr<vk_texture> dummy_texture_2d;
    std::unique_ptr<vk_texture> dummy_texture_3d;
    std::unique_ptr<vk_texture> dummy_storage_2d;
    std::unique_ptr<vk_texture> dummy_storage_3d;
    std::unique_ptr<vk_buffer>  dummy_buffer;
    // Stands in for an unbound read-write buffer, so it does take a slot.
    // Kept apart from dummy_buffer, which is then never written, so reads of
    // it need no barrier.
    std::unique_ptr<vk_buffer> dummy_rw_buffer;
    vk::raii::Sampler          dummy_sampler{nullptr};

    std::array<frame_slot, GPU_FRAMES_IN_FLIGHT> frames;
    uint32_t                                     frame_slot_index = 0;
    uint64_t                                     frame_index      = 0;
    vk_command_buffer*                           recording        = nullptr;

    // The swapchain, its images and one render-finished semaphore per image.
    vk::raii::SwapchainKHR                   swapchain{nullptr};
    std::vector<std::unique_ptr<vk_texture>> swapchain_images;
    std::vector<vk::raii::Semaphore>         render_finished;
    VkFormat     swapchain_format = VK_FORMAT_B8G8R8A8_UNORM;
    VkExtent2D   swapchain_extent{};
    present_mode requested_present = present_mode::vsync;
    present_mode active_present    = present_mode::vsync;
    bool         swapchain_dirty   = false;
    SDL_Window*  window            = nullptr;
    bool         hidden            = false;

    retired_object retired[MAX_RETIRED_OBJECTS]{};
    uint32_t       retired_count = 0;

    std::unique_ptr<shader_compiler, shader_compiler_deleter> compiler;
    uint32_t shaders_compiled = 0;
    uint32_t shaders_cached   = 0;

    // Limits and facts read once from the physical device.
    double      timestamp_period_ns = 1.0;
    uint64_t    timestamp_mask      = ~0ull;
    bool        debug_utils         = false;
    bool        memory_budget       = false;
    std::string driver_name;

    std::atomic<uint32_t> validation_errors{0};
    gpu_frame_stats       last_stats{};
    profiler_frame        gpu_frame{};
    bool                  gpu_frame_ready = false;

    // Raw entry points of the device, for command recording.
    [[nodiscard]] const vk::raii::detail::DeviceDispatcher& vk() const
    {
        return *device.getDispatcher();
    }
};

// ---- Shared internals --------------------------------------------------------

// Keeps `object` alive until the GPU has finished every frame submitted so
// far (or the one being recorded), then calls `destroy` on it.
void retire_raw(gpu_device& device, void* object, void (*destroy)(void*));
// Frees every retired object the GPU is done with; all of them with `all`
// (after a wait for idle).
void collect_retired(gpu_device& device, bool all);

// retire_raw for a heap object of type T, deleted when it is freed.
template <typename T>
void retire(gpu_device& device, T* object)
{
    retire_raw(device, object, [](void* p) { delete static_cast<T*>(p); });
}

// Opens and closes the one-off command buffer for load-time work: uploads
// and layout set-up. immediate_end submits it and waits for the GPU.
bool immediate_begin(gpu_device& device, VkCommandBuffer& cmd);
bool immediate_end(gpu_device& device);

// Records commands into a one-off command buffer, submits it and waits.
// `record` receives the raw handle.
template <typename F>
bool immediate_submit(gpu_device& device, F&& record)
{
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    if (!immediate_begin(device, cmd))
        return false;
    record(cmd);
    return immediate_end(device);
}

// Records one layout transition of `texture` (whole image) to `layout`, as a
// full barrier against everything before it. For immediate submits only:
// immediate_end closes with a full barrier, so the frame's per-resource
// tracking starts from a clean state (texture.stages/access = none).
void transition_now(gpu_device& device, VkCommandBuffer cmd,
                    vk_texture& texture, VkImageLayout layout);

// Names an object for capture tools and validation messages, when the debug
// utils extension is on.
void set_debug_name(gpu_device& device, VkObjectType type, uint64_t handle,
                    const char* name);

// A buffer in memory of the given kind. Host-visible ones come back mapped.
std::unique_ptr<vk_buffer> make_vk_buffer(gpu_device& device, VkDeviceSize size,
                                          VkBufferUsageFlags       usage,
                                          VmaMemoryUsage           memory,
                                          VmaAllocationCreateFlags flags,
                                          const char*              name);
// A texture as create_texture makes it, already in its rest layout.
std::unique_ptr<vk_texture> make_vk_texture(gpu_device&             device,
                                            const gpu_texture_desc& desc);

// Creates the swapchain (or recreates it, replacing the old one) at the
// window's size. Returns false, leaving no swapchain, when the window has no
// area (minimized) or creation failed.
bool create_swapchain(gpu_device& device);

// Moves the frame's swapchain image into the present layout, after its last
// draw; the last command before the frame's submit.
void prepare_present(gpu_device& device, vk_command_buffer& cmd);

// Forgets what is bound, after code outside the backend (ImGui) recorded
// into the command buffer, so the next draw binds everything again.
void invalidate_bindings(vk_command_buffer& cmd);

// Builds a shader module plus its reflection from SPIR-V words.
std::unique_ptr<vk_shader> make_vk_shader(gpu_device&                  device,
                                          const std::vector<uint32_t>& spirv,
                                          gpu_shader_stage             stage,
                                          const char* entry_point,
                                          const char* name);
// Writes a texture into the heap for its usages (sampled, storage), or a
// buffer as a storage buffer. Every texture create_texture makes and every
// storage buffer create_buffer makes goes through it; the dummies in slot 0
// do not (dummy_rw_buffer, which stands in elsewhere, does).
void add_to_heap(gpu_device& device, vk_texture& texture);
void add_to_heap(gpu_device& device, vk_buffer& buffer);

}  // namespace lumi
