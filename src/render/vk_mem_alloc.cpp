// VMA's implementation, compiled once. Excluded from lumi_render's
// precompiled header (CMakeLists.txt), which includes vk_mem_alloc.h without
// it. Vulkan entry points are handed over at allocator creation
// (vk_device.cpp): nothing links the loader statically.

#define VMA_IMPLEMENTATION
#define VMA_STATIC_VULKAN_FUNCTIONS 0
#define VMA_DYNAMIC_VULKAN_FUNCTIONS 1

#ifdef _MSC_VER
#pragma warning(push, 0)
#endif
#include <vma/vk_mem_alloc.h>
#ifdef _MSC_VER
#pragma warning(pop)
#endif
