// The device half of vulkan_backend: SDL and the window, the Vulkan
// instance, device and allocator, the swapchain, the frame loop (acquire,
// submit, present), deferred destruction and timestamp readback. Resource
// creation is in vk_resources.cpp, pipelines in vk_pipelines.cpp, command
// recording in vk_commands.cpp, shader compilation in vk_shader_compiler.cpp.

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <utility>

#include <SDL3/SDL.h>
#include <SDL3/SDL_vulkan.h>

#include "platform/platform.hpp"
#include "render/vk_internal.hpp"

// Storage for vulkan-hpp's default dispatcher, which nothing here uses (every
// call goes through a vk::raii object's own dispatcher) but which the header
// declares once VK_NO_PROTOTYPES makes it dynamic.
VULKAN_HPP_DEFAULT_DISPATCH_LOADER_DYNAMIC_STORAGE

namespace lumi {

namespace {

// SDL's Windows log output writes every message twice: once to the debugger via
// OutputDebugString and once to stderr. A host that shows both streams - VS
// Code's Debug Console under cppvsdbg does - then displays each line
// duplicated. Emitting it once ourselves is the fix; stderr is the stream that
// reaches the Debug Console and a terminal alike.
void SDLCALL log_message_once(void* /*userdata*/, int /*category*/,
                              SDL_LogPriority /*priority*/, const char* message)
{
    std::fprintf(stderr, "%s\n", message);
    // Flushed per message so the log stays in step with anything else writing
    // to stderr, and survives a crash mid-frame.
    std::fflush(stderr);
}

constexpr const char* VALIDATION_LAYER = "VK_LAYER_KHRONOS_validation";

// Uniform data and binding tables one frame may write, all stages together.
// The composite pass, the largest, pushes a few KB; a binding table is a few
// hundred bytes per stage per draw that changed its bindings. Exhausting it
// drops the push or skips the draw, with an error in the log.
constexpr VkDeviceSize UNIFORM_RING_BYTES = 4u << 20;

constexpr const char* PIPELINE_CACHE_FILE = "pipeline_cache.bin";

VKAPI_ATTR VkBool32 VKAPI_CALL
debug_callback(VkDebugUtilsMessageSeverityFlagBitsEXT      severity,
               VkDebugUtilsMessageTypeFlagsEXT             type,
               const VkDebugUtilsMessengerCallbackDataEXT* data, void* user)
{
    auto* device = static_cast<gpu_device*>(user);
    if (severity & VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT) {
        if (type & (VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT |
                    VK_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT))
            device->validation_errors.fetch_add(1);
        SDL_LogError(SDL_LOG_CATEGORY_GPU, "vulkan: %s", data->pMessage);
    } else if (severity & VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT) {
        SDL_LogWarn(SDL_LOG_CATEGORY_GPU, "vulkan: %s", data->pMessage);
    }
    return VK_FALSE;
}

bool has_extension(const std::vector<vk::ExtensionProperties>& available,
                   const char*                                 name)
{
    return std::any_of(available.begin(), available.end(),
                       [&](const vk::ExtensionProperties& e) {
                           return std::strcmp(e.extensionName, name) == 0;
                       });
}

// Everything device selection asks of a GPU; see docs/vulkan_migration.md.
struct required_features {
    vk::StructureChain<
        vk::PhysicalDeviceFeatures2, vk::PhysicalDeviceVulkan11Features,
        vk::PhysicalDeviceVulkan12Features, vk::PhysicalDeviceVulkan13Features>
        chain;
};

// Fills `out` with the features this engine turns on, from what `physical`
// offers. Returns false (and why) when a required one is missing.
bool pick_features(const vk::raii::PhysicalDevice& physical,
                   required_features& out, const char** missing)
{
    const auto available =
        physical.getFeatures2<vk::PhysicalDeviceFeatures2,
                              vk::PhysicalDeviceVulkan11Features,
                              vk::PhysicalDeviceVulkan12Features,
                              vk::PhysicalDeviceVulkan13Features>();
    const vk::PhysicalDeviceFeatures& core =
        available.get<vk::PhysicalDeviceFeatures2>().features;
    const auto& v12 = available.get<vk::PhysicalDeviceVulkan12Features>();
    const auto& v13 = available.get<vk::PhysicalDeviceVulkan13Features>();

    struct check {
        bool        ok;
        const char* name;
    };
    const check checks[] = {
        {v13.dynamicRendering == VK_TRUE, "dynamicRendering"},
        {v13.synchronization2 == VK_TRUE, "synchronization2"},
        // DXC turns HLSL discard into demote for Vulkan 1.3 SPIR-V.
        {v13.shaderDemoteToHelperInvocation == VK_TRUE,
         "shaderDemoteToHelperInvocation"},
        {v12.timelineSemaphore == VK_TRUE, "timelineSemaphore"},
        {core.multiDrawIndirect == VK_TRUE, "multiDrawIndirect"},
        {core.drawIndirectFirstInstance == VK_TRUE,
         "drawIndirectFirstInstance"},
        {core.depthClamp == VK_TRUE, "depthClamp"},
        // The bindless heap (shared/shader_shared.h): arrays indexed with
        // values that are the same across a draw, written while bound and
        // only partly filled.
        {core.shaderSampledImageArrayDynamicIndexing == VK_TRUE,
         "shaderSampledImageArrayDynamicIndexing"},
        {core.shaderStorageImageArrayDynamicIndexing == VK_TRUE,
         "shaderStorageImageArrayDynamicIndexing"},
        {core.shaderStorageBufferArrayDynamicIndexing == VK_TRUE,
         "shaderStorageBufferArrayDynamicIndexing"},
        {v12.runtimeDescriptorArray == VK_TRUE, "runtimeDescriptorArray"},
        {v12.descriptorBindingPartiallyBound == VK_TRUE,
         "descriptorBindingPartiallyBound"},
        {v12.descriptorBindingUpdateUnusedWhilePending == VK_TRUE,
         "descriptorBindingUpdateUnusedWhilePending"},
        {v12.descriptorBindingSampledImageUpdateAfterBind == VK_TRUE,
         "descriptorBindingSampledImageUpdateAfterBind"},
        {v12.descriptorBindingStorageImageUpdateAfterBind == VK_TRUE,
         "descriptorBindingStorageImageUpdateAfterBind"},
        {v12.descriptorBindingStorageBufferUpdateAfterBind == VK_TRUE,
         "descriptorBindingStorageBufferUpdateAfterBind"},
    };
    for (const check& c : checks) {
        if (!c.ok) {
            *missing = c.name;
            return false;
        }
    }

    vk::PhysicalDeviceFeatures& want =
        out.chain.get<vk::PhysicalDeviceFeatures2>().features;
    want.multiDrawIndirect         = VK_TRUE;
    want.drawIndirectFirstInstance = VK_TRUE;
    want.depthClamp                = VK_TRUE;
    want.independentBlend          = core.independentBlend;
    want.shaderStorageImageExtendedFormats =
        core.shaderStorageImageExtendedFormats;
    want.shaderStorageImageWriteWithoutFormat =
        core.shaderStorageImageWriteWithoutFormat;
    want.shaderStorageImageReadWithoutFormat =
        core.shaderStorageImageReadWithoutFormat;
    want.fragmentStoresAndAtomics       = core.fragmentStoresAndAtomics;
    want.vertexPipelineStoresAndAtomics = core.vertexPipelineStoresAndAtomics;
    want.shaderInt16                    = core.shaderInt16;
    want.samplerAnisotropy              = core.samplerAnisotropy;
    want.shaderSampledImageArrayDynamicIndexing  = VK_TRUE;
    want.shaderStorageImageArrayDynamicIndexing  = VK_TRUE;
    want.shaderStorageBufferArrayDynamicIndexing = VK_TRUE;

    auto& v11 = out.chain.get<vk::PhysicalDeviceVulkan11Features>();
    v11.shaderDrawParameters =
        available.get<vk::PhysicalDeviceVulkan11Features>()
            .shaderDrawParameters;
    auto& w12             = out.chain.get<vk::PhysicalDeviceVulkan12Features>();
    w12.timelineSemaphore = VK_TRUE;
    w12.hostQueryReset    = v12.hostQueryReset;
    w12.scalarBlockLayout = v12.scalarBlockLayout;
    w12.uniformBufferStandardLayout     = v12.uniformBufferStandardLayout;
    w12.runtimeDescriptorArray          = VK_TRUE;
    w12.descriptorBindingPartiallyBound = VK_TRUE;
    w12.descriptorBindingUpdateUnusedWhilePending     = VK_TRUE;
    w12.descriptorBindingSampledImageUpdateAfterBind  = VK_TRUE;
    w12.descriptorBindingStorageImageUpdateAfterBind  = VK_TRUE;
    w12.descriptorBindingStorageBufferUpdateAfterBind = VK_TRUE;
    // Optional: only shaders that index the heap with a value that varies
    // within a draw (NonUniformResourceIndex) need these.
    w12.shaderSampledImageArrayNonUniformIndexing =
        v12.shaderSampledImageArrayNonUniformIndexing;
    w12.shaderStorageImageArrayNonUniformIndexing =
        v12.shaderStorageImageArrayNonUniformIndexing;
    w12.shaderStorageBufferArrayNonUniformIndexing =
        v12.shaderStorageBufferArrayNonUniformIndexing;
    auto& w13            = out.chain.get<vk::PhysicalDeviceVulkan13Features>();
    w13.dynamicRendering = VK_TRUE;
    w13.synchronization2 = VK_TRUE;
    w13.shaderDemoteToHelperInvocation = VK_TRUE;
    w13.maintenance4                   = v13.maintenance4;
    return true;
}

// The queue family that does graphics and compute (and presents, when there
// is a surface), or UINT32_MAX.
uint32_t pick_queue_family(const vk::raii::PhysicalDevice& physical,
                           VkSurfaceKHR                    surface)
{
    const std::vector<vk::QueueFamilyProperties> families =
        physical.getQueueFamilyProperties();
    for (uint32_t i = 0; i < families.size(); ++i) {
        const vk::QueueFlags flags = families[i].queueFlags;
        if (!(flags & vk::QueueFlagBits::eGraphics) ||
            !(flags & vk::QueueFlagBits::eCompute))
            continue;
        if (surface) {
            VkBool32 present = VK_FALSE;
            physical.getDispatcher()->vkGetPhysicalDeviceSurfaceSupportKHR(
                *physical, i, surface, &present);
            if (!present)
                continue;
        }
        return i;
    }
    return UINT32_MAX;
}

std::filesystem::path pipeline_cache_path()
{
    return std::filesystem::path(get_shader_cache_dir()) / PIPELINE_CACHE_FILE;
}

std::vector<uint8_t> read_file_bytes(const std::filesystem::path& path)
{
    std::ifstream file(path, std::ios::binary);
    if (!file)
        return {};
    return {std::istreambuf_iterator<char>(file),
            std::istreambuf_iterator<char>()};
}

bool create_instance(gpu_device& d, const window_config& config)
{
    Uint32             sdl_count = 0;
    const char* const* sdl_extensions =
        SDL_Vulkan_GetInstanceExtensions(&sdl_count);
    if (!sdl_extensions) {
        SDL_Log("SDL_Vulkan_GetInstanceExtensions failed: %s", SDL_GetError());
        return false;
    }
    std::vector<const char*> extensions(sdl_extensions,
                                        sdl_extensions + sdl_count);

    std::vector<vk::ExtensionProperties> available;
    if (auto result = d.context.enumerateInstanceExtensionProperties())
        available = std::move(*result);
    d.debug_utils = has_extension(available, VK_EXT_DEBUG_UTILS_EXTENSION_NAME);
    if (d.debug_utils)
        extensions.push_back(VK_EXT_DEBUG_UTILS_EXTENSION_NAME);

    std::vector<const char*> layers;
    bool                     validate = false;
    if (config.validate) {
        std::vector<vk::LayerProperties> available_layers;
        if (auto result = d.context.enumerateInstanceLayerProperties())
            available_layers = std::move(*result);
        validate = std::any_of(available_layers.begin(), available_layers.end(),
                               [](const vk::LayerProperties& l) {
                                   return std::strcmp(l.layerName,
                                                      VALIDATION_LAYER) == 0;
                               });
        if (validate) {
            layers.push_back(VALIDATION_LAYER);
            SDL_Log("vulkan: %s on, with synchronization validation",
                    VALIDATION_LAYER);
        } else
            SDL_Log("vulkan: %s is not installed; running without validation",
                    VALIDATION_LAYER);
    }

    const vk::ApplicationInfo app_info{
        .pApplicationName   = config.title.c_str(),
        .applicationVersion = 1,
        .pEngineName        = "Lumi",
        .engineVersion      = 1,
        .apiVersion         = VK_API_VERSION_1_3,
    };

    // Synchronization validation catches a missing barrier as an error
    // instead of a flicker on some other GPU.
    const vk::ValidationFeatureEnableEXT enables[] = {
        vk::ValidationFeatureEnableEXT::eSynchronizationValidation};
    const vk::ValidationFeaturesEXT validation_features{
        .enabledValidationFeatureCount = 1,
        .pEnabledValidationFeatures    = enables,
    };
    const vk::DebugUtilsMessengerCreateInfoEXT messenger_info{
        .pNext           = validate ? &validation_features : nullptr,
        .messageSeverity = vk::DebugUtilsMessageSeverityFlagBitsEXT::eWarning |
                           vk::DebugUtilsMessageSeverityFlagBitsEXT::eError,
        .messageType     = vk::DebugUtilsMessageTypeFlagBitsEXT::eGeneral |
                           vk::DebugUtilsMessageTypeFlagBitsEXT::eValidation |
                           vk::DebugUtilsMessageTypeFlagBitsEXT::ePerformance,
        .pfnUserCallback =
            reinterpret_cast<vk::PFN_DebugUtilsMessengerCallbackEXT>(
                &debug_callback),
        .pUserData = &d,
    };

    const vk::InstanceCreateInfo info{
        .pNext = d.debug_utils && validate ? &messenger_info : nullptr,
        .pApplicationInfo        = &app_info,
        .enabledLayerCount       = static_cast<uint32_t>(layers.size()),
        .ppEnabledLayerNames     = layers.data(),
        .enabledExtensionCount   = static_cast<uint32_t>(extensions.size()),
        .ppEnabledExtensionNames = extensions.data(),
    };
    if (!vk_take(d.context.createInstance(info), d.instance,
                 "vkCreateInstance"))
        return false;

    if (d.debug_utils && validate) {
        vk::DebugUtilsMessengerCreateInfoEXT runtime = messenger_info;
        runtime.pNext                                = nullptr;
        if (!vk_take(d.instance.createDebugUtilsMessengerEXT(runtime),
                     d.messenger, "vkCreateDebugUtilsMessengerEXT"))
            return false;
    }
    return true;
}

bool create_device(gpu_device& d)
{
    std::vector<vk::raii::PhysicalDevice> physicals;
    if (!vk_take(d.instance.enumeratePhysicalDevices(), physicals,
                 "vkEnumeratePhysicalDevices"))
        return false;

    // Best first: a discrete GPU over an integrated one over anything else.
    int               best_score = -1;
    required_features best_features;
    for (vk::raii::PhysicalDevice& candidate : physicals) {
        const vk::PhysicalDeviceProperties props = candidate.getProperties();
        if (props.apiVersion < VK_API_VERSION_1_3) {
            SDL_Log("vulkan: skipping %s (Vulkan %u.%u < 1.3)",
                    props.deviceName.data(),
                    VK_API_VERSION_MAJOR(props.apiVersion),
                    VK_API_VERSION_MINOR(props.apiVersion));
            continue;
        }
        required_features features;
        const char*       missing = "";
        if (!pick_features(candidate, features, &missing)) {
            SDL_Log("vulkan: skipping %s (no %s)", props.deviceName.data(),
                    missing);
            continue;
        }
        if (pick_queue_family(candidate, *d.surface) == UINT32_MAX)
            continue;
        const int score =
            props.deviceType == vk::PhysicalDeviceType::eDiscreteGpu     ? 2
            : props.deviceType == vk::PhysicalDeviceType::eIntegratedGpu ? 1
                                                                         : 0;
        if (score > best_score) {
            best_score    = score;
            d.physical    = std::move(candidate);
            best_features = features;
        }
    }
    if (best_score < 0) {
        SDL_Log("vulkan: no GPU supports Vulkan 1.3 with the features needed");
        return false;
    }
    d.queue_family = pick_queue_family(d.physical, *d.surface);

    std::vector<vk::ExtensionProperties> available;
    if (auto result = d.physical.enumerateDeviceExtensionProperties())
        available = std::move(*result);
    std::vector<const char*> extensions;
    if (*d.surface)
        extensions.push_back(VK_KHR_SWAPCHAIN_EXTENSION_NAME);
    d.memory_budget =
        has_extension(available, VK_EXT_MEMORY_BUDGET_EXTENSION_NAME);
    if (d.memory_budget)
        extensions.push_back(VK_EXT_MEMORY_BUDGET_EXTENSION_NAME);

    const float                     priority = 1.0f;
    const vk::DeviceQueueCreateInfo queue_info{
        .queueFamilyIndex = d.queue_family,
        .queueCount       = 1,
        .pQueuePriorities = &priority,
    };
    const vk::DeviceCreateInfo info{
        .pNext = &best_features.chain.get<vk::PhysicalDeviceFeatures2>(),
        .queueCreateInfoCount    = 1,
        .pQueueCreateInfos       = &queue_info,
        .enabledExtensionCount   = static_cast<uint32_t>(extensions.size()),
        .ppEnabledExtensionNames = extensions.data(),
    };
    if (!vk_take(d.physical.createDevice(info), d.device, "vkCreateDevice"))
        return false;
    d.queue = d.device.getQueue(d.queue_family, 0);

    const vk::PhysicalDeviceProperties props = d.physical.getProperties();
    d.timestamp_period_ns                    = props.limits.timestampPeriod;
    const uint32_t valid_bits =
        d.physical.getQueueFamilyProperties()[d.queue_family]
            .timestampValidBits;
    d.timestamp_mask = valid_bits >= 64
                           ? ~0ull
                           : (valid_bits == 0 ? 0 : (1ull << valid_bits) - 1);

    char driver[256];
    std::snprintf(driver, sizeof(driver), "vulkan %u.%u.%u, %s",
                  VK_API_VERSION_MAJOR(props.apiVersion),
                  VK_API_VERSION_MINOR(props.apiVersion),
                  VK_API_VERSION_PATCH(props.apiVersion),
                  props.deviceName.data());
    d.driver_name = driver;
    return true;
}

bool create_allocator(gpu_device& d)
{
    VmaVulkanFunctions functions{};
    functions.vkGetInstanceProcAddr =
        d.instance.getDispatcher()->vkGetInstanceProcAddr;
    functions.vkGetDeviceProcAddr =
        d.instance.getDispatcher()->vkGetDeviceProcAddr;

    VmaAllocatorCreateInfo info{};
    info.flags =
        d.memory_budget ? VMA_ALLOCATOR_CREATE_EXT_MEMORY_BUDGET_BIT : 0;
    info.physicalDevice      = *d.physical;
    info.device              = *d.device;
    info.instance            = *d.instance;
    info.vulkanApiVersion    = VK_API_VERSION_1_3;
    info.pVulkanFunctions    = &functions;
    VmaAllocator   allocator = nullptr;
    const VkResult result    = vmaCreateAllocator(&info, &allocator);
    if (result != VK_SUCCESS)
        return vk_failed("vmaCreateAllocator", vk::Result(result));
    d.allocator = vma_allocator(allocator);
    return true;
}

// The bindless set, its layout and the pipeline layout every pipeline
// shares. Its arrays start empty; write_bindless_dummies fills slot 0.
bool create_bindless_heap(gpu_device& d)
{
    bindless_heap& heap         = d.heap;
    heap.device                 = *d.device;
    heap.update_descriptor_sets = d.vk().vkUpdateDescriptorSets;

    vk::DescriptorSetLayoutBinding bindings[BINDLESS_ARRAY_COUNT]{};
    vk::DescriptorBindingFlags     flags[BINDLESS_ARRAY_COUNT]{};
    vk::DescriptorPoolSize         sizes[BINDLESS_ARRAY_COUNT]{};
    for (uint32_t i = 0; i < BINDLESS_ARRAY_COUNT; ++i) {
        const vk::DescriptorType type = vk::DescriptorType(BINDLESS_TYPES[i]);
        bindings[i]                   = {
            .binding         = i,
            .descriptorType  = type,
            .descriptorCount = BINDLESS_CAPACITY[i],
            .stageFlags      = vk::ShaderStageFlagBits::eAll,
        };
        // Written while command buffers that bind the set are recorded or in
        // flight (a texture made mid-frame), and only partly filled.
        flags[i] = vk::DescriptorBindingFlagBits::ePartiallyBound |
                   vk::DescriptorBindingFlagBits::eUpdateAfterBind |
                   vk::DescriptorBindingFlagBits::eUpdateUnusedWhilePending;
        sizes[i] = {type, BINDLESS_CAPACITY[i]};
        heap.slots[i].free.resize(BINDLESS_CAPACITY[i]);
    }
    const vk::DescriptorSetLayoutBindingFlagsCreateInfo binding_flags{
        .bindingCount  = BINDLESS_ARRAY_COUNT,
        .pBindingFlags = flags,
    };
    if (!vk_take(
            d.device.createDescriptorSetLayout({
                .pNext = &binding_flags,
                .flags =
                    vk::DescriptorSetLayoutCreateFlagBits::eUpdateAfterBindPool,
                .bindingCount = BINDLESS_ARRAY_COUNT,
                .pBindings    = bindings,
            }),
            heap.set_layout, "vkCreateDescriptorSetLayout (bindless)"))
        return false;
    if (!vk_take(
            d.device.createDescriptorPool({
                .flags   = vk::DescriptorPoolCreateFlagBits::eUpdateAfterBind,
                .maxSets = 1,
                .poolSizeCount = BINDLESS_ARRAY_COUNT,
                .pPoolSizes    = sizes,
            }),
            heap.pool, "vkCreateDescriptorPool (bindless)"))
        return false;

    const VkDescriptorSetLayout       layout = *heap.set_layout;
    const VkDescriptorSetAllocateInfo allocate{
        .sType              = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
        .descriptorPool     = *heap.pool,
        .descriptorSetCount = 1,
        .pSetLayouts        = &layout,
    };
    const VkResult allocated =
        d.vk().vkAllocateDescriptorSets(*d.device, &allocate, &heap.set);
    if (allocated != VK_SUCCESS)
        return vk_failed("vkAllocateDescriptorSets (bindless)",
                         vk::Result(allocated));
    set_debug_name(d, VK_OBJECT_TYPE_DESCRIPTOR_SET,
                   reinterpret_cast<uint64_t>(heap.set), "bindless heap");

    const vk::PushConstantRange push{
        .stageFlags = vk::ShaderStageFlagBits::eAll,
        .offset     = 0,
        .size       = sizeof(gpu_bindless_push),
    };
    const vk::DescriptorSetLayout set_layout = *heap.set_layout;
    return vk_take(d.device.createPipelineLayout({
                       .setLayoutCount         = 1,
                       .pSetLayouts            = &set_layout,
                       .pushConstantRangeCount = 1,
                       .pPushConstantRanges    = &push,
                   }),
                   heap.pipeline_layout, "vkCreatePipelineLayout (bindless)");
}

bool create_frame_slots(gpu_device& d)
{
    for (frame_slot& slot : d.frames) {
        const vk::CommandPoolCreateInfo pool_info{
            .flags            = vk::CommandPoolCreateFlagBits::eTransient,
            .queueFamilyIndex = d.queue_family,
        };
        if (!vk_take(d.device.createCommandPool(pool_info), slot.pool,
                     "vkCreateCommandPool"))
            return false;
        std::vector<vk::raii::CommandBuffer> buffers;
        if (!vk_take(d.device.allocateCommandBuffers({
                         .commandPool        = *slot.pool,
                         .level              = vk::CommandBufferLevel::ePrimary,
                         .commandBufferCount = 1,
                     }),
                     buffers, "vkAllocateCommandBuffers"))
            return false;
        slot.cmd = std::move(buffers[0]);

        if (!vk_take(d.device.createSemaphore({}), slot.image_acquired,
                     "vkCreateSemaphore"))
            return false;

        if (!vk_take(d.device.createQueryPool({
                         .queryType  = vk::QueryType::eTimestamp,
                         .queryCount = GPU_TIMESTAMP_QUERIES,
                     }),
                     slot.timestamps, "vkCreateQueryPool"))
            return false;

        // Read by shaders as a heap storage buffer (shared/shader_shared.h).
        slot.uniform_ring = make_vk_buffer(
            d, UNIFORM_RING_BYTES, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
            VMA_MEMORY_USAGE_AUTO,
            VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT |
                VMA_ALLOCATION_CREATE_MAPPED_BIT,
            "uniform ring");
        if (!slot.uniform_ring)
            return false;
        add_to_heap(d, *slot.uniform_ring);
        // The first block stays zero: what an unpushed uniform slot reads.
        std::memset(slot.uniform_ring->mapped, 0, UNIFORM_RING_ZERO_BYTES);
        slot.state.device      = &d;
        slot.state.render.cmd  = &slot.state;
        slot.state.compute.cmd = &slot.state;
        slot.state.copy.cmd    = &slot.state;
    }
    return true;
}

bool create_dummies(gpu_device& d)
{
    gpu_texture_desc desc{};
    desc.format        = VK_FORMAT_R8G8B8A8_UNORM;
    desc.usage         = GPU_TEXTUREUSAGE_SAMPLER;
    desc.name          = "dummy 2D";
    d.dummy_texture_2d = make_vk_texture(d, desc);
    desc.type          = gpu_texture_type::tex3d;
    desc.name          = "dummy 3D";
    d.dummy_texture_3d = make_vk_texture(d, desc);
    desc.usage         = GPU_TEXTUREUSAGE_STORAGE;
    desc.format        = VK_FORMAT_R16G16B16A16_SFLOAT;
    desc.name          = "dummy storage 3D";
    d.dummy_storage_3d = make_vk_texture(d, desc);
    desc.type          = gpu_texture_type::tex2d;
    desc.name          = "dummy storage 2D";
    d.dummy_storage_2d = make_vk_texture(d, desc);
    d.dummy_buffer     = make_vk_buffer(
        d, 256,
        VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
        VMA_MEMORY_USAGE_AUTO, 0, "dummy buffer");
    d.dummy_rw_buffer =
        make_vk_buffer(d, 256, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
                       VMA_MEMORY_USAGE_AUTO, 0, "dummy read-write buffer");
    if (!d.dummy_texture_2d || !d.dummy_texture_3d || !d.dummy_storage_2d ||
        !d.dummy_storage_3d || !d.dummy_buffer || !d.dummy_rw_buffer)
        return false;
    add_to_heap(d, *d.dummy_rw_buffer);
    // Zeroed, so an unbound read is a defined zero.
    immediate_submit(d, [&](VkCommandBuffer cmd) {
        d.vk().vkCmdFillBuffer(cmd, d.dummy_buffer->buffer, 0, VK_WHOLE_SIZE,
                               0);
    });
    return vk_take(d.device.createSampler({}), d.dummy_sampler,
                   "vkCreateSampler");
}

// Writes the dummies into slot 0 of every heap array, and remembers them for
// the slots bindless_remove frees later.
void write_bindless_dummies(gpu_device& d)
{
    static_assert(BINDLESS_ARRAY_COUNT == 6,
                  "a heap array was added: give it a dummy here");
    bindless_heap& heap                     = d.heap;
    heap.dummy_images[BINDLESS_TEXTURES_2D] = {VK_NULL_HANDLE,
                                               *d.dummy_texture_2d->view,
                                               d.dummy_texture_2d->rest_layout};
    heap.dummy_images[BINDLESS_TEXTURES_3D] = {VK_NULL_HANDLE,
                                               *d.dummy_texture_3d->view,
                                               d.dummy_texture_3d->rest_layout};
    heap.dummy_images[BINDLESS_SAMPLERS]    = {*d.dummy_sampler, VK_NULL_HANDLE,
                                               VK_IMAGE_LAYOUT_UNDEFINED};
    heap.dummy_images[BINDLESS_STORAGE_TEXTURES_2D] = {
        VK_NULL_HANDLE, *d.dummy_storage_2d->view, VK_IMAGE_LAYOUT_GENERAL};
    heap.dummy_images[BINDLESS_STORAGE_TEXTURES_3D] = {
        VK_NULL_HANDLE, *d.dummy_storage_3d->view, VK_IMAGE_LAYOUT_GENERAL};
    heap.dummy_buffer = {d.dummy_buffer->buffer, 0, VK_WHOLE_SIZE};

    VkWriteDescriptorSet writes[BINDLESS_ARRAY_COUNT]{};
    for (uint32_t i = 0; i < BINDLESS_ARRAY_COUNT; ++i) {
        const bool buffer =
            BINDLESS_TYPES[i] == VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        writes[i] = {
            .sType           = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
            .dstSet          = heap.set,
            .dstBinding      = i,
            .dstArrayElement = 0,
            .descriptorCount = 1,
            .descriptorType  = BINDLESS_TYPES[i],
            .pImageInfo      = buffer ? nullptr : &heap.dummy_images[i],
            .pBufferInfo     = buffer ? &heap.dummy_buffer : nullptr,
        };
    }
    d.vk().vkUpdateDescriptorSets(*d.device, BINDLESS_ARRAY_COUNT, writes, 0,
                                  nullptr);
}

// Reads back slot's timestamps from the last time it was submitted into
// device.gpu_frame. The GPU has finished that frame by now.
void read_back_timestamps(gpu_device& d, frame_slot& slot)
{
    if (slot.query_count < 2 || d.timestamp_mask == 0)
        return;
    uint64_t       ticks[GPU_TIMESTAMP_QUERIES]{};
    const VkResult result = d.vk().vkGetQueryPoolResults(
        *d.device, *slot.timestamps, 0, slot.query_count, sizeof(ticks), ticks,
        sizeof(uint64_t), VK_QUERY_RESULT_64_BIT);
    if (result != VK_SUCCESS)
        return;

    const double   ms_per_tick = d.timestamp_period_ns / 1.0e6;
    const uint64_t begin = ticks[GPU_FRAME_BEGIN_QUERY] & d.timestamp_mask;
    const auto     at    = [&](uint32_t query) {
        const uint64_t t = ticks[query] & d.timestamp_mask;
        return t >= begin ? static_cast<double>(t - begin) * ms_per_tick : 0.0;
    };

    profiler_frame& frame = d.gpu_frame;
    frame.index           = slot.frame_index;
    frame.duration_ms     = at(GPU_FRAME_END_QUERY);
    frame.zone_count      = slot.zone_count;
    frame.dropped         = 0;
    for (uint32_t i = 0; i < slot.zone_count; ++i) {
        const gpu_zone_record& zone = slot.zones[i];
        frame.zones[i] = {zone.name, zone.depth, 0, at(zone.begin_query),
                          at(zone.end_query)};
    }
    d.gpu_frame_ready = true;
}

}  // namespace

void wait_device_idle(gpu_device& device)
{
    if (auto waited = device.device.waitIdle(); !waited)
        vk_failed("vkDeviceWaitIdle", waited.error());
}

bool vk_failed(const char* what, vk::Result result)
{
    SDL_LogError(SDL_LOG_CATEGORY_GPU, "%s failed: %s", what,
                 vk::to_string(result).c_str());
    return false;
}

// ---- vulkan_backend: lifetime ---------------------------------------------------

std::optional<vulkan_backend> vulkan_backend::create(
    const window_config& config)
{
    // Before SDL_Init, so a failure below is reported through it too.
    SDL_SetLogOutputFunction(log_message_once, nullptr);

    vulkan_backend backend;
    // Gamepads too: platform/sdl_input opens them as they connect.
    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMEPAD)) {
        SDL_Log("SDL_Init failed: %s", SDL_GetError());
        return std::nullopt;
    }
    backend.m_owns_sdl = true;

    SDL_WindowFlags flags = SDL_WINDOW_VULKAN;
    if (config.hidden)
        flags |= SDL_WINDOW_HIDDEN;
    backend.m_window =
        SDL_CreateWindow(config.title.c_str(), static_cast<int>(config.width),
                         static_cast<int>(config.height), flags);
    if (!backend.m_window) {
        SDL_Log("SDL_CreateWindow failed: %s", SDL_GetError());
        return std::nullopt;
    }

    const auto get_instance_proc_addr =
        reinterpret_cast<PFN_vkGetInstanceProcAddr>(
            SDL_Vulkan_GetVkGetInstanceProcAddr());
    if (!get_instance_proc_addr) {
        SDL_Log("SDL_Vulkan_GetVkGetInstanceProcAddr failed: %s",
                SDL_GetError());
        return std::nullopt;
    }

    backend.m_device    = std::make_unique<gpu_device>(get_instance_proc_addr);
    gpu_device& d       = *backend.m_device;
    d.window            = backend.m_window;
    d.hidden            = config.hidden;
    d.requested_present = config.present;

    if (!create_instance(d, config))
        return std::nullopt;

    // Hidden runs render offscreen: no surface, no swapchain, nothing that
    // can block on a window the compositor never shows.
    if (!config.hidden) {
        VkSurfaceKHR surface = VK_NULL_HANDLE;
        if (!SDL_Vulkan_CreateSurface(backend.m_window, *d.instance, nullptr,
                                      &surface)) {
            SDL_Log("SDL_Vulkan_CreateSurface failed: %s", SDL_GetError());
            return std::nullopt;
        }
        d.surface = vk::raii::SurfaceKHR(d.instance, surface);
    }

    if (!create_device(d) || !create_allocator(d))
        return std::nullopt;

    const std::vector<uint8_t> cached = read_file_bytes(pipeline_cache_path());
    if (!vk_take(d.device.createPipelineCache({
                     .initialDataSize = cached.size(),
                     .pInitialData = cached.empty() ? nullptr : cached.data(),
                 }),
                 d.pipeline_cache, "vkCreatePipelineCache"))
        return std::nullopt;

    const vk::SemaphoreTypeCreateInfo timeline_type{
        .semaphoreType = vk::SemaphoreType::eTimeline,
        .initialValue  = 0,
    };
    if (!vk_take(d.device.createSemaphore({.pNext = &timeline_type}),
                 d.timeline, "vkCreateSemaphore (timeline)"))
        return std::nullopt;

    if (!vk_take(
            d.device.createCommandPool({
                .flags = vk::CommandPoolCreateFlagBits::eResetCommandBuffer,
                .queueFamilyIndex = d.queue_family,
            }),
            d.immediate_pool, "vkCreateCommandPool"))
        return std::nullopt;
    std::vector<vk::raii::CommandBuffer> immediate;
    if (!vk_take(d.device.allocateCommandBuffers({
                     .commandPool        = *d.immediate_pool,
                     .level              = vk::CommandBufferLevel::ePrimary,
                     .commandBufferCount = 1,
                 }),
                 immediate, "vkAllocateCommandBuffers"))
        return std::nullopt;
    d.immediate_cmd = std::move(immediate[0]);
    if (!vk_take(d.device.createFence({}), d.immediate_fence, "vkCreateFence"))
        return std::nullopt;

    if (!create_bindless_heap(d) || !create_frame_slots(d) ||
        !create_dummies(d))
        return std::nullopt;
    write_bindless_dummies(d);

    d.compiler.reset(create_shader_compiler());
    if (!d.compiler)
        return std::nullopt;

    if (*d.surface && !create_swapchain(d))
        d.swapchain_dirty = true;  // minimized at startup: try each frame

    return backend;
}

