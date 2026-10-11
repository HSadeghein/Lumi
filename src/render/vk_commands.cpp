// Command recording: passes and their barriers, the bindless binding state
// (heap indices per stage, written as a table into the frame's uniform ring
// at each draw and dispatch that changed it), uniform data, and GPU timing
// zones. Everything here runs per frame, so it allocates nothing: arrays on
// the stack, the frame's uniform ring, raw Vulkan calls through the device's
// dispatcher.

#include <algorithm>
#include <cstring>

#include <SDL3/SDL.h>

#include "render/vk_internal.hpp"

namespace lumi {

namespace {

constexpr uint32_t MAX_PASS_TEXTURES =
    GPU_MAX_COLOR_TARGETS + 1 + GPU_MAX_STORAGE_TEXTURE_SLOTS;

// The slot counts the renderer sees are the ones the shaders' tables hold.
static_assert(GPU_MAX_UNIFORM_SLOTS == BINDLESS_UNIFORM_SLOTS);
static_assert(GPU_MAX_SAMPLER_SLOTS == BINDLESS_TEXTURE_SLOTS);
static_assert(GPU_MAX_STORAGE_BUFFER_SLOTS == BINDLESS_BUFFER_SLOTS);
static_assert(GPU_MAX_STORAGE_TEXTURE_SLOTS == BINDLESS_STORAGE_TEXTURE_SLOTS);
// Tables are placed at multiples of their size, which keeps them 16-byte
// aligned as structured-buffer elements need.
static_assert(sizeof(gpu_stage_bindings) % 16 == 0);

VkAttachmentLoadOp to_vk(gpu_load_op op)
{
    switch (op) {
        case gpu_load_op::load:
            return VK_ATTACHMENT_LOAD_OP_LOAD;
        case gpu_load_op::clear:
            return VK_ATTACHMENT_LOAD_OP_CLEAR;
        case gpu_load_op::dont_care:
            return VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    }
    return VK_ATTACHMENT_LOAD_OP_LOAD;
}

VkAttachmentStoreOp to_vk(gpu_store_op op)
{
    return op == gpu_store_op::store ? VK_ATTACHMENT_STORE_OP_STORE
                                     : VK_ATTACHMENT_STORE_OP_DONT_CARE;
}

frame_slot& current_slot(gpu_device& d)
{
    return d.frames[d.frame_slot_index];
}

// ---- Barriers ------------------------------------------------------------------
//
// Every texture and buffer remembers the stages and accesses of its last use
// (and a texture its layout). A pass declares what it writes - its targets,
// a compute pass's storage textures and buffers, a copy's destination - and
// each of those gets a barrier from its last use, only when one is needed:
// a write on either side, or a layout change. Read after read costs nothing.
//
// At the end of the pass everything it wrote goes back to rest: visible to
// every stage that may read it, in a layout every stage can read it in. So
// what a pass only reads - textures it samples, buffers it binds, indirect
// arguments - is always ready, and binding it mid-pass (where Vulkan allows
// no barrier) needs nothing.

// One use of a resource: the stages it happens in, what they do, and (for a
// texture) the layout they need.
struct resource_use {
    VkPipelineStageFlags2 stages = VK_PIPELINE_STAGE_2_NONE;
    VkAccessFlags2        access = VK_ACCESS_2_NONE;
    VkImageLayout         layout = VK_IMAGE_LAYOUT_UNDEFINED;
};

constexpr VkAccessFlags2 WRITE_ACCESS =
    VK_ACCESS_2_SHADER_WRITE_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT |
    VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT |
    VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT |
    VK_ACCESS_2_TRANSFER_WRITE_BIT | VK_ACCESS_2_HOST_WRITE_BIT |
    VK_ACCESS_2_MEMORY_WRITE_BIT;

constexpr VkPipelineStageFlags2 SHADER_STAGES =
    VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT |
    VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT |
    VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;

constexpr resource_use COLOR_TARGET_USE{
    VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
    VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT |
        VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
    VK_IMAGE_LAYOUT_ATTACHMENT_OPTIMAL};
constexpr resource_use DEPTH_TARGET_USE{
    VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT |
        VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT,
    VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT |
        VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
    VK_IMAGE_LAYOUT_ATTACHMENT_OPTIMAL};
constexpr resource_use COMPUTE_WRITE_USE{
    VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
    VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
    VK_IMAGE_LAYOUT_GENERAL};
constexpr resource_use COPY_DESTINATION_USE{VK_PIPELINE_STAGE_2_COPY_BIT,
                                            VK_ACCESS_2_TRANSFER_WRITE_BIT,
                                            VK_IMAGE_LAYOUT_UNDEFINED};
constexpr resource_use COPY_SOURCE_USE{VK_PIPELINE_STAGE_2_COPY_BIT,
                                       VK_ACCESS_2_TRANSFER_READ_BIT,
                                       VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL};
constexpr resource_use HOST_READ_USE{VK_PIPELINE_STAGE_2_HOST_BIT,
                                     VK_ACCESS_2_HOST_READ_BIT,
                                     VK_IMAGE_LAYOUT_UNDEFINED};

// Where a sampleable texture waits between passes. Textures that cannot be
// sampled have no rest: only a pass that writes them uses them next, and
// that pass's own barrier covers it.
bool has_rest(const vk_texture& texture)
{
    return (texture.usage & GPU_TEXTUREUSAGE_SAMPLER) != 0;
}

resource_use rest_use(const vk_texture& texture)
{
    return {SHADER_STAGES, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT,
            texture.rest_layout};
}

// Every way a buffer of this usage can be read.
resource_use rest_use(const vk_buffer& buffer)
{
    resource_use use{};
    if (buffer.usage & GPU_BUFFERUSAGE_VERTEX) {
        use.stages |= VK_PIPELINE_STAGE_2_VERTEX_ATTRIBUTE_INPUT_BIT;
        use.access |= VK_ACCESS_2_VERTEX_ATTRIBUTE_READ_BIT;
    }
    if (buffer.usage & GPU_BUFFERUSAGE_INDEX) {
        use.stages |= VK_PIPELINE_STAGE_2_INDEX_INPUT_BIT;
        use.access |= VK_ACCESS_2_INDEX_READ_BIT;
    }
    if (buffer.usage & GPU_BUFFERUSAGE_INDIRECT) {
        use.stages |= VK_PIPELINE_STAGE_2_DRAW_INDIRECT_BIT;
        use.access |= VK_ACCESS_2_INDIRECT_COMMAND_READ_BIT;
    }
    if (buffer.usage & GPU_BUFFERUSAGE_STORAGE) {
        use.stages |= SHADER_STAGES;
        use.access |= VK_ACCESS_2_SHADER_STORAGE_READ_BIT;
    }
    return use;
}

// The barriers one point in the command buffer needs, gathered and then
// issued as one vkCmdPipelineBarrier2. A stack object, never stored.
class barrier_batch {
   public:
    barrier_batch(gpu_device& d, vk_command_buffer& c) : m_device(d), m_cmd(c)
    {}

