// Compares this GPU with what the desktop runtime's ray query shaders ask for, for the port of that runtime.
#include "full_remix_check.h"

#include <vulkan/vulkan.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <vector>

namespace {

// From the SPIR-V of the desktop runtime's compute shaders, and from its tables of 64K buffers and textures.
constexpr uint32_t kStorageImages = 15, kAccelerationStructures = 3, kPassBuffers = 23, kPassImages = 28, kBindlessTable = 64 * 1024, kBindlessSamplers = 2048;

}

std::string remixplus::fullRemixReport() {
  VkApplicationInfo app{ VK_STRUCTURE_TYPE_APPLICATION_INFO };
  app.apiVersion = VK_API_VERSION_1_2;
  VkInstanceCreateInfo info{ VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO };
  info.pApplicationInfo = &app;
  VkInstance instance = VK_NULL_HANDLE;
  if (vkCreateInstance(&info, nullptr, &instance) != VK_SUCCESS) {
    return "full Remix: no Vulkan 1.2\n";
  }
  uint32_t count = 1;
  VkPhysicalDevice gpu = VK_NULL_HANDLE;
  vkEnumeratePhysicalDevices(instance, &count, &gpu);
  VkPhysicalDeviceProperties basic{};
  if (gpu) {
    vkGetPhysicalDeviceProperties(gpu, &basic);
  }
  if (!gpu || basic.apiVersion < VK_API_VERSION_1_2) {
    vkDestroyInstance(instance, nullptr);
    return "full Remix: no Vulkan 1.2\n";
  }

  vkEnumerateDeviceExtensionProperties(gpu, nullptr, &count, nullptr);
  std::vector<VkExtensionProperties> extensions(count);
  vkEnumerateDeviceExtensionProperties(gpu, nullptr, &count, extensions.data());
  auto has = [&](const char* name) { return std::any_of(extensions.begin(), extensions.end(), [&](const VkExtensionProperties& e) { return !std::strcmp(e.extensionName, name); }); };
  const bool rayQueryExtension = has("VK_KHR_ray_query"), accelerationExtension = has("VK_KHR_acceleration_structure");

  VkPhysicalDeviceRayQueryFeaturesKHR rayQuery{ VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_QUERY_FEATURES_KHR };
  VkPhysicalDeviceVulkan12Features v12{ VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES, rayQueryExtension ? &rayQuery : nullptr };
  VkPhysicalDeviceVulkan11Features v11{ VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES, &v12 };
  VkPhysicalDeviceFeatures2 features{ VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &v11 };
  vkGetPhysicalDeviceFeatures2(gpu, &features);
  VkPhysicalDeviceAccelerationStructurePropertiesKHR acceleration{ VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_PROPERTIES_KHR };
  VkPhysicalDeviceVulkan12Properties p12{ VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_PROPERTIES, accelerationExtension ? &acceleration : nullptr };
  VkPhysicalDeviceVulkan11Properties p11{ VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_PROPERTIES, &p12 };
  VkPhysicalDeviceProperties2 properties{ VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, &p11 };
  vkGetPhysicalDeviceProperties2(gpu, &properties);
  VkPhysicalDeviceMemoryProperties memory{};
  vkGetPhysicalDeviceMemoryProperties(gpu, &memory);
  const VkPhysicalDeviceLimits& l = properties.properties.limits;
  const VkPhysicalDeviceFeatures& f = features.features;

  std::string missing;
  auto need = [&](bool ok, const char* name) { if (!ok) { missing += missing.empty() ? "" : ", "; missing += name; } };
  need(rayQuery.rayQuery, "rayQuery");
  need(f.shaderInt16, "shaderInt16");
  need(v12.shaderInt8, "shaderInt8");
  need(v12.shaderFloat16, "shaderFloat16");
  need(v11.storageBuffer16BitAccess, "storageBuffer16BitAccess");
  need(v12.storageBuffer8BitAccess, "storageBuffer8BitAccess");
  need(v12.scalarBlockLayout, "scalarBlockLayout");
  need(v12.runtimeDescriptorArray, "runtimeDescriptorArray");
  need(v12.descriptorBindingPartiallyBound, "descriptorBindingPartiallyBound");
  need(v12.shaderSampledImageArrayNonUniformIndexing, "shaderSampledImageArrayNonUniformIndexing");
  need(v12.shaderStorageBufferArrayNonUniformIndexing, "shaderStorageBufferArrayNonUniformIndexing");
  need(v12.bufferDeviceAddress, "bufferDeviceAddress");
  need(v12.hostQueryReset, "hostQueryReset");
  need(f.shaderStorageImageExtendedFormats, "shaderStorageImageExtendedFormats");
  need(f.shaderStorageImageReadWithoutFormat, "shaderStorageImageReadWithoutFormat");
  need(f.shaderStorageImageWriteWithoutFormat, "shaderStorageImageWriteWithoutFormat");
  need((p11.subgroupSupportedStages & VK_SHADER_STAGE_COMPUTE_BIT) && (p11.subgroupSupportedOperations & VK_SUBGROUP_FEATURE_BALLOT_BIT), "subgroup ballot");
  need(p11.subgroupSupportedOperations & VK_SUBGROUP_FEATURE_ARITHMETIC_BIT, "subgroup arithmetic");
  need(p11.subgroupSupportedOperations & VK_SUBGROUP_FEATURE_VOTE_BIT, "subgroup vote");
  need(l.maxPerStageDescriptorStorageImages >= kStorageImages, "storage images");
  need(acceleration.maxPerStageDescriptorAccelerationStructures >= kAccelerationStructures, "acceleration structures");
  need(l.maxPerStageDescriptorStorageBuffers >= kPassBuffers + 3 * kBindlessTable, "buffer table");
  need(l.maxPerStageDescriptorSampledImages >= kPassImages + kBindlessTable, "texture table");
  need(l.maxPerStageDescriptorSamplers >= kBindlessSamplers, "sampler table");
  need(l.maxBoundDescriptorSets >= 5, "descriptor sets");

  uint64_t largest = 0;
  for (uint32_t i = 0; i < memory.memoryHeapCount; ++i) {
    largest = std::max<uint64_t>(largest, memory.memoryHeaps[i].size);
  }
  char limits[1024];
  std::snprintf(limits, sizeof(limits),
    "full Remix optional: shaderInt64 %u, robustness2 %d, BC textures %u, ray pipeline %d, geometry shader %u, opacity micromap %d, dual source blend %u\n"
    "full Remix limits: Vulkan %u.%u.%u, driver 0x%X, storage images %u, sampled images %u, storage buffers %u, samplers %u, resources %u, sets %u, push constants %u, "
    "after bind %u/%u/%u, acceleration structures %u, subgroup %u ops 0x%X, buffer range %u, memory %llu MB\n",
    f.shaderInt64, has("VK_EXT_robustness2"), f.textureCompressionBC, has("VK_KHR_ray_tracing_pipeline"), f.geometryShader, has("VK_EXT_opacity_micromap"), f.dualSrcBlend,
    VK_VERSION_MAJOR(basic.apiVersion), VK_VERSION_MINOR(basic.apiVersion), VK_VERSION_PATCH(basic.apiVersion), basic.driverVersion, l.maxPerStageDescriptorStorageImages, l.maxPerStageDescriptorSampledImages,
    l.maxPerStageDescriptorStorageBuffers, l.maxPerStageDescriptorSamplers, l.maxPerStageResources, l.maxBoundDescriptorSets, l.maxPushConstantsSize, p12.maxPerStageDescriptorUpdateAfterBindSampledImages,
    p12.maxPerStageDescriptorUpdateAfterBindStorageBuffers, p12.maxPerStageUpdateAfterBindResources, acceleration.maxPerStageDescriptorAccelerationStructures, p11.subgroupSize, p11.subgroupSupportedOperations,
    l.maxStorageBufferRange, static_cast<unsigned long long>(largest >> 20));
  vkDestroyInstance(instance, nullptr);
  return "full Remix lacks: " + (missing.empty() ? std::string("nothing") : missing) + "\n" + limits;
}