vulkan_backend::vulkan_backend(vulkan_backend&& other) noexcept
    : m_owns_sdl(std::exchange(other.m_owns_sdl, false)),
      m_window(std::exchange(other.m_window, nullptr)),
      m_device(std::move(other.m_device))
{}

// Only std::bad_alloc (from saving the pipeline cache) can escape release();
// the engine uses no exceptions, so that ends the process either way.
// NOLINTNEXTLINE(bugprone-exception-escape)
vulkan_backend& vulkan_backend::operator=(vulkan_backend&& other) noexcept
{
    if (this != &other) {
        release();
        m_owns_sdl = std::exchange(other.m_owns_sdl, false);
        m_window   = std::exchange(other.m_window, nullptr);
        m_device   = std::move(other.m_device);
    }
    return *this;
}

// NOLINTNEXTLINE(bugprone-exception-escape): see operator= above.
vulkan_backend::~vulkan_backend()
{
    release();
}

void vulkan_backend::release()
{
    if (m_device) {
        gpu_device& d = *m_device;
        if (*d.device) {
            wait_device_idle(d);
            collect_retired(d, true);
            // Saved so the next start builds pipelines from the driver's
            // cache instead of from scratch.
            if (*d.pipeline_cache) {
                if (auto data = d.pipeline_cache.getData();
                    data && !data->empty()) {
                    std::error_code error;
                    std::filesystem::create_directories(get_shader_cache_dir(),
                                                        error);
                    std::ofstream file(pipeline_cache_path(), std::ios::binary);
                    file.write(reinterpret_cast<const char*>(data->data()),
                               static_cast<std::streamsize>(data->size()));
                }
            }
        }
        // Members go in reverse declaration order: swapchain and frames,
        // then caches and dummies, then the allocator, device and instance.
        m_device.reset();
    }
    if (m_window)
        SDL_DestroyWindow(m_window);
    if (m_owns_sdl)
        SDL_Quit();
    m_owns_sdl = false;
    m_window   = nullptr;
}