    // Makes `texture` ready for `use`. With `discard`, its contents are
    // about to be overwritten and need not be kept across a layout change.
    void use(vk_texture& texture, const resource_use& use, bool discard = false)
    {
        const VkImageLayout old_layout =
            discard ? VK_IMAGE_LAYOUT_UNDEFINED : texture.layout;
        if (!needs_barrier(texture.access, use.access) &&
            old_layout == use.layout) {
            merge(texture.stages, texture.access, use);
            return;
        }
        if (m_image_count == MAX_BATCH)
            flush();
        m_images[m_image_count++] = {
            .sType               = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2,
            .srcStageMask        = texture.stages,
            .srcAccessMask       = texture.access & WRITE_ACCESS,
            .dstStageMask        = use.stages,
            .dstAccessMask       = use.access,
            .oldLayout           = old_layout,
            .newLayout           = use.layout,
            .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .image               = texture.image,
            .subresourceRange    = {texture.aspect, 0, 1, 0, 1},
        };
        texture.stages = use.stages;
        texture.access = use.access;
        texture.layout = use.layout;
    }

    void use(vk_buffer& buffer, const resource_use& use)
    {
        if (!needs_barrier(buffer.access, use.access)) {
            merge(buffer.stages, buffer.access, use);
            return;
        }
        if (m_buffer_count == MAX_BATCH)
            flush();
        m_buffers[m_buffer_count++] = {
            .sType               = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER_2,
            .srcStageMask        = buffer.stages,
            .srcAccessMask       = buffer.access & WRITE_ACCESS,
            .dstStageMask        = use.stages,
            .dstAccessMask       = use.access,
            .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .buffer              = buffer.buffer,
            .offset              = 0,
            .size                = VK_WHOLE_SIZE,
        };
        buffer.stages = use.stages;
        buffer.access = use.access;
    }

    // Returns what a pass wrote to rest (see above).
    void rest(vk_texture& texture)
    {
        if (has_rest(texture))
            use(texture, rest_use(texture));
    }
    void rest(vk_buffer& buffer)
    {
        const resource_use rest = rest_use(buffer);
        if (rest.stages != VK_PIPELINE_STAGE_2_NONE)
            use(buffer, rest);
    }

