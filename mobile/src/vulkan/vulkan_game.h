// Watches the Vulkan calls of a game. vulkan_layer.c hands them over.
#pragma once
#include <vulkan/vulkan.h>

#ifdef __cplusplus
extern "C" {
#endif
struct RemixVulkanDevice { VkInstance instance; VkPhysicalDevice gpu; VkDevice device; PFN_vkGetInstanceProcAddr instanceProc; PFN_vkGetDeviceProcAddr deviceProc; const VkDeviceCreateInfo* info; VkResult (VKAPI_PTR* setLoaderData)(VkDevice device, void* object); };   // setLoaderData: for command buffers that the wrapper makes itself
__attribute__((visibility("default"))) void remixVulkanDevice(const struct RemixVulkanDevice* device);
__attribute__((visibility("default"))) void remixVulkanDeviceGone(VkDevice device);
// The wrapper's version of a device function, or null for one that it leaves alone.
__attribute__((visibility("default"))) PFN_vkVoidFunction remixVulkanProc(const char* name);
// The same for a game that calls libvulkan.so directly: real is called for a device that remixVulkanDevice() was never told about.
__attribute__((visibility("default"))) PFN_vkVoidFunction remixVulkanGuarded(const char* name, PFN_vkVoidFunction real);
// The names of all functions that remixVulkanProc() has a version of.
__attribute__((visibility("default"))) const char* const* remixVulkanNames(uint32_t* count);
// Whether a game that also has OpenGL ES may keep Vulkan (mobile.traceVulkan).
__attribute__((visibility("default"))) int remixVulkanWanted(void);
#ifdef __cplusplus
}
#endif