const char* vulkan_backend::get_device_driver() const
{
    return m_device->driver_name.c_str();
}

uint32_t vulkan_backend::validation_error_count() const
{
    return m_device->validation_errors.load();
}

void gpu_wait_idle(gpu_device* device)
{
    if (device && *device->device)
        wait_device_idle(*device);
}

void vulkan_backend::wait_idle()
{
    wait_device_idle(*m_device);
    collect_retired(*m_device, true);
}

void vulkan_backend::get_window_size_in_pixels(int* width, int* height) const
{
    SDL_GetWindowSizeInPixels(m_window, width, height);
}

void vulkan_backend::set_relative_mouse_mode(bool enabled)
{
    SDL_SetWindowRelativeMouseMode(m_window, enabled);
}

VkFormat vulkan_backend::get_swapchain_texture_format() const
{
    return m_device->swapchain_format;
}

uint32_t vulkan_backend::shaders_compiled() const
{
    return m_device->shaders_compiled;
}

uint32_t vulkan_backend::shaders_cached() const
{
    return m_device->shaders_cached;
}

uint32_t vulkan_backend::swapchain_image_count() const
{
    return static_cast<uint32_t>(m_device->swapchain_images.size());
}

present_mode vulkan_backend::current_present_mode() const
{
    return m_device->active_present;
}