    // Records everything gathered so far as one barrier; nothing when empty.
    void flush()
    {
        if (m_image_count == 0 && m_buffer_count == 0)
            return;
        const VkDependencyInfo dependency{
            .sType                    = VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
            .bufferMemoryBarrierCount = m_buffer_count,
            .pBufferMemoryBarriers    = m_buffers,
            .imageMemoryBarrierCount  = m_image_count,
            .pImageMemoryBarriers     = m_images,
        };
        m_device.vk().vkCmdPipelineBarrier2(m_cmd.cmd, &dependency);
        ++m_cmd.stats.barriers;
        m_image_count  = 0;
        m_buffer_count = 0;
    }

   private:
    static constexpr uint32_t MAX_BATCH = MAX_PASS_TEXTURES + MAX_PASS_BUFFERS;

    // A write on either side must be ordered; two reads need not be.
    static bool needs_barrier(VkAccessFlags2 last, VkAccessFlags2 next)
    {
        return ((last | next) & WRITE_ACCESS) != 0;
    }

    // Another read alongside the last ones: a later write waits for all.
    static void merge(VkPipelineStageFlags2& stages, VkAccessFlags2& access,
                      const resource_use& use)
    {
        stages |= use.stages;
        access |= use.access;
    }

    gpu_device&        m_device;
    vk_command_buffer& m_cmd;
    // Left uninitialized on purpose: a batch is made at every draw, and
    // only the first m_*_count entries are ever read.
    VkImageMemoryBarrier2  m_images[MAX_BATCH];
    VkBufferMemoryBarrier2 m_buffers[MAX_BATCH];
    uint32_t               m_image_count  = 0;
    uint32_t               m_buffer_count = 0;
};

// Returns everything the closing pass wrote to rest, in one barrier.
void rest_pass_writes(gpu_device& d, vk_command_buffer& c)
{
    barrier_batch batch(d, c);
    for (uint32_t i = 0; i < c.pass_texture_count; ++i)
        batch.rest(*c.pass_textures[i]);
    for (uint32_t i = 0; i < c.pass_buffer_count; ++i)
        batch.rest(*c.pass_buffers[i]);
    batch.flush();
    c.pass_texture_count = 0;
    c.pass_buffer_count  = 0;
}

// ---- Bindings -------------------------------------------------------------------
//
// A stage's bindings are a gpu_stage_bindings of heap indices, edited in
// place by the bind_* calls. Before a draw or dispatch, each stage whose
// table changed is copied into the frame's uniform ring, and the push
// constants say where (gpu_bindless_push). Shaders read it through the
// LUMI_* declarations (shared/shader_shared.h).

// Sets slot `slot` of a table's uint4 rows (4 slots per row).
void set_slot(uint4* rows, uint32_t slot, uint32_t value)
{
    uint4& row = rows[slot / 4];
    switch (slot % 4) {
        case 0:
            row.x = value;
            break;
        case 1:
            row.y = value;
            break;
        case 2:
            row.z = value;
            break;
        default:
            row.w = value;
            break;
    }
}

// Textures, samplers and buffers are bound per pass; uniforms are not. An
// unbound slot reads index 0, each heap array's dummy - except read-write
// buffers, which get dummy_rw_buffer so nothing ever writes dummy_buffer.
void clear_pass_bindings(gpu_device& d, vk_command_buffer& c)
{
    for (stage_state* s : {&c.vertex, &c.fragment, &c.compute_stage}) {
        gpu_stage_bindings& b = s->bindings;
        std::fill(std::begin(b.textures), std::end(b.textures), uint4{});
        std::fill(std::begin(b.samplers), std::end(b.samplers), uint4{});
        std::fill(std::begin(b.buffers), std::end(b.buffers), uint4{});
        std::fill(std::begin(b.storage_textures), std::end(b.storage_textures),
                  uint4{});
        const uint32_t rw = d.dummy_rw_buffer->index;
        std::fill(std::begin(b.rw_buffers), std::end(b.rw_buffers),
                  uint4{rw, rw, rw, rw});
        s->dirty = true;
    }
}

// Bump-allocates `size` bytes of the frame's uniform ring at a multiple of
// `stride` and copies `data` there. Returns the element index (offset /
// stride), or UINT32_MAX after logging when the ring is full.
uint32_t ring_push(frame_slot& slot, const void* data, uint32_t size,
                   uint32_t stride)
{
    const VkDeviceSize offset =
        (slot.uniform_cursor + stride - 1) / stride * stride;
    if (offset + size > slot.uniform_ring->size) {
        SDL_LogError(SDL_LOG_CATEGORY_GPU,
                     "vulkan: the frame's uniform ring is full; dropped %u "
                     "bytes",
                     size);
        return UINT32_MAX;
    }
    std::memcpy(slot.uniform_ring->mapped + offset, data, size);
    slot.uniform_cursor = offset + size;
    return static_cast<uint32_t>(offset / stride);
}

// Writes the tables of the stages that changed and points the push constants
// at them, binding the heap first if this command buffer has not yet for
// this bind point. False when the ring is full - the draw is then skipped.
bool prepare_bindings(gpu_device& d, vk_command_buffer& c, bool compute)
{
    frame_slot&    slot  = current_slot(d);
    const auto&    vk    = d.vk();
    const uint32_t point = compute ? 1 : 0;
    if (!c.heap_bound[point]) {
        vk.vkCmdBindDescriptorSets(c.cmd,
                                   compute ? VK_PIPELINE_BIND_POINT_COMPUTE
                                           : VK_PIPELINE_BIND_POINT_GRAPHICS,
                                   *d.heap.pipeline_layout, 0, 1, &d.heap.set,
                                   0, nullptr);
        c.heap_bound[point] = true;
    }

    stage_state* const stages[2] = {compute ? &c.compute_stage : &c.vertex,
                                    compute ? nullptr : &c.fragment};
    for (stage_state* s : stages) {
        if (!s || !s->dirty)
            continue;
        const uint32_t section =
            ring_push(slot, &s->bindings, sizeof(gpu_stage_bindings),
                      sizeof(gpu_stage_bindings));
        if (section == UINT32_MAX)
            return false;
        s->section = section;
        s->dirty   = false;
        ++c.stats.binding_tables;
    }

    gpu_bindless_push push = c.push;
    push.sections.x        = slot.uniform_ring->index;
    push.sections.y        = stages[0]->section;
    if (stages[1])
        push.sections.z = stages[1]->section;
    if (!c.pushed || std::memcmp(&push, &c.push, sizeof(push)) != 0) {
        vk.vkCmdPushConstants(c.cmd, *d.heap.pipeline_layout,
                              VK_SHADER_STAGE_ALL, 0, sizeof(push), &push);
        c.push   = push;
        c.pushed = true;
    }
    return true;
}

void push_uniforms(gpu_device& d, vk_command_buffer& c, stage_state& stage,
                   uint32_t slot_index, const void* data, uint32_t size)
{
    // A block is read as element (offset / size) of a structured buffer of
    // its own type, whose stride is its size: a whole number of 16-byte
    // rows, as tests/test_shared_layout.cpp checks for every shared struct.
    if (slot_index >= GPU_MAX_UNIFORM_SLOTS || !data || size == 0 ||
        size % 16 != 0) {
        SDL_LogError(SDL_LOG_CATEGORY_GPU,
                     "vulkan: bad uniform push (slot %u of %u, %u bytes, "
                     "which must be a multiple of 16)",
                     slot_index, GPU_MAX_UNIFORM_SLOTS, size);
        return;
    }
    const uint32_t element = ring_push(current_slot(d), data, size, size);
    if (element == UINT32_MAX)
        return;
    set_slot(stage.bindings.uniforms, slot_index, element);
    stage.dirty = true;
    c.stats.uniform_bytes += size;
}

}  // namespace

void prepare_present(gpu_device& d, vk_command_buffer& c)
{
    // Nothing on this queue reads it after this; the present waits on the
    // submit's semaphore, which covers every stage.
    constexpr resource_use PRESENT_USE{VK_PIPELINE_STAGE_2_NONE,
                                       VK_ACCESS_2_NONE,
                                       VK_IMAGE_LAYOUT_PRESENT_SRC_KHR};
    barrier_batch          batch(d, c);
    batch.use(*c.swapchain_texture, PRESENT_USE);
    batch.flush();
}

void invalidate_bindings(vk_command_buffer& c)
{
    c.heap_bound[0] = false;
    c.heap_bound[1] = false;
    c.pushed        = false;
}

// ---- Copy pass -----------------------------------------------------------------

vk_copy_pass* vulkan_backend::begin_copy_pass(vk_command_buffer* cmd)
{
    // Barriers come per destination, as copies are recorded: the pass does
    // not know its destinations up front.
    cmd->pass              = pass_kind::copy;
    cmd->pass_buffer_count = 0;
    ++cmd->stats.copy_passes;
    return &cmd->copy;
}

void vulkan_backend::end_copy_pass(vk_copy_pass* pass)
{
    pass->cmd->pass = pass_kind::none;
    rest_pass_writes(*m_device, *pass->cmd);
}

// Copies inside one copy pass are not ordered against each other, like
// dispatches inside a compute pass: two copies into one buffer must write
// different bytes.
void vulkan_backend::upload_to_buffer(vk_copy_pass* pass, vk_buffer* source,
                                      uint32_t   source_offset,
                                      vk_buffer* destination,
                                      uint32_t   destination_offset,
                                      uint32_t   size)
{
    if (!source || !destination || size == 0)
        return;
    gpu_device&        d           = *m_device;
    vk_command_buffer& c           = *pass->cmd;
    vk_buffer** const  written_end = c.pass_buffers + c.pass_buffer_count;
    if (std::find(c.pass_buffers, written_end, destination) == written_end) {
        if (c.pass_buffer_count == MAX_PASS_BUFFERS)
            rest_pass_writes(d, c);
        c.pass_buffers[c.pass_buffer_count++] = destination;
        barrier_batch batch(d, c);
        batch.use(*destination, COPY_DESTINATION_USE);
        batch.flush();
    }
    const VkDeviceSize copy = source->copies > 1 ? d.frame_slot_index : 0;
    const VkBufferCopy region{copy * source->size + source_offset,
                              destination_offset, size};
    d.vk().vkCmdCopyBuffer(c.cmd, source->buffer, destination->buffer, 1,
                           &region);
    c.stats.copy_bytes += size;
}

void vulkan_backend::download_from_texture(vk_copy_pass* pass,
                                           vk_texture*   source,
                                           vk_buffer*    destination)
{
    gpu_device&        d = *m_device;
    vk_command_buffer& c = *pass->cmd;
    barrier_batch      batch(d, c);
    batch.use(*source, COPY_SOURCE_USE);
    batch.use(*destination, COPY_DESTINATION_USE);
    batch.flush();
    const VkBufferImageCopy region{
        .imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
        .imageExtent      = {source->width, source->height, 1},
    };
    d.vk().vkCmdCopyImageToBuffer(c.cmd, source->image,
                                  VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                  destination->buffer, 1, &region);
    // The CPU reads the bytes once the submit has finished.
    batch.rest(*source);
    batch.use(*destination, HOST_READ_USE);
    batch.flush();
}

// ---- Render pass ---------------------------------------------------------------

vk_render_pass* vulkan_backend::begin_render_pass(
    vk_command_buffer* cmd, const gpu_color_target* color_targets,
    uint32_t color_target_count, const gpu_depth_target* depth_target)
{
    gpu_device&        d = *m_device;
    vk_command_buffer& c = *cmd;
    color_target_count   = std::min(color_target_count, GPU_MAX_COLOR_TARGETS);

    // The targets are the only thing a render pass writes.
    barrier_batch batch(d, c);
    c.pass_texture_count = 0;
    c.pass_buffer_count  = 0;
    for (uint32_t i = 0; i < color_target_count; ++i) {
        if (vk_texture* texture = color_targets[i].texture) {
            batch.use(*texture, COLOR_TARGET_USE,
                      color_targets[i].load_op != gpu_load_op::load);
            c.pass_textures[c.pass_texture_count++] = texture;
        }
    }
    if (depth_target && depth_target->texture) {
        batch.use(*depth_target->texture, DEPTH_TARGET_USE,
                  depth_target->load_op != gpu_load_op::load);
        c.pass_textures[c.pass_texture_count++] = depth_target->texture;
    }
    batch.flush();

    VkRenderingAttachmentInfo colors[GPU_MAX_COLOR_TARGETS]{};
    VkExtent2D                extent{0, 0};
    for (uint32_t i = 0; i < color_target_count; ++i) {
        const gpu_color_target& target = color_targets[i];
        colors[i]                      = {
            .sType       = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO,
            .imageView   = *target.texture->view,
            .imageLayout = VK_IMAGE_LAYOUT_ATTACHMENT_OPTIMAL,
            .loadOp      = to_vk(target.load_op),
            .storeOp     = to_vk(target.store_op),
        };
        std::memcpy(colors[i].clearValue.color.float32, target.clear_color,
                    sizeof(target.clear_color));
        extent = {target.texture->width, target.texture->height};
    }
    VkRenderingAttachmentInfo depth{};
    const bool                has_depth = depth_target && depth_target->texture;
    if (has_depth) {
        depth = {
            .sType       = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO,
            .imageView   = *depth_target->texture->view,
            .imageLayout = VK_IMAGE_LAYOUT_ATTACHMENT_OPTIMAL,
            .loadOp      = to_vk(depth_target->load_op),
            .storeOp     = to_vk(depth_target->store_op),
        };
        depth.clearValue.depthStencil = {depth_target->clear_depth, 0};
        extent = {depth_target->texture->width, depth_target->texture->height};
    }
    const VkRenderingInfo info{
        .sType                = VK_STRUCTURE_TYPE_RENDERING_INFO,
        .renderArea           = {{0, 0}, extent},
        .layerCount           = 1,
        .colorAttachmentCount = color_target_count,
        .pColorAttachments    = colors,
        .pDepthAttachment     = has_depth ? &depth : nullptr,
    };
    d.vk().vkCmdBeginRendering(c.cmd, &info);
    c.render_extent = extent;
    c.pass          = pass_kind::render;
    clear_pass_bindings(d, c);
    ++c.stats.render_passes;

    set_viewport(&c.render, 0.0f, 0.0f, static_cast<float>(extent.width),
                 static_cast<float>(extent.height));
    set_scissor(&c.render, 0, 0, static_cast<int>(extent.width),
                static_cast<int>(extent.height));
    return &c.render;
}

void vulkan_backend::end_render_pass(vk_render_pass* pass)
{
    vk_command_buffer& c = *pass->cmd;
    m_device->vk().vkCmdEndRendering(c.cmd);
    c.pass = pass_kind::none;
    rest_pass_writes(*m_device, c);
}

void vulkan_backend::set_viewport(vk_render_pass* pass, float x, float y,
                                  float width, float height)
{
    // Negative height flips Vulkan's y-down clip space to the y-up one the
    // shaders and matrices were written for (D3D and SDL_GPU's convention),
    // so nothing upstream changes.
    const VkViewport viewport{x, y + height, width, -height, 0.0f, 1.0f};
    m_device->vk().vkCmdSetViewport(pass->cmd->cmd, 0, 1, &viewport);
}

void vulkan_backend::set_scissor(vk_render_pass* pass, int x, int y, int width,
                                 int height)
{
    const VkRect2D rect{{std::max(x, 0), std::max(y, 0)},
                        {static_cast<uint32_t>(std::max(width, 0)),
                         static_cast<uint32_t>(std::max(height, 0))}};
    m_device->vk().vkCmdSetScissor(pass->cmd->cmd, 0, 1, &rect);
}

void vulkan_backend::bind_graphics_pipeline(vk_render_pass*       pass,
                                            vk_graphics_pipeline* pipeline)
{
    if (!pipeline)
        return;
    vk_command_buffer& c = *pass->cmd;
    m_device->vk().vkCmdBindPipeline(c.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                                     *pipeline->pipeline);
    ++c.stats.pipeline_binds;
}

void vulkan_backend::bind_vertex_buffers(vk_render_pass*           pass,
                                         uint32_t                  first_slot,
                                         const gpu_buffer_binding* bindings,
                                         uint32_t                  count)
{
    VkBuffer     buffers[8]{};
    VkDeviceSize offsets[8]{};
    count = std::min(count, 8u);
    for (uint32_t i = 0; i < count; ++i) {
        buffers[i] = bindings[i].buffer ? bindings[i].buffer->buffer
                                        : m_device->dummy_buffer->buffer;
        offsets[i] = bindings[i].offset;
    }
    m_device->vk().vkCmdBindVertexBuffers(pass->cmd->cmd, first_slot, count,
                                          buffers, offsets);
}

void vulkan_backend::bind_index_buffer(vk_render_pass*           pass,
                                       const gpu_buffer_binding& binding)
{
    if (!binding.buffer)
        return;
    m_device->vk().vkCmdBindIndexBuffer(pass->cmd->cmd, binding.buffer->buffer,
                                        binding.offset, VK_INDEX_TYPE_UINT32);
}

namespace {

void bind_buffers(stage_state& stage, uint32_t first, vk_buffer* const* buffers,
                  uint32_t count)
{
    for (uint32_t i = 0; i < count && first + i < GPU_MAX_STORAGE_BUFFER_SLOTS;
         ++i)
        set_slot(stage.bindings.buffers, first + i,
                 vulkan_backend::buffer_index(buffers[i]));
    stage.dirty = true;
}

void bind_textures(stage_state& stage, uint32_t first,
                   const gpu_texture_sampler_binding* bindings, uint32_t count)
{
    for (uint32_t i = 0; i < count && first + i < GPU_MAX_SAMPLER_SLOTS; ++i) {
        set_slot(stage.bindings.textures, first + i,
                 vulkan_backend::texture_index(bindings[i].texture));
        set_slot(stage.bindings.samplers, first + i,
                 vulkan_backend::sampler_index(bindings[i].sampler));
    }
    stage.dirty = true;
}

}  // namespace

void vulkan_backend::bind_vertex_storage_buffers(vk_render_pass*   pass,
                                                 uint32_t          first_slot,
                                                 vk_buffer* const* buffers,
                                                 uint32_t          count)
{
    bind_buffers(pass->cmd->vertex, first_slot, buffers, count);
}

void vulkan_backend::bind_fragment_storage_buffers(vk_render_pass*   pass,
                                                   uint32_t          first_slot,
                                                   vk_buffer* const* buffers,
                                                   uint32_t          count)
{
    bind_buffers(pass->cmd->fragment, first_slot, buffers, count);
}

void vulkan_backend::bind_vertex_samplers(
    vk_render_pass* pass, uint32_t first_slot,
    const gpu_texture_sampler_binding* bindings, uint32_t count)
{
    bind_textures(pass->cmd->vertex, first_slot, bindings, count);
}

void vulkan_backend::bind_fragment_samplers(
    vk_render_pass* pass, uint32_t first_slot,
    const gpu_texture_sampler_binding* bindings, uint32_t count)
{
    bind_textures(pass->cmd->fragment, first_slot, bindings, count);
}

void vulkan_backend::draw_primitives(vk_render_pass* pass,
                                     uint32_t        vertex_count,
                                     uint32_t        instance_count,
                                     uint32_t        first_vertex,
                                     uint32_t        first_instance)
{
    vk_command_buffer& c = *pass->cmd;
    if (!prepare_bindings(*m_device, c, false))
        return;
    m_device->vk().vkCmdDraw(c.cmd, vertex_count, instance_count, first_vertex,
                             first_instance);
    ++c.stats.draws;
}

void vulkan_backend::draw_indexed_primitives(
    vk_render_pass* pass, uint32_t index_count, uint32_t instance_count,
    uint32_t first_index, int32_t vertex_offset, uint32_t first_instance)
{
    vk_command_buffer& c = *pass->cmd;
    if (!prepare_bindings(*m_device, c, false))
        return;
    m_device->vk().vkCmdDrawIndexed(c.cmd, index_count, instance_count,
                                    first_index, vertex_offset, first_instance);
    ++c.stats.draws;
}

void vulkan_backend::draw_primitives_indirect(vk_render_pass* pass,
                                              vk_buffer*      buffer,
                                              uint32_t        offset,
                                              uint32_t        draw_count)
{
    vk_command_buffer& c = *pass->cmd;
    if (!buffer || draw_count == 0 || !prepare_bindings(*m_device, c, false))
        return;
    m_device->vk().vkCmdDrawIndirect(c.cmd, buffer->buffer, offset, draw_count,
                                     sizeof(gpu_indirect_command));
    c.stats.indirect_draws += draw_count;
}

void vulkan_backend::draw_indexed_primitives_indirect(vk_render_pass* pass,
                                                      vk_buffer*      buffer,
                                                      uint32_t        offset,
                                                      uint32_t draw_count)
{
    vk_command_buffer& c = *pass->cmd;
    if (!buffer || draw_count == 0 || !prepare_bindings(*m_device, c, false))
        return;
    m_device->vk().vkCmdDrawIndexedIndirect(
        c.cmd, buffer->buffer, offset, draw_count,
        sizeof(gpu_indexed_indirect_command));
    c.stats.indirect_draws += draw_count;
}

// ---- Uniform data --------------------------------------------------------------

void vulkan_backend::push_vertex_uniform_data(vk_command_buffer* cmd,
                                              uint32_t slot, const void* data,
                                              uint32_t size)
{
    push_uniforms(*m_device, *cmd, cmd->vertex, slot, data, size);
}

void vulkan_backend::push_fragment_uniform_data(vk_command_buffer* cmd,
                                                uint32_t slot, const void* data,
                                                uint32_t size)
{
    push_uniforms(*m_device, *cmd, cmd->fragment, slot, data, size);
}

void vulkan_backend::push_compute_uniform_data(vk_command_buffer* cmd,
                                               uint32_t slot, const void* data,
                                               uint32_t size)
{
    push_uniforms(*m_device, *cmd, cmd->compute_stage, slot, data, size);
}

// ---- Compute pass --------------------------------------------------------------

vk_compute_pass* vulkan_backend::begin_compute_pass(
    vk_command_buffer* cmd, vk_texture* const* storage_textures,
    uint32_t texture_count, vk_buffer* const* storage_buffers,
    uint32_t buffer_count)
{
    gpu_device&        d = *m_device;
    vk_command_buffer& c = *cmd;
    texture_count = std::min(texture_count, GPU_MAX_STORAGE_TEXTURE_SLOTS);
    buffer_count  = std::min(buffer_count, GPU_MAX_STORAGE_BUFFER_SLOTS);

    clear_pass_bindings(d, c);
    // What its kernels write, declared up front; everything else they only
    // read, and that is at rest already.
    barrier_batch       batch(d, c);
    gpu_stage_bindings& bindings = c.compute_stage.bindings;
    c.pass_texture_count         = 0;
    c.pass_buffer_count          = 0;
    for (uint32_t i = 0; i < texture_count; ++i) {
        if (vk_texture* texture = storage_textures[i]) {
            set_slot(bindings.storage_textures, i, texture->storage_index);
            batch.use(*texture, COMPUTE_WRITE_USE);
            c.pass_textures[c.pass_texture_count++] = texture;
        }
    }
    for (uint32_t i = 0; i < buffer_count; ++i) {
        if (vk_buffer* buffer = storage_buffers[i]) {
            set_slot(bindings.rw_buffers, i, buffer->index);
            batch.use(*buffer, COMPUTE_WRITE_USE);
            c.pass_buffers[c.pass_buffer_count++] = buffer;
        }
    }
    batch.flush();
    c.pass = pass_kind::compute;
    ++c.stats.compute_passes;
    return &c.compute;
}

void vulkan_backend::end_compute_pass(vk_compute_pass* pass)
{
    vk_command_buffer& c = *pass->cmd;
    c.pass               = pass_kind::none;
    rest_pass_writes(*m_device, c);
}

void vulkan_backend::bind_compute_pipeline(vk_compute_pass*     pass,
                                           vk_compute_pipeline* pipeline)
{
    if (!pipeline)
        return;
    vk_command_buffer& c = *pass->cmd;
    m_device->vk().vkCmdBindPipeline(c.cmd, VK_PIPELINE_BIND_POINT_COMPUTE,
                                     *pipeline->pipeline);
    ++c.stats.pipeline_binds;
}

void vulkan_backend::bind_compute_storage_buffers(vk_compute_pass*  pass,
                                                  uint32_t          first_slot,
                                                  vk_buffer* const* buffers,
                                                  uint32_t          count)
{
    bind_buffers(pass->cmd->compute_stage, first_slot, buffers, count);
}

void vulkan_backend::bind_compute_samplers(
    vk_compute_pass* pass, uint32_t first_slot,
    const gpu_texture_sampler_binding* bindings, uint32_t count)
{
    bind_textures(pass->cmd->compute_stage, first_slot, bindings, count);
}

void vulkan_backend::dispatch_compute(vk_compute_pass* pass, uint32_t groups_x,
                                      uint32_t groups_y, uint32_t groups_z)
{
    vk_command_buffer& c = *pass->cmd;
    if (groups_x == 0 || groups_y == 0 || groups_z == 0 ||
        !prepare_bindings(*m_device, c, true))
        return;
    m_device->vk().vkCmdDispatch(c.cmd, groups_x, groups_y, groups_z);
    ++c.stats.dispatches;
}

void vulkan_backend::dispatch_compute_indirect(vk_compute_pass* pass,
                                               vk_buffer*       buffer,
                                               uint32_t         offset)
{
    vk_command_buffer& c = *pass->cmd;
    if (!buffer || !prepare_bindings(*m_device, c, true))
        return;
    m_device->vk().vkCmdDispatchIndirect(c.cmd, buffer->buffer, offset);
    ++c.stats.dispatches;
}

// ---- Profiling -----------------------------------------------------------------

void vulkan_backend::begin_gpu_zone(vk_command_buffer* cmd, const char* name)
{
    gpu_device&        d    = *m_device;
    vk_command_buffer& c    = *cmd;
    frame_slot&        slot = current_slot(d);
    if (c.zone_depth >= PROFILER_MAX_DEPTH)
        return;

    uint32_t index = UINT32_MAX;
    if (slot.zone_count < PROFILER_MAX_ZONES &&
        slot.query_count + 2 <= GPU_TIMESTAMP_QUERIES) {
        index                 = slot.zone_count++;
        gpu_zone_record& zone = slot.zones[index];
        zone.name             = name;
        zone.depth            = c.zone_depth;
        zone.begin_query      = slot.query_count++;
        zone.end_query        = zone.begin_query;
        // ALL_COMMANDS on both ends: a zone starts once the work before it
        // has finished, so nested and neighbouring zones never overlap.
        d.vk().vkCmdWriteTimestamp2(c.cmd, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                                    *slot.timestamps, zone.begin_query);
    }
    c.zone_stack[c.zone_depth++] = index;

    if (d.debug_utils && d.vk().vkCmdBeginDebugUtilsLabelEXT) {
        const VkDebugUtilsLabelEXT label{
            .sType      = VK_STRUCTURE_TYPE_DEBUG_UTILS_LABEL_EXT,
            .pLabelName = name,
        };
        d.vk().vkCmdBeginDebugUtilsLabelEXT(c.cmd, &label);
    }
}

void vulkan_backend::end_gpu_zone(vk_command_buffer* cmd)
{
    gpu_device&        d    = *m_device;
    vk_command_buffer& c    = *cmd;
    frame_slot&        slot = current_slot(d);
    if (c.zone_depth == 0)
        return;
    const uint32_t index = c.zone_stack[--c.zone_depth];
    if (index < slot.zone_count && slot.query_count < GPU_TIMESTAMP_QUERIES) {
        gpu_zone_record& zone = slot.zones[index];
        zone.end_query        = slot.query_count++;
        d.vk().vkCmdWriteTimestamp2(c.cmd, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                                    *slot.timestamps, zone.end_query);
    }
    if (d.debug_utils && d.vk().vkCmdEndDebugUtilsLabelEXT)
        d.vk().vkCmdEndDebugUtilsLabelEXT(c.cmd);
}

}  // namespace lumi