const gpu_frame_stats& vulkan_backend::last_frame_stats() const
{
    return m_device->last_stats;
}

bool vulkan_backend::take_gpu_frame(profiler_frame& out)
{
    if (!m_device->gpu_frame_ready)
        return false;
    out                       = m_device->gpu_frame;
    m_device->gpu_frame_ready = false;
    return true;
}

gpu_memory_stats vulkan_backend::memory_stats() const
{
    gpu_memory_stats                        stats{};
    const VkPhysicalDeviceMemoryProperties* props = nullptr;
    vmaGetMemoryProperties(m_device->allocator.get(), &props);
    VmaBudget budgets[VK_MAX_MEMORY_HEAPS]{};
    vmaGetHeapBudgets(m_device->allocator.get(), budgets);
    stats.heap_count = std::min(props->memoryHeapCount, GPU_MAX_MEMORY_HEAPS);
    for (uint32_t i = 0; i < stats.heap_count; ++i) {
        stats.heaps[i] = {
            budgets[i].usage, budgets[i].budget, props->memoryHeaps[i].size,
            (props->memoryHeaps[i].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT) !=
                0};
        stats.allocation_count += budgets[i].statistics.allocationCount;
        stats.allocated_bytes += budgets[i].statistics.allocationBytes;
    }
    return stats;
}

// ---- Swapchain -----------------------------------------------------------------

bool create_swapchain(gpu_device& d)
{
    wait_device_idle(d);

    int width = 0, height = 0;
    SDL_GetWindowSizeInPixels(d.window, &width, &height);
    const VkPhysicalDevice physical = *d.physical;
    const auto&            ivk      = *d.physical.getDispatcher();

    VkSurfaceCapabilitiesKHR caps{.currentTransform =
                                      VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR};
    ivk.vkGetPhysicalDeviceSurfaceCapabilitiesKHR(physical, *d.surface, &caps);
    VkExtent2D extent = caps.currentExtent;
    if (extent.width == UINT32_MAX) {
        extent.width =
            std::clamp(static_cast<uint32_t>(width), caps.minImageExtent.width,
                       caps.maxImageExtent.width);
        extent.height =
            std::clamp(static_cast<uint32_t>(height),
                       caps.minImageExtent.height, caps.maxImageExtent.height);
    }
    if (extent.width == 0 || extent.height == 0) {
        d.swapchain_dirty = true;
        return false;
    }

    // UNORM, never _SRGB: post/post.hlsl encodes sRGB itself.
    uint32_t format_count = 0;
    ivk.vkGetPhysicalDeviceSurfaceFormatsKHR(physical, *d.surface,
                                             &format_count, nullptr);
    std::vector<VkSurfaceFormatKHR> formats(format_count);
    ivk.vkGetPhysicalDeviceSurfaceFormatsKHR(physical, *d.surface,
                                             &format_count, formats.data());
    VkSurfaceFormatKHR chosen =
        formats.empty() ? VkSurfaceFormatKHR{VK_FORMAT_B8G8R8A8_UNORM,
                                             VK_COLOR_SPACE_SRGB_NONLINEAR_KHR}
                        : formats[0];
    for (const VkSurfaceFormatKHR& f : formats) {
        if ((f.format == VK_FORMAT_B8G8R8A8_UNORM ||
             f.format == VK_FORMAT_R8G8B8A8_UNORM) &&
            f.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR) {
            chosen = f;
            break;
        }
    }
    if (chosen.format == VK_FORMAT_B8G8R8A8_SRGB ||
        chosen.format == VK_FORMAT_R8G8B8A8_SRGB)
        SDL_LogWarn(SDL_LOG_CATEGORY_GPU,
                    "vulkan: only an sRGB swapchain; output is encoded twice");

    uint32_t mode_count = 0;
    ivk.vkGetPhysicalDeviceSurfacePresentModesKHR(physical, *d.surface,
                                                  &mode_count, nullptr);
    std::vector<VkPresentModeKHR> modes(mode_count);
    ivk.vkGetPhysicalDeviceSurfacePresentModesKHR(physical, *d.surface,
                                                  &mode_count, modes.data());
    const auto offered = [&](VkPresentModeKHR mode) {
        return std::find(modes.begin(), modes.end(), mode) != modes.end();
    };
    VkPresentModeKHR mode = VK_PRESENT_MODE_FIFO_KHR;
    d.active_present      = present_mode::vsync;
    if (d.requested_present == present_mode::mailbox &&
        offered(VK_PRESENT_MODE_MAILBOX_KHR)) {
        mode             = VK_PRESENT_MODE_MAILBOX_KHR;
        d.active_present = present_mode::mailbox;
    } else if (d.requested_present == present_mode::immediate &&
               offered(VK_PRESENT_MODE_IMMEDIATE_KHR)) {
        mode             = VK_PRESENT_MODE_IMMEDIATE_KHR;
        d.active_present = present_mode::immediate;
    }

    uint32_t image_count = std::max(caps.minImageCount + 1, 2u);
    if (caps.maxImageCount > 0)
        image_count = std::min(image_count, caps.maxImageCount);

    const vk::SwapchainCreateInfoKHR info{
        .surface          = *d.surface,
        .minImageCount    = image_count,
        .imageFormat      = vk::Format(chosen.format),
        .imageColorSpace  = vk::ColorSpaceKHR(chosen.colorSpace),
        .imageExtent      = vk::Extent2D(extent.width, extent.height),
        .imageArrayLayers = 1,
        .imageUsage       = vk::ImageUsageFlagBits::eColorAttachment |
                            vk::ImageUsageFlagBits::eTransferDst,
        .imageSharingMode = vk::SharingMode::eExclusive,
        .preTransform = vk::SurfaceTransformFlagBitsKHR(caps.currentTransform),
        .compositeAlpha = vk::CompositeAlphaFlagBitsKHR::eOpaque,
        .presentMode    = vk::PresentModeKHR(mode),
        .clipped        = VK_TRUE,
        .oldSwapchain   = *d.swapchain,
    };
    vk::raii::SwapchainKHR swapchain{nullptr};
    if (!vk_take(d.device.createSwapchainKHR(info), swapchain,
                 "vkCreateSwapchainKHR")) {
        d.swapchain_dirty = true;
        return false;
    }
    // The old one is retired only now: it was oldSwapchain above.
    d.swapchain_images.clear();
    d.render_finished.clear();
    d.swapchain = std::move(swapchain);

    std::vector<vk::Image> images;
    if (!vk_take(d.swapchain.getImages(), images, "vkGetSwapchainImagesKHR"))
        return false;
    for (const vk::Image& image : images) {
        auto texture         = std::make_unique<vk_texture>();
        texture->image       = image;
        texture->format      = chosen.format;
        texture->width       = extent.width;
        texture->height      = extent.height;
        texture->usage       = GPU_TEXTUREUSAGE_COLOR_TARGET;
        texture->rest_layout = VK_IMAGE_LAYOUT_ATTACHMENT_OPTIMAL;
        if (!vk_take(d.device.createImageView({
                         .image            = image,
                         .viewType         = vk::ImageViewType::e2D,
                         .format           = vk::Format(chosen.format),
                         .subresourceRange = {vk::ImageAspectFlagBits::eColor,
                                              0, 1, 0, 1},
                     }),
                     texture->view, "vkCreateImageView (swapchain)"))
            return false;
        d.swapchain_images.push_back(std::move(texture));

        vk::raii::Semaphore semaphore{nullptr};
        if (!vk_take(d.device.createSemaphore({}), semaphore,
                     "vkCreateSemaphore"))
            return false;
        d.render_finished.push_back(std::move(semaphore));
    }
    d.swapchain_format = chosen.format;
    d.swapchain_extent = extent;
    d.swapchain_dirty  = false;
    return true;
}

// ---- Frames --------------------------------------------------------------------

vk_command_buffer* vulkan_backend::acquire_command_buffer()
{
    gpu_device& d    = *m_device;
    frame_slot& slot = d.frames[d.frame_slot_index];

    if (slot.submitted_value > 0) {
        const vk::Semaphore         timeline = *d.timeline;
        const vk::SemaphoreWaitInfo wait{
            .semaphoreCount = 1,
            .pSemaphores    = &timeline,
            .pValues        = &slot.submitted_value,
        };
        const vk::Result waited = d.device.waitSemaphores(wait, UINT64_MAX);
        if (waited != vk::Result::eSuccess) {
            vk_failed("vkWaitSemaphores", waited);
            return nullptr;
        }
        read_back_timestamps(d, slot);
    }
    collect_retired(d, false);

    const auto& vk = d.vk();
    vk.vkResetCommandPool(*d.device, *slot.pool, 0);
    slot.uniform_cursor = UNIFORM_RING_ZERO_BYTES;
    slot.zone_count     = 0;
    slot.query_count    = 2;
    slot.frame_index    = d.frame_index++;

    vk_command_buffer& state       = slot.state;
    const auto         keep_device = state.device;
    state                          = {};
    state.device                   = keep_device;
    state.render.cmd               = &state;
    state.compute.cmd              = &state;
    state.copy.cmd                 = &state;
    state.cmd                      = *slot.cmd;
    state.recording                = true;

    const VkCommandBufferBeginInfo begin{
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
        .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT,
    };
    vk.vkBeginCommandBuffer(state.cmd, &begin);
    vk.vkCmdResetQueryPool(state.cmd, *slot.timestamps, 0,
                           GPU_TIMESTAMP_QUERIES);
    vk.vkCmdWriteTimestamp2(state.cmd, VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT,
                            *slot.timestamps, GPU_FRAME_BEGIN_QUERY);
    d.recording = &state;
    return &state;
}

bool vulkan_backend::wait_and_acquire_swapchain_texture(vk_command_buffer* cmd,
                                                        vk_texture** texture,
                                                        uint32_t*    width,
                                                        uint32_t*    height)
{
    gpu_device& d = *m_device;
    *texture      = nullptr;
    int window_w = 0, window_h = 0;
    SDL_GetWindowSizeInPixels(m_window, &window_w, &window_h);
    *width  = static_cast<uint32_t>(std::max(window_w, 0));
    *height = static_cast<uint32_t>(std::max(window_h, 0));
    if (!*d.surface)
        return true;

    // A resize the swapchain has not caught up with yet: rebuild it first.
    if (*d.swapchain && (d.swapchain_extent.width != *width ||
                         d.swapchain_extent.height != *height))
        d.swapchain_dirty = true;
    if (d.swapchain_dirty &&
        (*width == 0 || *height == 0 || !create_swapchain(d)))
        return true;  // minimized: nothing to show this frame

    frame_slot&    slot   = d.frames[d.frame_slot_index];
    uint32_t       index  = 0;
    const VkResult result = d.vk().vkAcquireNextImageKHR(
        *d.device, *d.swapchain, UINT64_MAX, *slot.image_acquired,
        VK_NULL_HANDLE, &index);
    if (result == VK_ERROR_OUT_OF_DATE_KHR) {
        d.swapchain_dirty = true;
        return true;
    }
    if (result != VK_SUCCESS && result != VK_SUBOPTIMAL_KHR)
        return vk_failed("vkAcquireNextImageKHR", vk::Result(result));
    if (result == VK_SUBOPTIMAL_KHR)
        d.swapchain_dirty = true;

    vk_texture& image = *d.swapchain_images[index];
    // Last frame's contents are gone. The first barrier on it waits on the
    // acquire semaphore, which the submit waits on at this stage.
    image.layout           = VK_IMAGE_LAYOUT_UNDEFINED;
    image.stages           = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
    image.access           = VK_ACCESS_2_NONE;
    cmd->swapchain_texture = &image;
    cmd->image_index       = index;
    *texture               = &image;
    *width                 = d.swapchain_extent.width;
    *height                = d.swapchain_extent.height;
    return true;
}

namespace {

// Closes the frame's command buffer and submits it, signalling the
// timeline; presents when it drew into a swapchain image.
bool submit_frame(gpu_device& d, vk_command_buffer* cmd)
{
    frame_slot& slot = d.frames[d.frame_slot_index];
    const auto& vk   = d.vk();

    if (cmd->swapchain_texture)
        prepare_present(d, *cmd);
    vk.vkCmdWriteTimestamp2(cmd->cmd, VK_PIPELINE_STAGE_2_BOTTOM_OF_PIPE_BIT,
                            *slot.timestamps, GPU_FRAME_END_QUERY);
    vk.vkEndCommandBuffer(cmd->cmd);
    cmd->recording = false;
    d.recording    = nullptr;

    const uint64_t              value = ++d.timeline_value;
    const VkSemaphoreSubmitInfo wait{
        .sType     = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO,
        .semaphore = *slot.image_acquired,
        // The swapchain image is only ever a color target.
        .stageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
    };
    VkSemaphoreSubmitInfo signals[2] = {
        {
            .sType     = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO,
            .semaphore = *d.timeline,
            .value     = value,
            .stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
        },
        {},
    };
    uint32_t signal_count = 1;
    if (cmd->swapchain_texture) {
        signals[1] = {
            .sType     = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO,
            .semaphore = *d.render_finished[cmd->image_index],
            .stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
        };
        signal_count = 2;
    }
    const VkCommandBufferSubmitInfo buffer{
        .sType         = VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO,
        .commandBuffer = cmd->cmd,
    };
    const VkSubmitInfo2 submit{
        .sType                    = VK_STRUCTURE_TYPE_SUBMIT_INFO_2,
        .waitSemaphoreInfoCount   = cmd->swapchain_texture ? 1u : 0u,
        .pWaitSemaphoreInfos      = &wait,
        .commandBufferInfoCount   = 1,
        .pCommandBufferInfos      = &buffer,
        .signalSemaphoreInfoCount = signal_count,
        .pSignalSemaphoreInfos    = signals,
    };
    const VkResult submitted =
        vk.vkQueueSubmit2(*d.queue, 1, &submit, VK_NULL_HANDLE);
    slot.submitted_value = value;
    d.last_stats         = cmd->stats;
    d.frame_slot_index   = (d.frame_slot_index + 1) % GPU_FRAMES_IN_FLIGHT;
    if (submitted != VK_SUCCESS)
        return vk_failed("vkQueueSubmit2", vk::Result(submitted));

    if (cmd->swapchain_texture) {
        const VkSemaphore      finished  = *d.render_finished[cmd->image_index];
        const VkSwapchainKHR   swapchain = *d.swapchain;
        const VkPresentInfoKHR present{
            .sType              = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR,
            .waitSemaphoreCount = 1,
            .pWaitSemaphores    = &finished,
            .swapchainCount     = 1,
            .pSwapchains        = &swapchain,
            .pImageIndices      = &cmd->image_index,
        };
        const VkResult presented = vk.vkQueuePresentKHR(*d.queue, &present);
        if (presented == VK_ERROR_OUT_OF_DATE_KHR ||
            presented == VK_SUBOPTIMAL_KHR)
            d.swapchain_dirty = true;
        else if (presented != VK_SUCCESS)
            vk_failed("vkQueuePresentKHR", vk::Result(presented));
    }
    return true;
}

}  // namespace

bool vulkan_backend::submit_command_buffer(vk_command_buffer* cmd)
{
    return submit_frame(*m_device, cmd);
}

bool vulkan_backend::submit_command_buffer_and_wait(vk_command_buffer* cmd)
{
    if (!submit_frame(*m_device, cmd))
        return false;
    const vk::Semaphore         timeline = *m_device->timeline;
    const vk::SemaphoreWaitInfo wait{
        .semaphoreCount = 1,
        .pSemaphores    = &timeline,
        .pValues        = &m_device->timeline_value,
    };
    return m_device->device.waitSemaphores(wait, UINT64_MAX) ==
           vk::Result::eSuccess;
}

void vulkan_backend::cancel_command_buffer(vk_command_buffer* cmd)
{
    submit_frame(*m_device, cmd);
}

// ---- Deferred destruction --------------------------------------------------------

void retire_raw(gpu_device& d, void* object, void (*destroy)(void*))
{
    if (d.retired_count >= MAX_RETIRED_OBJECTS) {
        // Thousands released between two frames: wait once and free them all.
        wait_device_idle(d);
        collect_retired(d, true);
    }
    // The frame being recorded may still use it; otherwise the last one
    // submitted is the newest that can.
    const uint64_t value         = d.timeline_value + (d.recording ? 1 : 0);
    d.retired[d.retired_count++] = {value, object, destroy};
}

void collect_retired(gpu_device& d, bool all)
{
    uint64_t completed = UINT64_MAX;
    if (!all) {
        auto value = d.timeline.getCounterValue();
        completed  = value ? *value : 0;
    }
    uint32_t kept = 0;
    for (uint32_t i = 0; i < d.retired_count; ++i) {
        retired_object& r = d.retired[i];
        if (r.value <= completed)
            r.destroy(r.object);
        else
            d.retired[kept++] = r;
    }
    d.retired_count = kept;
}

void gpu_release_buffer(gpu_device* device, vk_buffer* buffer)
{
    retire(*device, buffer);
}
void gpu_release_texture(gpu_device* device, vk_texture* texture)
{
    retire(*device, texture);
}
void gpu_release_sampler(gpu_device* device, vk_sampler* sampler)
{
    retire(*device, sampler);
}
void gpu_release_shader(gpu_device* device, vk_shader* shader)
{
    retire(*device, shader);
}
void gpu_release_graphics_pipeline(gpu_device*           device,
                                   vk_graphics_pipeline* pipeline)
{
    retire(*device, pipeline);
}
void gpu_release_compute_pipeline(gpu_device*          device,
                                  vk_compute_pipeline* pipeline)
{
    retire(*device, pipeline);
}

// ---- Immediate submits -------------------------------------------------------

namespace {

// Every write before it made visible to every access after it.
void full_barrier(gpu_device& d, VkCommandBuffer cmd)
{
    const VkMemoryBarrier2 barrier{
        .sType         = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2,
        .srcStageMask  = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
        .srcAccessMask = VK_ACCESS_2_MEMORY_WRITE_BIT,
        .dstStageMask  = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
        .dstAccessMask =
            VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT,
    };
    const VkDependencyInfo dependency{
        .sType              = VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
        .memoryBarrierCount = 1,
        .pMemoryBarriers    = &barrier,
    };
    d.vk().vkCmdPipelineBarrier2(cmd, &dependency);
}

}  // namespace

bool immediate_begin(gpu_device& d, VkCommandBuffer& cmd)
{
    const auto& vk = d.vk();
    cmd            = *d.immediate_cmd;
    vk.vkResetCommandBuffer(cmd, 0);
    const VkCommandBufferBeginInfo begin{
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
        .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT,
    };
    vk.vkBeginCommandBuffer(cmd, &begin);
    // Ordered after everything already submitted, whatever it touched.
    full_barrier(d, cmd);
    return true;
}

bool immediate_end(gpu_device& d)
{
    const auto&           vk  = d.vk();
    const VkCommandBuffer cmd = *d.immediate_cmd;
    // And everything submitted later is ordered after it, so what it wrote
    // needs no barrier in the frame's per-resource tracking.
    full_barrier(d, cmd);
    vk.vkEndCommandBuffer(cmd);
    const VkCommandBufferSubmitInfo buffer{
        .sType         = VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO,
        .commandBuffer = cmd,
    };
    const VkSubmitInfo2 submit{
        .sType                  = VK_STRUCTURE_TYPE_SUBMIT_INFO_2,
        .commandBufferInfoCount = 1,
        .pCommandBufferInfos    = &buffer,
    };
    const VkFence  fence  = *d.immediate_fence;
    const VkResult result = vk.vkQueueSubmit2(*d.queue, 1, &submit, fence);
    if (result != VK_SUCCESS)
        return vk_failed("vkQueueSubmit2 (immediate)", vk::Result(result));
    vk.vkWaitForFences(*d.device, 1, &fence, VK_TRUE, UINT64_MAX);
    vk.vkResetFences(*d.device, 1, &fence);
    return true;
}

void set_debug_name(gpu_device& d, VkObjectType type, uint64_t handle,
                    const char* name)
{
    if (!d.debug_utils || !name || !d.vk().vkSetDebugUtilsObjectNameEXT)
        return;
    const VkDebugUtilsObjectNameInfoEXT info{
        .sType        = VK_STRUCTURE_TYPE_DEBUG_UTILS_OBJECT_NAME_INFO_EXT,
        .objectType   = type,
        .objectHandle = handle,
        .pObjectName  = name,
    };
    d.vk().vkSetDebugUtilsObjectNameEXT(*d.device, &info);
}

}  // namespace lumi
