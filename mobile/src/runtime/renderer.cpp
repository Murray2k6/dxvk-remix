#include "profile.h"
#include "renderer.h"
#include "recorder.h"
#include "shader_build.h"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <mutex>
#include <thread>
#ifdef __ANDROID__
#include <android/log.h>
#endif

namespace {
bool s_withoutHardware = false;            // the player chose so
const uint32_t kTraceSpv[] = {
#include "pathtrace.comp.inc"
};
const uint32_t kTemporalSpv[] = {
#include "temporal.comp.inc"
};
const uint32_t kAtrousSpv[] = {
#include "atrous.comp.inc"
};
const uint32_t kComposeSpv[] = {
#include "compose.comp.inc"
};
const uint32_t kBloomSpv[] = {
#include "bloom.comp.inc"
};
const uint32_t kDetailSpv[] = {
#include "detail.comp.inc"
};
const uint32_t kTraceTaggedSpv[] = {
#include "pathtrace_tagged.comp.inc"
};
const uint32_t kDebugSpv[] = {
#include "debug_tagged.comp.inc"
};
const uint32_t kDetailTaggedSpv[] = {
#include "detail_tagged.comp.inc"
};
// The same shaders for GPUs without ray tracing hardware: "soft" with storage images, "screen" with one buffer in their place.
const uint32_t kTraceSoftSpv[] = {
#include "pathtrace.soft.inc"
};
const uint32_t kTemporalSoftSpv[] = {
#include "temporal.soft.inc"
};
const uint32_t kAtrousSoftSpv[] = {
#include "atrous.soft.inc"
};
const uint32_t kComposeSoftSpv[] = {
#include "compose.soft.inc"
};
const uint32_t kBloomSoftSpv[] = {
#include "bloom.soft.inc"
};
const uint32_t kDetailSoftSpv[] = {
#include "detail.soft.inc"
};
const uint32_t kTraceTaggedSoftSpv[] = {
#include "pathtrace_tagged.soft.inc"
};
const uint32_t kDebugSoftSpv[] = {
#include "debug_tagged.soft.inc"
};
const uint32_t kDetailTaggedSoftSpv[] = {
#include "detail_tagged.soft.inc"
};
const uint32_t kTraceScreenSpv[] = {
#include "pathtrace.screen.inc"
};
const uint32_t kTemporalScreenSpv[] = {
#include "temporal.screen.inc"
};
const uint32_t kAtrousScreenSpv[] = {
#include "atrous.screen.inc"
};
const uint32_t kComposeScreenSpv[] = {
#include "compose.screen.inc"
};
const uint32_t kBloomScreenSpv[] = {
#include "bloom.screen.inc"
};
const uint32_t kDetailScreenSpv[] = {
#include "detail.screen.inc"
};
const uint32_t kTraceTaggedScreenSpv[] = {
#include "pathtrace_tagged.screen.inc"
};
const uint32_t kDebugScreenSpv[] = {
#include "debug_tagged.screen.inc"
};
const uint32_t kDetailTaggedScreenSpv[] = {
#include "detail_tagged.screen.inc"
};
const char* const kExtensions[] = { VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME, VK_KHR_RAY_QUERY_EXTENSION_NAME, VK_KHR_DEFERRED_HOST_OPERATIONS_EXTENSION_NAME };
constexpr uint32_t kStorageImages = 10;
constexpr VkDeviceSize kBlockSize = 16u << 20;
constexpr uint32_t kSkyMapSize = 256;
constexpr uint32_t kSoftTextures = 2048, kSoftTextureSize = 512, kSoftTriangles = 40000;   // triangles: how many get their tree per frame
constexpr VkDeviceSize kMeterBytes = 16;

VkDeviceSize alignUp(VkDeviceSize v, VkDeviceSize a) { return a ? (v + a - 1) / a * a : v; }

struct Features {
  VkPhysicalDeviceFeatures2 core{ VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2 };
  VkPhysicalDeviceVulkan12Features v12{ VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES };
  VkPhysicalDeviceAccelerationStructureFeaturesKHR as{ VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_FEATURES_KHR };
  VkPhysicalDeviceRayQueryFeaturesKHR rq{ VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_QUERY_FEATURES_KHR };
  Features() { core.pNext = &v12; v12.pNext = &as; as.pNext = &rq; }
};

uint32_t instanceVersion() { uint32_t v = VK_API_VERSION_1_0; vkEnumerateInstanceVersion(&v); return v; }
bool createInstance(VkInstance& out, std::string& error) {
  const uint32_t version = instanceVersion();
  VkApplicationInfo app{ VK_STRUCTURE_TYPE_APPLICATION_INFO, nullptr, "remix-plus-mobile", 1, "remix-plus-mobile", 1, std::min(version, uint32_t(VK_API_VERSION_1_2)) };
  VkInstanceCreateInfo ci{ VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, nullptr, 0, &app, 0, nullptr, 0, nullptr };
  const char* validation = "VK_LAYER_KHRONOS_validation";
  if (std::getenv("REMIX_MOBILE_VALIDATION")) { ci.enabledLayerCount = 1; ci.ppEnabledLayerNames = &validation; }
  VkResult r = vkCreateInstance(&ci, nullptr, &out);
  if (r != VK_SUCCESS) { error = "a Vulkan driver"; return false; }
  return true;
}

// Fills info for one GPU. info.missing names what it lacks.
void inspect(VkPhysicalDevice phys, rpm::DeviceInfo& info, uint32_t& family) {
  VkPhysicalDeviceProperties props; vkGetPhysicalDeviceProperties(phys, &props);
  info.name = props.deviceName; info.apiVersion = props.apiVersion; info.vendorId = props.vendorID; info.deviceId = props.deviceID;
  // What the GPU lacks for its own ray tracing. Without it, any GPU with compute shaders still works, only slower.
  auto need = [&](bool ok, const char* what) { if (!ok) { if (!info.missing.empty()) info.missing += ", "; info.missing += what; } };
  need(props.apiVersion >= VK_API_VERSION_1_2, "Vulkan 1.2");
  uint32_t n = 0; vkEnumerateDeviceExtensionProperties(phys, nullptr, &n, nullptr);
  std::vector<VkExtensionProperties> ext(n); vkEnumerateDeviceExtensionProperties(phys, nullptr, &n, ext.data());
  bool haveExt = true;
  for (const char* e : kExtensions) {
    bool have = std::any_of(ext.begin(), ext.end(), [&](const VkExtensionProperties& p) { return !std::strcmp(p.extensionName, e); });
    haveExt &= have; need(have, e);
  }
  if (haveExt && props.apiVersion >= VK_API_VERSION_1_2) {
    Features f; vkGetPhysicalDeviceFeatures2(phys, &f.core);
    need(f.as.accelerationStructure, "accelerationStructure"); need(f.rq.rayQuery, "rayQuery");
    need(f.v12.bufferDeviceAddress, "bufferDeviceAddress"); need(f.v12.runtimeDescriptorArray, "runtimeDescriptorArray");
    need(f.v12.descriptorBindingPartiallyBound, "descriptorBindingPartiallyBound");
    need(f.v12.shaderSampledImageArrayNonUniformIndexing, "shaderSampledImageArrayNonUniformIndexing");
  }
  info.images = props.limits.maxPerStageDescriptorStorageImages >= kStorageImages;
  need(info.images, "10 storage images per stage");
  vkGetPhysicalDeviceQueueFamilyProperties(phys, &n, nullptr);
  std::vector<VkQueueFamilyProperties> q(n); vkGetPhysicalDeviceQueueFamilyProperties(phys, &n, q.data());
  family = ~0u;
  for (uint32_t i = 0; i < n; ++i) // texture mips are made with blits, which need a graphics queue
    if ((q[i].queueFlags & (VK_QUEUE_COMPUTE_BIT | VK_QUEUE_GRAPHICS_BIT)) == (VK_QUEUE_COMPUTE_BIT | VK_QUEUE_GRAPHICS_BIT)) { family = i; break; }
  uint32_t room = std::min(props.limits.maxPerStageDescriptorSampledImages, props.limits.maxDescriptorSetSampledImages);
  if (props.limits.maxPerStageResources > 32) room = std::min(room, props.limits.maxPerStageResources - 32);
  info.maxTextures = std::min(room, 2048u);
  need(info.maxTextures >= 16, "16 sampled images per stage");
  info.hardware = info.missing.empty(); info.supported = family != ~0u && props.limits.maxPerStageDescriptorStorageBuffers >= 4;
  if (s_withoutHardware) info.hardware = false;
  if (const char* force = std::getenv("REMIX_MOBILE_SOFT")) { info.hardware = false; info.images &= force[0] != '2'; }   // for tests
  if (!info.supported) info.missing = "a graphics and compute queue";
  if (!info.hardware) info.maxTextures = kSoftTextures;
}
} // namespace

namespace rpm {

void logf(const char* fmt, ...) {
  va_list args; va_start(args, fmt);
  if (profile::state() != profile::State::Off) { char text[512]; va_list copy; va_copy(copy, args); std::vsnprintf(text, sizeof(text), fmt, copy); va_end(copy); profile::message(text); }
#ifdef __ANDROID__
  __android_log_vprint(ANDROID_LOG_INFO, "RemixMobile", fmt, args);
#else
  std::fputs("[RemixMobile] ", stderr); std::vfprintf(stderr, fmt, args); std::fputc('\n', stderr);
#endif
  va_end(args);
}

DeviceInfo Renderer::probe() {
  DeviceInfo best; VkInstance inst = VK_NULL_HANDLE;
  if (!createInstance(inst, best.missing)) return best;
  uint32_t n = 0; vkEnumeratePhysicalDevices(inst, &n, nullptr);
  std::vector<VkPhysicalDevice> phys(n); vkEnumeratePhysicalDevices(inst, &n, phys.data());
  best.missing = "a Vulkan device";
  for (VkPhysicalDevice p : phys) { DeviceInfo i; uint32_t family; inspect(p, i, family); if (best.name.empty() || (i.supported && !best.supported) || (i.hardware && !best.hardware)) best = i; }
  vkDestroyInstance(inst, nullptr);
  return best;
}

bool Renderer::check(VkResult r, const char* what) {
  if (r == VK_SUCCESS) return true;
  if (r == VK_ERROR_DEVICE_LOST) m_lost = true;
  m_error = std::string(what) + " returned " + std::to_string(r);
  logf("%s", m_error.c_str());
  return false;
}

// ---------------------------------------------------------------- memory

bool Renderer::allocate(const VkMemoryRequirements& req, MemKind kind, bool image, Allocation& out) {
  const VkMemoryPropertyFlags host = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
  // Phones share one memory between CPU and GPU, so the first Upload choice needs no staging copy there.
  const std::vector<VkMemoryPropertyFlags> wanted =
    kind == MemKind::Gpu ? std::vector<VkMemoryPropertyFlags>{ VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, 0 }
    : kind == MemKind::Upload ? std::vector<VkMemoryPropertyFlags>{ host | VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, host }
    : std::vector<VkMemoryPropertyFlags>{ host | VK_MEMORY_PROPERTY_HOST_CACHED_BIT, host };
  for (VkMemoryPropertyFlags want : wanted) for (uint32_t type = 0; type < m_memProps.memoryTypeCount; ++type) {
    if (!(req.memoryTypeBits & (1u << type)) || (m_memProps.memoryTypes[type].propertyFlags & want) != want) continue;
    uint32_t pool = 0;
    while (pool < m_pools.size() && !(m_pools[pool].type == type && m_pools[pool].image == image)) ++pool;
    if (pool == m_pools.size()) m_pools.push_back({ type, image, {} });
    Pool& p = m_pools[pool];
    for (int attempt = 0; attempt < 2; ++attempt) {
      for (uint32_t b = 0; b < p.blocks.size(); ++b) {
        Block& block = p.blocks[b];
        if (!block.memory || ((want & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT) && !block.map)) continue;
        for (size_t i = 0; i < block.free.size(); ++i) {
          Range r = block.free[i];
          VkDeviceSize start = alignUp(r.offset, req.alignment), pad = start - r.offset;
          if (pad + req.size > r.size) continue;
          block.free.erase(block.free.begin() + i);
          if (r.size > pad + req.size) block.free.insert(block.free.begin() + i, Range{ start + req.size, r.size - pad - req.size });
          if (pad) block.free.insert(block.free.begin() + i, Range{ r.offset, pad });
          out = { block.memory, start, req.size, block.map ? static_cast<char*>(block.map) + start : nullptr, pool, b };
          return true;
        }
      }
      if (attempt) break;
      VkMemoryAllocateFlagsInfo flags{ VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_FLAGS_INFO, nullptr, VK_MEMORY_ALLOCATE_DEVICE_ADDRESS_BIT, 0 };
      VkMemoryAllocateInfo ai{ VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, image || m_soft ? nullptr : &flags, std::max(kBlockSize, req.size), type };
      Block block{ VK_NULL_HANDLE, ai.allocationSize, nullptr, { { 0, ai.allocationSize } } };
      if (vkAllocateMemory(m_dev, &ai, nullptr, &block.memory) != VK_SUCCESS) break;
      // Mapped whenever it can be, not only when asked for: a phone can have one kind of memory for everything, and then uploads land in this block too.
      if ((m_memProps.memoryTypes[type].propertyFlags & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT) && vkMapMemory(m_dev, block.memory, 0, VK_WHOLE_SIZE, 0, &block.map) != VK_SUCCESS) {
        block.map = nullptr;
        if (want & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT) { vkFreeMemory(m_dev, block.memory, nullptr); break; }
      }
      m_memoryBytes += block.size;
      auto slot = std::find_if(p.blocks.begin(), p.blocks.end(), [](const Block& b) { return !b.memory; });
      if (slot != p.blocks.end()) *slot = std::move(block); else p.blocks.push_back(std::move(block));
    }
  }
  m_error = "out of device memory"; logf("%s", m_error.c_str());
  return false;
}

void Renderer::release(Allocation& a) {
  if (!a.memory) return;
  Block& block = m_pools[a.pool].blocks[a.block];
  auto it = std::lower_bound(block.free.begin(), block.free.end(), a.offset, [](const Range& r, VkDeviceSize o) { return r.offset < o; });
  it = block.free.insert(it, Range{ a.offset, a.size });
  if (it + 1 != block.free.end() && it->offset + it->size == (it + 1)->offset) { it->size += (it + 1)->size; block.free.erase(it + 1); }
  if (it != block.free.begin() && (it - 1)->offset + (it - 1)->size == it->offset) { (it - 1)->size += it->size; block.free.erase(it); }
  if (block.free.size() == 1 && block.free[0].size == block.size) {
    vkFreeMemory(m_dev, block.memory, nullptr); m_memoryBytes -= block.size; block = Block{};
  }
  a = {};
}

bool Renderer::createBuffer(VkDeviceSize size, VkBufferUsageFlags usage, MemKind kind, Buffer& out, VkDeviceSize alignment) {
  VkBufferCreateInfo ci{ VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, nullptr, 0, std::max<VkDeviceSize>(size, 16), usage | (m_soft ? 0u : uint32_t(VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT)), VK_SHARING_MODE_EXCLUSIVE, 0, nullptr };
  Buffer b; b.size = ci.size;
  if (!check(vkCreateBuffer(m_dev, &ci, nullptr, &b.handle), "vkCreateBuffer")) return false;
  VkMemoryRequirements req; vkGetBufferMemoryRequirements(m_dev, b.handle, &req);
  req.alignment = std::max(req.alignment, alignment);
  if (!allocate(req, kind, false, b.mem)) { vkDestroyBuffer(m_dev, b.handle, nullptr); return false; }
  vkBindBufferMemory(m_dev, b.handle, b.mem.memory, b.mem.offset);
  b.map = b.mem.map;
  VkBufferDeviceAddressInfo ai{ VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO, nullptr, b.handle };
  if (!m_soft) b.address = m_bufferAddress(m_dev, &ai);
  if (b.address && m_faultInfo) {
    m_addresses[b.address] = { b.size, 0, usage };
  }
  out = b;
  return true;
}
void Renderer::destroyBuffer(Buffer& b) {
  if (auto held = m_addresses.find(b.address); b.address && held != m_addresses.end()) {
    held->second.freed = m_next;                                      // a late read of it can still be told
  }
  if (b.handle) vkDestroyBuffer(m_dev, b.handle, nullptr);
  release(b.mem);
  b = {};
}
bool Renderer::reserve(Buffer& b, VkDeviceSize size, VkBufferUsageFlags usage, MemKind kind, VkDeviceSize alignment) {
  if (b.handle && b.size >= size) return true;
  destroyBuffer(b);
  return createBuffer(size + size / 2, usage, kind, b, alignment);
}

bool Renderer::createImage(uint32_t w, uint32_t h, uint32_t mips, VkFormat format, VkImageUsageFlags usage, Image& out) {
  VkImageCreateInfo ci{ VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO };
  ci.imageType = VK_IMAGE_TYPE_2D; ci.format = format; ci.extent = { w, h, 1 }; ci.mipLevels = mips; ci.arrayLayers = 1;
  ci.samples = VK_SAMPLE_COUNT_1_BIT; ci.tiling = VK_IMAGE_TILING_OPTIMAL; ci.usage = usage;
  Image img;
  if (!check(vkCreateImage(m_dev, &ci, nullptr, &img.handle), "vkCreateImage")) return false;
  VkMemoryRequirements req; vkGetImageMemoryRequirements(m_dev, img.handle, &req);
  if (!allocate(req, MemKind::Gpu, true, img.mem)) { vkDestroyImage(m_dev, img.handle, nullptr); return false; }
  vkBindImageMemory(m_dev, img.handle, img.mem.memory, img.mem.offset);
  VkImageViewCreateInfo vi{ VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO };
  vi.image = img.handle; vi.viewType = VK_IMAGE_VIEW_TYPE_2D; vi.format = format; vi.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, mips, 0, 1 };
  if (!check(vkCreateImageView(m_dev, &vi, nullptr, &img.view), "vkCreateImageView")) { destroyImage(img); return false; }
  out = img;
  return true;
}
void Renderer::destroyImage(Image& i) {
  if (i.view) vkDestroyImageView(m_dev, i.view, nullptr);
  if (i.handle) vkDestroyImage(m_dev, i.handle, nullptr);
  release(i.mem); i = {};
}

// ---------------------------------------------------------------- startup

static bool hasExtension(VkPhysicalDevice device, const char* name) {
  uint32_t n = 0;
  vkEnumerateDeviceExtensionProperties(device, nullptr, &n, nullptr);
  std::vector<VkExtensionProperties> all(n);
  vkEnumerateDeviceExtensionProperties(device, nullptr, &n, all.data());
  return std::any_of(all.begin(), all.end(), [&](const VkExtensionProperties& e) { return !std::strcmp(e.extensionName, name); });
}

bool Renderer::init(std::string& error) {
  DeviceInfo info;
  if (!createInstance(m_instance, error)) return false;
  uint32_t n = 0; vkEnumeratePhysicalDevices(m_instance, &n, nullptr);
  std::vector<VkPhysicalDevice> phys(n); vkEnumeratePhysicalDevices(m_instance, &n, phys.data());
  for (VkPhysicalDevice p : phys) { DeviceInfo i; uint32_t f; inspect(p, i, f); if (info.name.empty()) info = i; if (i.supported && (!m_phys || (i.hardware && !info.hardware))) { m_phys = p; m_family = f; info = i; } }
  if (!m_phys) { error = (info.name.empty() ? std::string("no Vulkan device") : info.name + " lacks " + info.missing); shutdown(); return false; }
  m_maxTextures = info.maxTextures;
  vkGetPhysicalDeviceMemoryProperties(m_phys, &m_memProps);
  m_soft = !info.hardware; m_images = info.images;
  VkPhysicalDeviceAccelerationStructurePropertiesKHR asProps{ VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_PROPERTIES_KHR };
  VkPhysicalDeviceProperties2 props{ VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, &asProps, {} };
  if (m_soft) vkGetPhysicalDeviceProperties(m_phys, &props.properties); else vkGetPhysicalDeviceProperties2(m_phys, &props);
  m_props = props.properties;
  m_scratchAlign = std::max<VkDeviceSize>(asProps.minAccelerationStructureScratchOffsetAlignment, 16);

  Features have; const bool v12 = m_props.apiVersion >= VK_API_VERSION_1_2 && instanceVersion() >= VK_API_VERSION_1_2;
  if (v12) { if (m_soft) have.v12.pNext = nullptr; vkGetPhysicalDeviceFeatures2(m_phys, &have.core); } else vkGetPhysicalDeviceFeatures(m_phys, &have.core.features);
  Features f;
  f.core.features.robustBufferAccess = have.core.features.robustBufferAccess;   // a read past the end of a buffer can reset a phone's GPU
  f.core.features.textureCompressionASTC_LDR = have.core.features.textureCompressionASTC_LDR;
  f.core.features.textureCompressionETC2 = have.core.features.textureCompressionETC2;
  f.core.features.textureCompressionBC = have.core.features.textureCompressionBC;
  f.v12.bufferDeviceAddress = f.v12.runtimeDescriptorArray = f.v12.descriptorBindingPartiallyBound = f.v12.shaderSampledImageArrayNonUniformIndexing = f.v12.descriptorIndexing = VK_TRUE;
  f.v12.descriptorIndexing = have.v12.descriptorIndexing;
  std::string skyMissing;
  auto forSky = [&](VkBool32 have, VkBool32& enable, const char* what) { enable = have; if (!have) skyMissing += (skyMissing.empty() ? "" : ", ") + std::string(what); };
  forSky(have.core.features.shaderStorageImageExtendedFormats, f.core.features.shaderStorageImageExtendedFormats, "shaderStorageImageExtendedFormats");
  forSky(have.core.features.shaderStorageImageReadWithoutFormat, f.core.features.shaderStorageImageReadWithoutFormat, "shaderStorageImageReadWithoutFormat");
  forSky(have.core.features.shaderStorageImageWriteWithoutFormat, f.core.features.shaderStorageImageWriteWithoutFormat, "shaderStorageImageWriteWithoutFormat");
  forSky(have.v12.scalarBlockLayout, f.v12.scalarBlockLayout, "scalarBlockLayout");
  if (!v12) skyMissing = "Vulkan 1.2";
  if (m_soft) {
    if (!m_images) skyMissing = "10 storage images per stage";
    const VkBool32 scalar = f.v12.scalarBlockLayout; f.v12 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES }; f.v12.scalarBlockLayout = scalar;
  } else { f.as.accelerationStructure = VK_TRUE; f.rq.rayQuery = VK_TRUE; }
  float priority = 0.5f;
  VkDeviceQueueCreateInfo qi{ VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, nullptr, 0, m_family, 1, &priority };
  std::vector<const char*> extensions;
  if (!m_soft) {
    extensions.assign(std::begin(kExtensions), std::end(kExtensions));
  }
  // Drivers with this say after a crash of the GPU what went wrong.
  VkPhysicalDeviceFaultFeaturesEXT fault{ VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FAULT_FEATURES_EXT };
  if (v12 && hasExtension(m_phys, VK_EXT_DEVICE_FAULT_EXTENSION_NAME)) {
    VkPhysicalDeviceFeatures2 asked{ VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &fault, {} };
    vkGetPhysicalDeviceFeatures2(m_phys, &asked);
    if (fault.deviceFault) {
      extensions.push_back(VK_EXT_DEVICE_FAULT_EXTENSION_NAME);
      fault.deviceFaultVendorBinary = VK_FALSE;
      fault.pNext = f.core.pNext;
      f.core.pNext = &fault;
    }
  }
  VkDeviceCreateInfo di{ VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, &f.core, 0, 1, &qi, 0, nullptr, uint32_t(extensions.size()), extensions.data(), nullptr };
  if (!v12) { di.pNext = nullptr; di.pEnabledFeatures = &f.core.features; }
  if (!check(vkCreateDevice(m_phys, &di, nullptr, &m_dev), "vkCreateDevice")) { error = m_error; shutdown(); return false; }
  vkGetDeviceQueue(m_dev, m_family, 0, &m_queue);
#define RPM_LOAD(member, name) member = reinterpret_cast<PFN_##name>(vkGetDeviceProcAddr(m_dev, #name))
  RPM_LOAD(m_createAS, vkCreateAccelerationStructureKHR); RPM_LOAD(m_destroyAS, vkDestroyAccelerationStructureKHR);
  RPM_LOAD(m_asSizes, vkGetAccelerationStructureBuildSizesKHR); RPM_LOAD(m_buildAS, vkCmdBuildAccelerationStructuresKHR);
  RPM_LOAD(m_bufferAddress, vkGetBufferDeviceAddress);
  RPM_LOAD(m_asAddress, vkGetAccelerationStructureDeviceAddressKHR);
  if (fault.deviceFault) {
    RPM_LOAD(m_faultInfo, vkGetDeviceFaultInfoEXT);
  }
#undef RPM_LOAD
  VkCommandPoolCreateInfo pi{ VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, nullptr, VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT, m_family };
  bool ok = check(vkCreateCommandPool(m_dev, &pi, nullptr, &m_cmdPool), "vkCreateCommandPool");
  VkCommandBufferAllocateInfo ci{ VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, nullptr, m_cmdPool, VK_COMMAND_BUFFER_LEVEL_PRIMARY, 1 };
  ok = ok && check(vkAllocateCommandBuffers(m_dev, &ci, &m_cmd), "vkAllocateCommandBuffers"); m_cmds = { m_cmd };
  VkFenceCreateInfo fi{ VK_STRUCTURE_TYPE_FENCE_CREATE_INFO, nullptr, 0 };
  ok = ok && check(vkCreateFence(m_dev, &fi, nullptr, &m_fence), "vkCreateFence");
  if (ok && m_props.limits.timestampComputeAndGraphics) {
    VkQueryPoolCreateInfo q{ VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO, nullptr, 0, VK_QUERY_TYPE_TIMESTAMP, 2 + kMostSteps, 0 };
    vkCreateQueryPool(m_dev, &q, nullptr, &m_queries);
    recorder::askGpu([this] { return stepOnGpu(); });
  }
  if (!ok || !createLayouts()) { error = m_error; shutdown(); return false; }
  for (Image* i : { &m_environment, &m_cloudShadow }) if (!createImage(kSkyMapSize, kSkyMapSize, 1, VK_FORMAT_R16G16B16A16_SFLOAT, VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, *i)) { error = m_error; shutdown(); return false; }
  m_sky = std::make_unique<NumosSky>(m_phys, m_dev, !m_soft, skyMissing);
  for (uint32_t i = m_maxTextures; i > 0; --i) m_freeSlots.push_back(i - 1);
  if (m_soft) logf("this GPU has no ray tracing of its own (%s), so a compute shader does it%s", info.missing.c_str(), m_images ? "" : ", with the picture in a buffer");
  logf("ray tracing on %s, Vulkan %u.%u, %u texture slots", m_props.deviceName, VK_API_VERSION_MAJOR(m_props.apiVersion), VK_API_VERSION_MINOR(m_props.apiVersion), m_maxTextures);
  return true;
}

bool Renderer::createLayouts() {
  for (uint32_t i = 0; i < 8; ++i) {
    VkSamplerCreateInfo si{ VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO };
    si.magFilter = si.minFilter = (i & 4) ? VK_FILTER_NEAREST : VK_FILTER_LINEAR; si.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
    si.addressModeU = (i & 1) ? VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE : VK_SAMPLER_ADDRESS_MODE_REPEAT;
    si.addressModeV = (i & 2) ? VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE : VK_SAMPLER_ADDRESS_MODE_REPEAT;
    si.addressModeW = VK_SAMPLER_ADDRESS_MODE_REPEAT; si.maxLod = VK_LOD_CLAMP_NONE;
    if (!check(vkCreateSampler(m_dev, &si, nullptr, &m_samplers[i]), "vkCreateSampler")) return false;
  }
  std::vector<VkDescriptorSetLayoutBinding> b; const uint32_t textures = m_soft ? 1 : m_maxTextures;
  auto add = [&](uint32_t binding, VkDescriptorType type, uint32_t count, const VkSampler* s = nullptr) { b.push_back({ binding, type, count, VK_SHADER_STAGE_COMPUTE_BIT, s }); };
  add(0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1); if (!m_soft) add(1, VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, 1);
  for (uint32_t i = 2; i <= 5; ++i) if (!m_soft || i != 4) add(i, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1);
  if (m_images) for (uint32_t i = 6; i <= 15; ++i) add(i, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1); else add(6, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1);
  add(16, VK_DESCRIPTOR_TYPE_SAMPLER, 8, m_samplers); add(18, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 1); add(19, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 1); add(20, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 1);
  if (!m_soft) add(21, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1);           // the light cache
  if (!m_soft) add(17, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, textures);   // last, for its flag
  std::vector<VkDescriptorBindingFlags> flags(b.size(), 0); if (!m_soft) flags.back() = VK_DESCRIPTOR_BINDING_PARTIALLY_BOUND_BIT;
  VkDescriptorSetLayoutBindingFlagsCreateInfo bf{ VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_BINDING_FLAGS_CREATE_INFO, nullptr, uint32_t(flags.size()), flags.data() };
  VkDescriptorSetLayoutCreateInfo li{ VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, m_soft ? nullptr : &bf, 0, uint32_t(b.size()), b.data() };
  if (!check(vkCreateDescriptorSetLayout(m_dev, &li, nullptr, &m_setLayout), "vkCreateDescriptorSetLayout")) return false;
  const VkPushConstantRange firstRow{ VK_SHADER_STAGE_COMPUTE_BIT, 0, 4 };
  VkPipelineLayoutCreateInfo pl{ VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, nullptr, 0, 1, &m_setLayout, 1, &firstRow };
  if (!check(vkCreatePipelineLayout(m_dev, &pl, nullptr, &m_layout), "vkCreatePipelineLayout")) return false;
  VkDescriptorPoolSize sizes[] = { { VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 2 }, { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 10 },
    { VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 2 * kStorageImages }, { VK_DESCRIPTOR_TYPE_SAMPLER, 16 }, { VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 2 * textures + 6 }, { VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, 2 } };
  VkDescriptorPoolCreateInfo dp{ VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, nullptr, 0, 2, uint32_t(std::size(sizes)) - (m_soft ? 1u : 0u), sizes };
  if (!check(vkCreateDescriptorPool(m_dev, &dp, nullptr, &m_descPool), "vkCreateDescriptorPool")) return false;
  VkDescriptorSetLayout layouts[2] = { m_setLayout, m_setLayout };
  VkDescriptorSetAllocateInfo da{ VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, nullptr, m_descPool, 2, layouts };
  if (!check(vkAllocateDescriptorSets(m_dev, &da, m_sets), "vkAllocateDescriptorSets")) return false;
  m_fog = std::make_unique<Fog>(m_phys, m_dev, m_setLayout, !m_soft ? Fog::Hardware : m_images ? Fog::Software : Fog::SoftwareScreenBuffer, m_images ? kStorageImages : 0);
  if (!m_fog->view()) return false;

  return true;
}

struct Renderer::PipelineBuild {
  struct Job { const uint32_t* code; size_t size; int32_t constant; VkPipeline pipeline = VK_NULL_HANDLE; };
  VkDevice dev;
  VkPhysicalDeviceProperties props;
  VkPipelineLayout layout;
  std::vector<Job> jobs;
  std::chrono::steady_clock::time_point started = std::chrono::steady_clock::now();
  std::atomic<uint32_t> next{ 0 }, left{ 0 };
  std::atomic<bool> stop{ false }, finished{ false };
  std::atomic<int> failed{ 0 };
  std::vector<std::thread> threads;

  ~PipelineBuild() {
    stop = true;
    join();
    for (Job& j : jobs) {
      if (j.pipeline) vkDestroyPipeline(dev, j.pipeline, nullptr);
    }
  }
  void join() {
    for (std::thread& t : threads) t.join();
    threads.clear();
  }
  void work() {
    for (uint32_t i; (i = next++) < jobs.size();) {
      shader_build::Compile turn;
      if (stop || failed) {
        continue;
      }
      Job& j = jobs[i];
      VkShaderModuleCreateInfo mi{ VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, nullptr, 0, j.size, j.code };
      VkShaderModule module; VkResult r = vkCreateShaderModule(dev, &mi, nullptr, &module);
      if (r == VK_SUCCESS) {
        VkSpecializationMapEntry entry{ 0, 0, 4 }; VkSpecializationInfo spec{ 1, &entry, 4, &j.constant };
        VkComputePipelineCreateInfo pi{ VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO };
        pi.stage = { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_COMPUTE_BIT, module, "main", j.constant >= 0 ? &spec : nullptr };
        pi.layout = layout;
        ScopedCpuProfileZoneN("Build shader");
        r = vkCreateComputePipelines(dev, shader_build::cache(dev, props), 1, &pi, nullptr, &j.pipeline);
        vkDestroyShaderModule(dev, module, nullptr);
      }
      if (r != VK_SUCCESS) failed = int(r);
    }
    if (--left == 0) {
      if (!stop && !failed) shader_build::saveCache(dev, props);
      finished = true;
    }
  }
};

#define RPM_JOB(name, constant) b.jobs.push_back({ !m_soft ? name##Spv : m_images ? name##SoftSpv : name##ScreenSpv, !m_soft ? sizeof(name##Spv) : m_images ? sizeof(name##SoftSpv) : sizeof(name##ScreenSpv), constant })
// Runs the jobs on threads of their own.
void Renderer::start(PipelineBuild& b) {
  b.dev = m_dev;
  b.props = m_props;
  b.layout = m_layout;
  shader_build::queue(uint32_t(b.jobs.size()));
  const uint32_t threads = std::clamp(std::thread::hardware_concurrency(), 2u, 7u) - 1;   // shader_build decides how many of them work
  b.left = threads;
  for (uint32_t i = 0; i < threads; ++i) b.threads.emplace_back([&b] { b.work(); });
}

// Starts to compile what a frame with these needs. Asking again costs nothing.
void Renderer::prewarm(const Prewarm& wish, bool wait) {
  if (m_lost) {
    return;
  }
  ready(wait);
  if (wish.tagged) {
    readyTagged(wish.detail, wait);
  }
  if (wish.fog && m_fog) {
    m_fog->ready(wait);
  }
  if (wish.upscaler) {
    upscalerReady(wait);
  }
  if (wish.superResolution) {
    superResolutionReady(wait);
  }
}

bool Renderer::shadersKept() const {
  shader_build::cache(m_dev, m_props);
  return shader_build::cacheWasKept();
}

bool Renderer::ready(bool wait) {
  if (m_pipelinesReady || m_lost) return true;
  if (!m_build) {
    m_build = std::make_shared<PipelineBuild>(); PipelineBuild& b = *m_build;
    RPM_JOB(kTrace, -1); RPM_JOB(kTemporal, -1); RPM_JOB(kCompose, 0); RPM_JOB(kCompose, 1);
    for (uint32_t i = 0; i < m_atrous.size(); ++i) RPM_JOB(kAtrous, int32_t(i));
    for (uint32_t i = 0; i < 4; ++i) RPM_JOB(kBloom, int32_t(i));
    for (uint32_t i = 0; i < 2; ++i) RPM_JOB(kDetail, int32_t(i));
    start(b);
  }
  PipelineBuild& b = *m_build;
  if (!wait && !b.finished) return false;
  b.join();
  if (b.failed) { check(VkResult(b.failed.load()), "vkCreateComputePipelines"); m_lost = true; return true; }
  size_t i = 0; auto take = [&](VkPipeline& out) { std::swap(out, b.jobs[i++].pipeline); };
  take(m_trace); take(m_temporal); take(m_compose[0]); take(m_compose[1]); for (VkPipeline& p : m_atrous) take(p); for (VkPipeline& p : m_bloom) take(p); for (VkPipeline& p : m_detail) take(p);
  logf("the ray tracing shaders are ready after %.1f s%s", std::chrono::duration<double>(std::chrono::steady_clock::now() - b.started).count(), shader_build::cacheWasKept() ? ", with those of the last run" : "");
  m_build.reset(); m_pipelinesReady = true; return true;
}

// The larger version of the tracing shaders is built when something needs it for the first time. Until then, such surfaces look plain.
// The detail pass has shaders of its own, which take as long again to build. They are left out as long as nothing needs them.
// The debug views have a shader of their own, which is built when the first of them is shown.
bool Renderer::readyDebug(bool wait) {
  if (m_debug[0]) {
    return true;
  }
  if (!m_debugBuild) {
    m_debugBuild = std::make_shared<PipelineBuild>();
    PipelineBuild& b = *m_debugBuild;
    RPM_JOB(kDebug, 0);
    RPM_JOB(kDebug, 1);
    start(b);
  }
  PipelineBuild& b = *m_debugBuild;
  if ((!wait && !b.finished) || b.failed) {
    return false;
  }
  b.join();
  if (b.failed) {
    logf("the shader for the debug views was not built: %d", b.failed.load());
    return false;
  }
  for (PipelineBuild::Job& j : b.jobs) {
    std::swap(m_debug[j.constant], j.pipeline);
  }
  m_debugBuild.reset();
  return true;
}

bool Renderer::readyTagged(bool detail, bool wait) {
  if (m_taggedTrace && (!detail || m_taggedDetail[0])) {
    return true;
  }
  if (m_taggedFailed) {
    return false;
  }
  if (!m_taggedBuild) {
    m_taggedBuild = std::make_shared<PipelineBuild>();
    PipelineBuild& b = *m_taggedBuild;
    if (!m_taggedTrace) {
      RPM_JOB(kTraceTagged, -1);
    }
    if (detail) {
      RPM_JOB(kDetailTagged, 0);
      RPM_JOB(kDetailTagged, 1);
    }
    start(b);
  }
  PipelineBuild& b = *m_taggedBuild;
  if (!wait && !b.finished) {
    return false;
  }
  b.join();
  m_taggedFailed = b.failed != 0;
  if (m_taggedFailed) {
    logf("the shaders for marked surfaces were not built: %d", b.failed.load());
  } else {
    for (PipelineBuild::Job& j : b.jobs) {
      std::swap(j.constant < 0 ? m_taggedTrace : m_taggedDetail[j.constant], j.pipeline);
    }
    logf("the shaders for marked surfaces are ready");
  }
  m_taggedBuild.reset();
  return m_taggedTrace && (!detail || m_taggedDetail[0]);
}
#undef RPM_JOB

void Renderer::shutdown() {
  recorder::askGpu(nullptr);
  if (m_dev) {
    finishFrame();
    vkDeviceWaitIdle(m_dev);
    profile::endGpu();
    m_build.reset(); m_taggedBuild.reset(); m_debugBuild.reset(); m_upscaler.reset(); m_super.reset(); m_fog.reset(); m_sky.reset(); shader_build::closeCache(m_dev); destroyImage(m_environment); destroyImage(m_cloudShadow);
    for (Upload& u : m_uploads) destroyBuffer(u.staging);
    m_uploads.clear();
    for (Image* i : { &m_light, &m_albedo, &m_base, &m_normal[0], &m_normal[1], &m_motion, &m_history[0], &m_history[1], &m_ping, &m_pong }) destroyImage(*i);
    dropOldImages();
    if (m_tlas) m_destroyAS(m_dev, m_tlas, nullptr);
    for (Buffer* b : { &m_output[0], &m_output[1], &m_frameBuf, &m_surfaceBuf, &m_materialBuf, &m_lightBuf, &m_instanceBuf, &m_scratch, &m_tlasBuf, &m_scene.buffer, &m_texels.buffer, &m_screen, &m_lightCache }) destroyBuffer(*b);
    for (VkPipeline p : { m_trace, m_temporal, m_compose[0], m_compose[1], m_bloom[0], m_bloom[1], m_bloom[2], m_bloom[3], m_detail[0], m_detail[1], m_taggedTrace, m_taggedDetail[0], m_taggedDetail[1], m_debug[0], m_debug[1] }) if (p) vkDestroyPipeline(m_dev, p, nullptr);
    for (VkPipeline p : m_atrous) if (p) vkDestroyPipeline(m_dev, p, nullptr);
    if (m_descPool) vkDestroyDescriptorPool(m_dev, m_descPool, nullptr);
    if (m_layout) vkDestroyPipelineLayout(m_dev, m_layout, nullptr);
    if (m_setLayout) vkDestroyDescriptorSetLayout(m_dev, m_setLayout, nullptr);
    for (VkSampler s : m_samplers) if (s) vkDestroySampler(m_dev, s, nullptr);
    if (m_queries) vkDestroyQueryPool(m_dev, m_queries, nullptr);
    if (m_fence) vkDestroyFence(m_dev, m_fence, nullptr);
    if (m_cmdPool) vkDestroyCommandPool(m_dev, m_cmdPool, nullptr);
    for (Pool& p : m_pools) for (Block& b : p.blocks) if (b.memory) vkFreeMemory(m_dev, b.memory, nullptr);
    vkDestroyDevice(m_dev, nullptr);
  }
  if (m_instance) vkDestroyInstance(m_instance, nullptr);
  *this = Renderer();
}

// ---------------------------------------------------------------- resources

Mesh* Renderer::createMesh(const std::vector<Vertex>& vertices, const std::vector<uint32_t>& indices, std::vector<SurfaceRange> surfaces) {
  auto* mesh = new Mesh; for (const Vertex& v : vertices) mesh->bounds.add(v.pos);
  if (m_soft) {
    mesh->softVertices = vertices; mesh->softIndices = indices; mesh->surfaces = std::move(surfaces); mesh->triangles = uint32_t(indices.size() / 3); mesh->vertexStep = 8; mesh->indexStep = 1;
    m_unbuilt.push_back(mesh); return mesh;
  }
  mesh->indexOffset = vertices.size() * sizeof(Vertex);
  VkBufferUsageFlags usage = VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
  if (!createBuffer(mesh->indexOffset + indices.size() * 4, usage, MemKind::Upload, mesh->geometry, 16)) { delete mesh; return nullptr; }
  std::memcpy(mesh->geometry.map, vertices.data(), mesh->indexOffset);
  std::memcpy(static_cast<char*>(mesh->geometry.map) + mesh->indexOffset, indices.data(), indices.size() * 4);
  mesh->vertexBase = mesh->geometry.address; mesh->indexBase = mesh->geometry.address + mesh->indexOffset;
  mesh->surfaces = std::move(surfaces); mesh->triangles = uint32_t(indices.size() / 3);
  m_unbuilt.push_back(mesh);
  return mesh;
}

bool Renderer::readMesh(const Mesh& mesh, std::vector<Vertex>& vertices, std::vector<uint32_t>& indices) const {
  if (!mesh.ready || mesh.surfaces.size() != 1) return false;
  const SurfaceRange& s = mesh.surfaces[0]; const char *from, *order;
  if (m_soft) { const char* words = static_cast<const char*>(m_scene.buffer.map); if (!words) return false; from = words + (mesh.vertexBase + uint64_t(s.firstVertex) * mesh.vertexStep) * 4; order = words + (mesh.indexBase + uint64_t(s.firstIndex) * mesh.indexStep) * 4; }
  else { const char* bytes = static_cast<const char*>(mesh.geometry.map); if (!bytes) return false; from = bytes + uint64_t(s.firstVertex) * sizeof(Vertex); order = bytes + mesh.indexOffset + uint64_t(s.firstIndex) * 4; }
  vertices.resize(s.vertexCount); indices.resize(s.indexCount); std::memcpy(vertices.data(), from, vertices.size() * sizeof(Vertex)); std::memcpy(indices.data(), order, indices.size() * 4); return true;
}

void Renderer::leaveRayHardware() { s_withoutHardware = true; }

bool Renderer::readTriangle(const Mesh& mesh, size_t surface, uint32_t triangle, Vertex (&out)[3]) const {
  const SurfaceRange& s = mesh.surfaces[surface];
  if ((triangle + 1) * 3 > s.indexCount) {
    return false;
  }
  const char *vertices, *indices;
  if (!mesh.softVertices.empty()) {                                    // its tree is not built yet
    vertices = reinterpret_cast<const char*>(mesh.softVertices.data());
    indices = reinterpret_cast<const char*>(mesh.softIndices.data());
  } else if (m_soft) {
    if (!mesh.ready || !m_scene.buffer.map) {
      return false;
    }
    vertices = static_cast<const char*>(m_scene.buffer.map) + mesh.vertexBase * 4;
    indices = static_cast<const char*>(m_scene.buffer.map) + mesh.indexBase * 4;
  } else {
    if (!mesh.geometry.map) {
      return false;
    }
    vertices = static_cast<const char*>(mesh.geometry.map);
    indices = vertices + mesh.indexOffset;
  }
  uint32_t i[3];
  std::memcpy(i, indices + (size_t(s.firstIndex) + size_t(triangle) * 3) * 4, sizeof(i));
  for (int k = 0; k < 3; ++k) {
    std::memcpy(&out[k], vertices + (size_t(s.firstVertex) + i[k]) * sizeof(Vertex), sizeof(Vertex));
  }
  return true;
}

void Renderer::buildNow(Mesh* mesh) {
  m_unbuilt.erase(std::remove(m_unbuilt.begin(), m_unbuilt.end(), mesh), m_unbuilt.end());
  m_unbuilt.insert(m_unbuilt.begin(), mesh);
  buildMeshes(mesh->triangles);
}

const uint32_t* Renderer::seenSurfaces(uint32_t& width, uint32_t& height) const {
  width = m_done.width / 4;
  height = m_done.height / 4;
  return m_done.seenAt ? static_cast<const uint32_t*>(m_output[m_done.index & 1].map) + m_done.seenAt : nullptr;
}

void Renderer::unpin(Mesh* mesh) {
  if (!--mesh->pins && mesh->dead) {
    destroyMesh(mesh);
  }
}

void Renderer::unpin(Texture* texture) {
  if (!--texture->pins && texture->dead) {
    destroyTexture(texture);
  }
}

void Renderer::destroyMesh(Mesh* mesh) {
  if (mesh->pins) {
    mesh->dead = true;
    return;
  }
  m_unbuilt.erase(std::remove(m_unbuilt.begin(), m_unbuilt.end(), mesh), m_unbuilt.end());
  m_building.erase(std::remove(m_building.begin(), m_building.end(), mesh), m_building.end());
  auto kill = [this, mesh] { if (m_soft) give(m_scene, uint32_t(mesh->vertexBase), mesh->words); if (mesh->blas) m_destroyAS(m_dev, mesh->blas, nullptr); destroyBuffer(mesh->asBuffer); destroyBuffer(mesh->geometry); delete mesh; };
  if (m_inFlight) later(kill); else kill();
}

bool Renderer::formatSupported(VkFormat format) const {
  if (m_soft) return format == VK_FORMAT_R8G8B8A8_UNORM || format == VK_FORMAT_R8G8B8A8_SRGB || format == VK_FORMAT_B8G8R8A8_UNORM || format == VK_FORMAT_B8G8R8A8_SRGB;
  VkFormatProperties p; vkGetPhysicalDeviceFormatProperties(m_phys, format, &p);
  return (p.optimalTilingFeatures & VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT) && (p.optimalTilingFeatures & VK_FORMAT_FEATURE_TRANSFER_DST_BIT);
}

static void blockSize(VkFormat f, uint32_t& w, uint32_t& h, uint32_t& bytes) {
  static const uint8_t astc[14][2] = { {4,4},{5,4},{5,5},{6,5},{6,6},{8,5},{8,6},{8,8},{10,5},{10,6},{10,8},{10,10},{12,10},{12,12} };
  w = h = 1; bytes = 4;
  if (f >= VK_FORMAT_ASTC_4x4_UNORM_BLOCK && f <= VK_FORMAT_ASTC_12x12_SRGB_BLOCK) { uint32_t i = (f - VK_FORMAT_ASTC_4x4_UNORM_BLOCK) / 2; w = astc[i][0]; h = astc[i][1]; bytes = 16; }
  else if (f >= VK_FORMAT_ETC2_R8G8B8_UNORM_BLOCK && f <= VK_FORMAT_EAC_R11G11_SNORM_BLOCK) {
    w = h = 4; bytes = (f <= VK_FORMAT_ETC2_R8G8B8A1_SRGB_BLOCK || f == VK_FORMAT_EAC_R11_UNORM_BLOCK || f == VK_FORMAT_EAC_R11_SNORM_BLOCK) ? 8 : 16;
  } else if (f >= VK_FORMAT_BC1_RGB_UNORM_BLOCK && f <= VK_FORMAT_BC7_SRGB_BLOCK) {
    w = h = 4; bytes = (f <= VK_FORMAT_BC1_RGBA_SRGB_BLOCK || f == VK_FORMAT_BC4_UNORM_BLOCK || f == VK_FORMAT_BC4_SNORM_BLOCK) ? 8 : 16;
  } else if (f == VK_FORMAT_R8_UNORM) bytes = 1;
  else if (f == VK_FORMAT_R8G8_UNORM) bytes = 2;
  else if (f == VK_FORMAT_R16G16B16A16_SFLOAT) bytes = 8;
}

Texture* Renderer::createTexture(uint32_t w, uint32_t h, uint32_t mips, VkFormat format, const void* data, size_t size) {
  ScopedCpuProfileZoneN("Create texture");
  if (!formatSupported(format)) return nullptr;
  if (m_freeSlots.empty()) { logf("texture limit of %u reached", m_maxTextures); return nullptr; }
  uint32_t bw, bh, bytes; blockSize(format, bw, bh, bytes);
  Upload up{}; VkDeviceSize offset = 0;
  for (uint32_t m = 0; m < mips; ++m) {
    uint32_t mw = std::max(1u, w >> m), mh = std::max(1u, h >> m);
    VkBufferImageCopy r{}; r.bufferOffset = offset; r.imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, m, 0, 1 }; r.imageExtent = { mw, mh, 1 };
    up.regions.push_back(r);
    offset += VkDeviceSize((mw + bw - 1) / bw) * ((mh + bh - 1) / bh) * bytes;
  }
  if (offset > size) return nullptr;
  if (m_soft) return createTexels(w, h, format, static_cast<const uint8_t*>(data));
  auto* t = new Texture; t->format = format; t->width = w; t->height = h; t->mips = mips;
  VkFormatProperties p; vkGetPhysicalDeviceFormatProperties(m_phys, format, &p);
  VkFormatFeatureFlags blit = VK_FORMAT_FEATURE_BLIT_SRC_BIT | VK_FORMAT_FEATURE_BLIT_DST_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT;
  up.generate = mips == 1 && bw == 1 && (p.optimalTilingFeatures & blit) == blit;
  if (up.generate) t->mips = uint32_t(std::floor(std::log2(float(std::max(w, h))))) + 1;
  VkImageUsageFlags usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | (p.optimalTilingFeatures & VK_FORMAT_FEATURE_TRANSFER_SRC_BIT ? VK_IMAGE_USAGE_TRANSFER_SRC_BIT : 0);
  if (!createImage(w, h, t->mips, format, usage, t->image)) { delete t; return nullptr; }
  if (!createBuffer(offset, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, MemKind::Upload, up.staging, 16)) { destroyImage(t->image); delete t; return nullptr; }
  std::memcpy(up.staging.map, data, size_t(offset));
  t->slot = m_freeSlots.back(); m_freeSlots.pop_back();
  up.texture = t; m_uploads.push_back(std::move(up));
  return t;
}

void Renderer::destroyTexture(Texture* t) {
  if (t->pins) {
    t->dead = true;
    return;
  }
  for (size_t i = 0; i < m_uploads.size(); ++i) if (m_uploads[i].texture == t) { destroyBuffer(m_uploads[i].staging); m_uploads.erase(m_uploads.begin() + i); break; }
  auto kill = [this, t] { if (t->texelWords) give(m_texels, t->texelsAt, t->texelWords); m_freeSlots.push_back(t->slot); destroyImage(t->image); delete t; };
  if (m_inFlight) later(kill); else kill();
}

// ---------------------------------------------------------------- without ray tracing hardware

uint32_t Renderer::take(Arena& a, uint32_t words) {
  words = (words + 3) & ~3u;
  for (int attempt = 0; attempt < 2; ++attempt) {
    for (size_t i = 0; i < a.free.size(); ++i) {
      auto& [at, size] = a.free[i]; if (size < words) continue;
      const uint32_t out = at; at += words; size -= words; if (!size) a.free.erase(a.free.begin() + long(i));
      return out;
    }
    if (attempt) break;
    const uint64_t most = std::min<uint64_t>(m_props.limits.maxStorageBufferRange, 0x7ffffffcu) / 4, more = std::min<uint64_t>(std::max<uint64_t>({ a.words * 2ull, a.words + words * 2ull, 1u << 20 }), most);
    if (more < uint64_t(a.words) + words) break;
    Buffer next; if (!createBuffer(more * 4, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, MemKind::Upload, next)) break;
    if (a.words) { std::memcpy(next.map, a.buffer.map, size_t(a.words) * 4); Buffer old = a.buffer; later([this, old]() mutable { destroyBuffer(old); }); }
    a.buffer = next; give(a, a.words, uint32_t(more) - a.words); a.words = uint32_t(more);
  }
  if (!m_full) { m_full = true; logf("the scene does not fit into this GPU's buffers, so some of it is left out"); }
  return ~0u;
}
void Renderer::give(Arena& a, uint32_t at, uint32_t words) {
  if (at == ~0u || !words) return;
  words = (words + 3) & ~3u; auto it = std::lower_bound(a.free.begin(), a.free.end(), std::make_pair(at, 0u)); it = a.free.insert(it, { at, words });
  if (it + 1 != a.free.end() && it->first + it->second == (it + 1)->first) { it->second += (it + 1)->second; a.free.erase(it + 1); }
  if (it != a.free.begin() && (it - 1)->first + (it - 1)->second == it->first) { (it - 1)->second += it->second; a.free.erase(it); }
}

// Keeps a texture as words, with mips made here. Large ones start at a smaller mip, because the buffer is limited and so is the cache.
Texture* Renderer::createTexels(uint32_t w, uint32_t h, VkFormat format, const uint8_t* data) {
  const bool swap = format == VK_FORMAT_B8G8R8A8_UNORM || format == VK_FORMAT_B8G8R8A8_SRGB, srgb = format == VK_FORMAT_R8G8B8A8_SRGB || format == VK_FORMAT_B8G8R8A8_SRGB;
  std::vector<uint32_t> level(size_t(w) * h), all; std::memcpy(level.data(), data, level.size() * 4);
  if (swap) for (uint32_t& p : level) p = (p & 0xff00ff00u) | (p >> 16 & 0xffu) | (p & 0xffu) << 16;
  uint32_t mips = 0, width = 0, height = 0;
  for (uint32_t x = w, y = h;; ) {
    if (std::max(x, y) <= kSoftTextureSize) { if (!mips++) { width = x; height = y; } all.insert(all.end(), level.begin(), level.end()); }
    if (x == 1 && y == 1) break;
    const uint32_t nx = std::max(1u, x / 2), ny = std::max(1u, y / 2); std::vector<uint32_t> next(size_t(nx) * ny);
    for (uint32_t j = 0; j < ny; ++j) for (uint32_t i = 0; i < nx; ++i) {
      const uint32_t x0 = std::min(i * 2, x - 1), x1 = std::min(i * 2 + 1, x - 1), y0 = std::min(j * 2, y - 1), y1 = std::min(j * 2 + 1, y - 1);
      const uint32_t p[4] = { level[y0 * x + x0], level[y0 * x + x1], level[y1 * x + x0], level[y1 * x + x1] }; uint32_t out = 0;
      for (int c = 0; c < 32; c += 8) out |= (((p[0] >> c & 255) + (p[1] >> c & 255) + (p[2] >> c & 255) + (p[3] >> c & 255) + 2) / 4) << c;
      next[j * nx + i] = out;
    }
    level.swap(next); x = nx; y = ny;
  }
  const uint32_t at = take(m_texels, uint32_t(all.size())); if (at == ~0u) return nullptr;
  std::memcpy(wordsOf(m_texels) + at, all.data(), all.size() * 4);
  auto* t = new Texture; t->format = format; t->width = w; t->height = h; t->mips = mips; t->texelsAt = at; t->texelWords = uint32_t(all.size()); t->srgb = srgb;
  t->slot = m_freeSlots.back(); m_freeSlots.pop_back();
  m_textureTable.resize(kSoftTextures * 4); uint32_t* row = &m_textureTable[size_t(t->slot) * 4]; row[0] = at; row[1] = width | height << 16; row[2] = mips; row[3] = srgb;
  return t;
}

void Renderer::buildTrees(uint32_t budget) {
  ScopedCpuProfileZoneN("Build trees");
  budget = std::min(budget, kSoftTriangles); uint32_t used = 0; size_t n = 0;
  while (n < m_unbuilt.size() && (n == 0 || used + m_unbuilt[n]->triangles <= budget)) used += m_unbuilt[n++]->triangles;
  std::vector<Mesh*> batch(m_unbuilt.begin(), m_unbuilt.begin() + long(n)); m_unbuilt.erase(m_unbuilt.begin(), m_unbuilt.begin() + long(n));
  for (Mesh* m : batch) {
    struct Triangle { float a[3], e1[3], e2[3]; uint32_t surface, number, pad; }; static_assert(sizeof(Triangle) == 48, "12 words, as in soft_trace.glsl");
    std::vector<Triangle> triangles; std::vector<Box> boxes; triangles.reserve(m->triangles); boxes.reserve(m->triangles);
    for (uint32_t s = 0; s < m->surfaces.size(); ++s) for (uint32_t i = 0; i + 2 < m->surfaces[s].indexCount; i += 3) {
      const SurfaceRange& r = m->surfaces[s]; const uint32_t* k = &m->softIndices[r.firstIndex + i]; const float *a = m->softVertices[r.firstVertex + k[0]].pos, *b = m->softVertices[r.firstVertex + k[1]].pos, *c = m->softVertices[r.firstVertex + k[2]].pos;
      Triangle t{}; Box box; box.add(a); box.add(b); box.add(c); for (int x = 0; x < 3; ++x) { t.a[x] = a[x]; t.e1[x] = b[x] - a[x]; t.e2[x] = c[x] - a[x]; } t.surface = s; t.number = i / 3;
      triangles.push_back(t); boxes.push_back(box);
    }
    const Tree tree = buildTree(boxes, 3); const uint32_t vertexWords = uint32_t(m->softVertices.size()) * 8, indexWords = uint32_t(m->softIndices.size()), nodeWords = uint32_t(tree.nodes.size());
    m->words = vertexWords + indexWords + nodeWords + uint32_t(triangles.size()) * 12; const uint32_t at = take(m_scene, m->words);
    if (at == ~0u) { m->words = 0; m->softVertices.clear(); m->softIndices.clear(); continue; }
    uint32_t* w = wordsOf(m_scene) + at; m->vertexBase = at; m->indexBase = at + vertexWords; m->nodesAt = at + vertexWords + indexWords; m->trianglesAt = m->nodesAt + nodeWords; m->root = tree.root;
    std::memcpy(w, m->softVertices.data(), size_t(vertexWords) * 4); std::memcpy(w + vertexWords, m->softIndices.data(), size_t(indexWords) * 4); std::memcpy(w + vertexWords + indexWords, tree.nodes.data(), size_t(nodeWords) * 4);
    auto* to = reinterpret_cast<Triangle*>(w + vertexWords + indexWords + nodeWords); for (uint32_t e : tree.order) *to++ = triangles[e];
    m->ready = true; std::vector<Vertex>().swap(m->softVertices); std::vector<uint32_t>().swap(m->softIndices);
  }
}

// Writes the frame's surfaces, materials, lights and instances behind each other, with the tree over the instances.
bool Renderer::fillTables(FrameInput& in) {
  ScopedCpuProfileZoneN("Fill tables");
  std::vector<Box> boxes;
  for (const InstanceInput& i : in.instances) {
    Box b; const Box& m = i.mesh->bounds;
    for (int c = 0; c < 8; ++c) { const float p[3] = { c & 1 ? m.hi[0] : m.lo[0], c & 2 ? m.hi[1] : m.lo[1], c & 4 ? m.hi[2] : m.lo[2] }; float q[3]; for (int k = 0; k < 3; ++k) q[k] = i.transform[k][0] * p[0] + i.transform[k][1] * p[1] + i.transform[k][2] * p[2] + i.transform[k][3]; b.add(q); }
    boxes.push_back(b);
  }
  const Tree tree = buildTree(boxes, 1);
  const uint32_t surfaces = uint32_t(in.surfaces.size()) * 20, materials = uint32_t(in.materials.size()) * 32, lights = uint32_t(in.lights.size()) * 24, instances = uint32_t(in.instances.size()) * 32, nodes = uint32_t(tree.nodes.size()), textures = uint32_t(m_textureTable.size());
  const uint32_t words = surfaces + materials + lights + instances + nodes + textures + 4;
  if (words > m_tablesWords) { give(m_scene, m_tablesAt, m_tablesWords); m_tablesWords = 0; const uint32_t at = take(m_scene, words + words / 2); if (at == ~0u) return false; m_tablesAt = at; m_tablesWords = words + words / 2; }
  if (!m_texels.words && take(m_texels, 4) == ~0u) return false;            // the shader's buffer cannot be empty
  uint32_t at = m_tablesAt; auto put = [&](const void* data, uint32_t n) { if (n) std::memcpy(wordsOf(m_scene) + at, data, size_t(n) * 4); const uint32_t was = at; at += n; return was; };
  GpuFrame& f = in.frame; f.tables[0] = put(in.surfaces.data(), surfaces); f.tables[1] = put(in.materials.data(), materials); f.tables[2] = put(in.lights.data(), lights);
  std::vector<uint32_t> list; list.reserve(instances);
  for (uint32_t e : tree.order) {
    const InstanceInput& i = in.instances[e]; const auto& m = i.transform; uint32_t row[32] = {}; std::memcpy(row, m, 48);
    const float c[3][3] = { { m[1][1] * m[2][2] - m[1][2] * m[2][1], m[0][2] * m[2][1] - m[0][1] * m[2][2], m[0][1] * m[1][2] - m[0][2] * m[1][1] }, { m[1][2] * m[2][0] - m[1][0] * m[2][2], m[0][0] * m[2][2] - m[0][2] * m[2][0], m[0][2] * m[1][0] - m[0][0] * m[1][2] }, { m[1][0] * m[2][1] - m[1][1] * m[2][0], m[0][1] * m[2][0] - m[0][0] * m[2][1], m[0][0] * m[1][1] - m[0][1] * m[1][0] } };
    const float det = m[0][0] * c[0][0] + m[0][1] * c[1][0] + m[0][2] * c[2][0], inverse = det != 0 ? 1 / det : 0; float back[3][4];
    for (int y = 0; y < 3; ++y) { for (int x = 0; x < 3; ++x) back[y][x] = c[y][x] * inverse; back[y][3] = -(back[y][0] * m[0][3] + back[y][1] * m[1][3] + back[y][2] * m[2][3]); }
    std::memcpy(row + 12, back, 48); row[24] = i.firstSurface; row[25] = i.mask; row[26] = (i.opaque ? 1u : 0u) | (i.doubleSided ? 2u : 0u) | (det < 0 ? 4u : 0u); row[27] = i.mesh->nodesAt; row[28] = i.mesh->trianglesAt; row[29] = i.mesh->root;
    list.insert(list.end(), row, row + 32);
  }
  f.tables[3] = put(list.data(), instances); f.soft[0] = tree.root; f.soft[1] = put(tree.nodes.data(), nodes); f.soft[2] = put(m_textureTable.data(), textures);
  return true;
}

// ---------------------------------------------------------------- frame

// For the tests: REMIX_MOBILE_STUCK_GPU=20 acts as if the 20th frame never came back.
static bool stuckOnPurpose() {
  static const char* const frame = std::getenv("REMIX_MOBILE_STUCK_GPU");
  static long left = frame ? std::strtol(frame, nullptr, 10) : 0;
  return left && !--left;
}

// For the tests: REMIX_MOBILE_LOSE_GPU=20,8 loses the GPU in the 20th frame, and again 8 frames later.
static bool loseOnPurpose() {
  static const char* plan = std::getenv("REMIX_MOBILE_LOSE_GPU"); static long left = plan ? std::strtol(plan, const_cast<char**>(&plan), 10) : 0;
  if (!left || --left) return false;
  left = *plan == ',' ? std::strtol(plan + 1, const_cast<char**>(&plan), 10) : 0;
  return true;
}

// How long the frame on the GPU may still take, in nanoseconds, before the GPU counts as stuck.
uint64_t Renderer::frameTimeLeft() const {
  // The first frames can include work that the driver put off, such as compiling shaders. A software driver is slow at everything.
  const std::chrono::seconds limit(m_props.deviceType == VK_PHYSICAL_DEVICE_TYPE_CPU ? 600 : m_next < 8 ? 20 : 5);
  return uint64_t(std::max<int64_t>(0, std::chrono::nanoseconds(m_submitted + limit - std::chrono::steady_clock::now()).count()));
}

bool Renderer::idleWithin(uint32_t milliseconds) {
  const uint64_t left = m_inFlight ? frameTimeLeft() : 0;
  return !left || vkWaitForFences(m_dev, 1, &m_fence, VK_TRUE, std::min<uint64_t>(left, milliseconds * 1000000ull)) != VK_TIMEOUT;
}

void Renderer::step(const char* name) {
  if (m_queries && m_steps.size() < kMostSteps) {
    vkCmdWriteTimestamp(m_cmd, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, m_queries, uint32_t(2 + m_steps.size()));
    m_steps.push_back(name);
  }
}

// The step that the GPU has begun and not ended. A step in several parts also says in which part.
std::string Renderer::stepOnGpu() const {
  std::lock_guard<std::mutex> l(*m_stepLock);
  if (!m_queries || m_steps.empty()) {
    return {};
  }
  uint64_t start[2] = {};
  vkGetQueryPoolResults(m_dev, m_queries, 0, 1, sizeof(start), start, sizeof(start), VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WITH_AVAILABILITY_BIT);
  if (!start[1] || start[0] <= m_lastTick) {
    return "the GPU has not begun the frame";
  }
  for (size_t i = 0; i < m_steps.size(); ++i) {
    uint64_t end[2] = {};
    vkGetQueryPoolResults(m_dev, m_queries, uint32_t(2 + i), 1, sizeof(end), end, sizeof(end), VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WITH_AVAILABILITY_BIT);
    if (end[1] && end[0] >= start[0]) {
      continue;
    }
    size_t part = 1, parts = 0;
    for (size_t k = 0; k < m_steps.size(); ++k) {
      if (m_steps[k] == m_steps[i]) {
        ++parts;
        part += k < i;
      }
    }
    char text[160];
    std::snprintf(text, sizeof(text), parts > 1 ? "the GPU is in \"%s\", part %zu of %zu" : "the GPU is in \"%s\"", m_steps[i], part, parts);
    return text;
  }
  return "the GPU has done every step of the frame";
}

// What the driver knows about a lost device, with the buffer behind each address.
std::string Renderer::driverFault() const {
  if (!m_faultInfo) {
    return {};
  }
  VkDeviceFaultCountsEXT counts{ VK_STRUCTURE_TYPE_DEVICE_FAULT_COUNTS_EXT };
  if (m_faultInfo(m_dev, &counts, nullptr) < 0) {
    return {};
  }
  std::vector<VkDeviceFaultAddressInfoEXT> addresses(counts.addressInfoCount);
  std::vector<VkDeviceFaultVendorInfoEXT> vendor(counts.vendorInfoCount);
  counts.vendorBinarySize = 0;
  VkDeviceFaultInfoEXT info{ VK_STRUCTURE_TYPE_DEVICE_FAULT_INFO_EXT };
  info.pAddressInfos = addresses.data();
  info.pVendorInfos = vendor.data();
  if (m_faultInfo(m_dev, &counts, &info) < 0) {
    return {};
  }
  std::string text = std::string("the driver says \"") + info.description + "\"";
  char line[256];
  for (uint32_t i = 0; i < std::min(counts.addressInfoCount, 4u); ++i) {
    static const char* const kinds[] = { "unknown access", "bad read", "bad write", "bad execute", "instruction at", "bad instruction at", "faulty instruction at" };
    const VkDeviceFaultAddressInfoEXT& a = addresses[i];
    std::snprintf(line, sizeof(line), "; %s 0x%llx", kinds[std::min<uint32_t>(a.addressType, 6)], static_cast<unsigned long long>(a.reportedAddress));
    text += line;
    auto held = m_addresses.upper_bound(a.reportedAddress);
    if (held == m_addresses.begin()) {
      continue;
    }
    --held;
    const Held& b = held->second;
    const VkDeviceSize past = a.reportedAddress - held->first;
    if (past < b.size + 65536) {
      const char* kind = b.usage & VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR ? "an acceleration structure" : b.usage & VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR ? "a mesh" : "a buffer";
      std::snprintf(line, sizeof(line), " (%llu bytes into %s of %llu%s)", static_cast<unsigned long long>(past), kind, static_cast<unsigned long long>(b.size), b.freed ? ", which was given back" : "");
      text += line;
    }
  }
  for (uint32_t i = 0; i < std::min(counts.vendorInfoCount, 3u); ++i) {
    std::snprintf(line, sizeof(line), "; %.120s (%llu, %llu)", vendor[i].description, static_cast<unsigned long long>(vendor[i].vendorFaultCode), static_cast<unsigned long long>(vendor[i].vendorFaultData));
    text += line;
  }
  return text;
}

std::string Renderer::trouble() const {
  const std::string where = stepOnGpu(), why = m_lost && !m_stuck ? driverFault() : std::string();
  return where + (where.empty() || why.empty() ? "" : "; ") + why;
}

void Renderer::finishFrame() {
  ScopedCpuProfileZoneN("Wait for the GPU");
  if (m_inFlight) {
    VkResult r = vkWaitForFences(m_dev, 1, &m_fence, VK_TRUE, frameTimeLeft());
    if (stuckOnPurpose()) r = VK_TIMEOUT;
    if (r == VK_TIMEOUT) { char why[80]; std::snprintf(why, sizeof(why), "the GPU did not finish a frame in %.0f s", std::chrono::duration<double>(std::chrono::steady_clock::now() - m_submitted).count()); m_error = why; logf("%s", why); m_lost = m_stuck = true; return; }
    else if (!check(r, "vkWaitForFences")) m_lost = true;
    if (loseOnPurpose()) { check(VK_ERROR_DEVICE_LOST, "vkWaitForFences"); }
    m_inFlight = false; m_done = m_pending;
    recorder::finished();
    if (const auto* sums = static_cast<const uint32_t*>(m_output[m_done.index & 1].map)) {
      if (m_pickAt) { m_picked = sums[m_pickAt]; m_pickedFrame = m_done.index; }
      sums += size_t(m_done.width) * m_done.height; m_meter = {};
      m_meter.valid = sums[1] > 1024; if (m_meter.valid) m_meter.mean = std::exp2(float(double(sums[0]) / 64 / (double(sums[1]) / 1024)) - 20) / m_pendingScale;
      if (sums[3]) m_meter.coverage = float(double(sums[2]) / double(sums[3]));
    }
    uint64_t ticks[2 + kMostSteps];
    if (m_queries && vkGetQueryPoolResults(m_dev, m_queries, 0, uint32_t(2 + m_steps.size()), sizeof(ticks), ticks, 8, VK_QUERY_RESULT_64_BIT) == VK_SUCCESS) {
      const double toMs = double(m_props.limits.timestampPeriod) * 1e-6;
      m_gpuMs = float(double(ticks[1] - ticks[0]) * toMs);
      m_lastTick = m_lost ? m_lastTick : ticks[1];
      m_stepMs.clear();
      for (size_t i = 0; i < m_steps.size(); ++i) {
        const float ms = float(double(ticks[2 + i] - (i ? ticks[1 + i] : ticks[0])) * toMs);
        const auto same = std::find_if(m_stepMs.begin(), m_stepMs.end(), [&](const auto& s) { return s.first == m_steps[i]; });
        if (same == m_stepMs.end()) {
          m_stepMs.push_back({ m_steps[i], ms });
        } else {
          same->second += ms;
        }
      }
      for (auto it = m_addresses.begin(); it != m_addresses.end();) {
        it = it->second.freed && m_next - it->second.freed > 120 ? m_addresses.erase(it) : std::next(it);
      }
    }
  }
  std::vector<std::function<void()>> trash; trash.swap(m_trash);
  for (auto& fn : trash) fn();
}

void Renderer::barrier(VkPipelineStageFlags src, VkAccessFlags srcAccess, VkPipelineStageFlags dst, VkAccessFlags dstAccess) {
  VkMemoryBarrier b{ VK_STRUCTURE_TYPE_MEMORY_BARRIER, nullptr, srcAccess, dstAccess };
  vkCmdPipelineBarrier(m_cmd, src, dst, 0, 1, &b, 0, nullptr, 0, nullptr);
}

static void imageBarrier(VkCommandBuffer cmd, VkImage image, uint32_t mip, uint32_t count, VkImageLayout from, VkImageLayout to,
                         VkPipelineStageFlags src, VkAccessFlags srcAccess, VkPipelineStageFlags dst, VkAccessFlags dstAccess) {
  VkImageMemoryBarrier b{ VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, nullptr, srcAccess, dstAccess, from, to, VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, image, { VK_IMAGE_ASPECT_COLOR_BIT, mip, count, 0, 1 } };
  vkCmdPipelineBarrier(cmd, src, dst, 0, 0, nullptr, 0, nullptr, 1, &b);
}

void Renderer::recordUploads() {
  const auto T = VK_PIPELINE_STAGE_TRANSFER_BIT; const auto C = VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
  for (Upload& u : m_uploads) {
    Texture* t = u.texture; VkImage img = t->image.handle;
    imageBarrier(m_cmd, img, 0, t->mips, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, 0, T, VK_ACCESS_TRANSFER_WRITE_BIT);
    vkCmdCopyBufferToImage(m_cmd, u.staging.handle, img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, uint32_t(u.regions.size()), u.regions.data());
    if (u.generate) {
      for (uint32_t m = 1; m < t->mips; ++m) {
        imageBarrier(m_cmd, img, m - 1, 1, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, T, VK_ACCESS_TRANSFER_WRITE_BIT, T, VK_ACCESS_TRANSFER_READ_BIT);
        auto extent = [&](uint32_t level) { return VkOffset3D{ int32_t(std::max(1u, t->width >> level)), int32_t(std::max(1u, t->height >> level)), 1 }; };
        VkImageBlit r{ { VK_IMAGE_ASPECT_COLOR_BIT, m - 1, 0, 1 }, { {}, extent(m - 1) }, { VK_IMAGE_ASPECT_COLOR_BIT, m, 0, 1 }, { {}, extent(m) } };
        vkCmdBlitImage(m_cmd, img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &r, VK_FILTER_LINEAR);
      }
      if (t->mips > 1) imageBarrier(m_cmd, img, 0, t->mips - 1, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, T, VK_ACCESS_TRANSFER_READ_BIT, C, VK_ACCESS_SHADER_READ_BIT);
      imageBarrier(m_cmd, img, t->mips - 1, 1, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, T, VK_ACCESS_TRANSFER_WRITE_BIT, C, VK_ACCESS_SHADER_READ_BIT);
    } else {
      imageBarrier(m_cmd, img, 0, t->mips, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, T, VK_ACCESS_TRANSFER_WRITE_BIT, C, VK_ACCESS_SHADER_READ_BIT);
    }
    VkDescriptorImageInfo ii{ VK_NULL_HANDLE, t->image.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
    VkWriteDescriptorSet w[2];
    for (int s = 0; s < 2; ++s) w[s] = { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, m_sets[s], 17, t->slot, 1, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, &ii, nullptr, nullptr };
    vkUpdateDescriptorSets(m_dev, 2, w, 0, nullptr);
    Buffer staging = u.staging; later([this, staging]() mutable { destroyBuffer(staging); });
  }
  m_uploads.clear();
  recordReads();
}

bool Renderer::readMesh(const Mesh& m, std::vector<Vertex>& vertices, std::vector<uint32_t>& indices) {
  size_t v = 0, i = 0; for (const SurfaceRange& s : m.surfaces) { v = std::max<size_t>(v, size_t(s.firstVertex) + s.vertexCount); i = std::max<size_t>(i, size_t(s.firstIndex) + s.indexCount); }
  if (!m.softVertices.empty()) { vertices = m.softVertices; indices = m.softIndices; return true; }
  const char *from = nullptr, *order = nullptr;
  if (m_soft) { if (m.words) { from = reinterpret_cast<const char*>(wordsOf(m_scene) + m.vertexBase); order = reinterpret_cast<const char*>(wordsOf(m_scene) + m.indexBase); } }
  else if (m.geometry.map) { from = static_cast<const char*>(m.geometry.map); order = from + m.indexOffset; }
  if (!from) return false;
  vertices.resize(v); indices.resize(i); std::memcpy(vertices.data(), from, v * sizeof(Vertex)); std::memcpy(indices.data(), order, i * 4); return true;
}

std::shared_ptr<TextureRead> Renderer::readLater(Texture* texture) {
  auto read = std::make_shared<TextureRead>();
  read->texture = texture;
  if (!m_soft) {
    m_reads.push_back(read);
  }
  return read;
}

void Renderer::recordReads() {
  constexpr VkDeviceSize kPerFrame = 8u << 20;
  VkDeviceSize bytes = 0;
  size_t taken = 0;
  const auto T = VK_PIPELINE_STAGE_TRANSFER_BIT;
  const auto C = VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
  for (; taken < m_reads.size() && bytes < kPerFrame; ++taken) {
    TextureRead& r = *m_reads[taken];
    if (r.failed) {
      continue;
    }
    const Texture& t = *r.texture;
    const VkDeviceSize size = VkDeviceSize(t.width) * t.height * 4;
    r.swap = t.format == VK_FORMAT_B8G8R8A8_UNORM || t.format == VK_FORMAT_B8G8R8A8_SRGB;
    const bool plain = r.swap || t.format == VK_FORMAT_R8G8B8A8_UNORM || t.format == VK_FORMAT_R8G8B8A8_SRGB;
    VkFormatProperties p;
    vkGetPhysicalDeviceFormatProperties(m_phys, t.format, &p);
    // The GPU unpacks a compressed texture. The colors stay as they are stored, because both sides are read as sRGB or neither is.
    const bool blit = !plain && (p.optimalTilingFeatures & VK_FORMAT_FEATURE_BLIT_SRC_BIT);
    const auto usage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    r.failed = (plain ? !(p.optimalTilingFeatures & VK_FORMAT_FEATURE_TRANSFER_SRC_BIT) : !blit) || !createBuffer(size, VK_BUFFER_USAGE_TRANSFER_DST_BIT, MemKind::Readback, r.buffer)
      || (blit && !createImage(t.width, t.height, 1, t.linear ? VK_FORMAT_R8G8B8A8_SRGB : VK_FORMAT_R8G8B8A8_UNORM, usage, r.between));
    if (r.failed) {
      continue;
    }
    bytes += size;
    const VkImage from = t.image.handle;
    imageBarrier(m_cmd, from, 0, 1, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, C | T, VK_ACCESS_SHADER_READ_BIT, T, VK_ACCESS_TRANSFER_READ_BIT);
    VkBufferImageCopy copy{};
    copy.imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
    copy.imageExtent = { t.width, t.height, 1 };
    if (blit) {
      const VkOffset3D end{ int32_t(t.width), int32_t(t.height), 1 };
      const VkImageBlit b{ copy.imageSubresource, { {}, end }, copy.imageSubresource, { {}, end } };
      imageBarrier(m_cmd, r.between.handle, 0, 1, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, 0, T, VK_ACCESS_TRANSFER_WRITE_BIT);
      vkCmdBlitImage(m_cmd, from, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, r.between.handle, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &b, VK_FILTER_NEAREST);
      imageBarrier(m_cmd, r.between.handle, 0, 1, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, T, VK_ACCESS_TRANSFER_WRITE_BIT, T, VK_ACCESS_TRANSFER_READ_BIT);
    }
    vkCmdCopyImageToBuffer(m_cmd, blit ? r.between.handle : from, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, r.buffer.handle, 1, &copy);
    imageBarrier(m_cmd, from, 0, 1, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, T, VK_ACCESS_TRANSFER_READ_BIT, C, VK_ACCESS_SHADER_READ_BIT);
    barrier(T, VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_HOST_BIT, VK_ACCESS_HOST_READ_BIT);
    r.frame = m_next;
  }
  m_reads.erase(m_reads.begin(), m_reads.begin() + std::ptrdiff_t(taken));
}

bool Renderer::takeRead(TextureRead& r, uint32_t& width, uint32_t& height, std::vector<uint8_t>& rgba) {
  if (m_soft) {
    return readTexture(*r.texture, width, height, rgba);
  }
  if (r.failed || m_lost || !r.buffer.map) {
    return false;
  }
  width = r.texture->width;
  height = r.texture->height;
  rgba.resize(size_t(width) * height * 4);
  std::memcpy(rgba.data(), r.buffer.map, rgba.size());
  for (size_t i = 0; r.swap && i < rgba.size(); i += 4) {
    std::swap(rgba[i], rgba[i + 2]);
  }
  return true;
}

void Renderer::endRead(TextureRead& r) {
  r.failed = true;                                                      // if it still waits for its turn
  auto free_ = [this, buffer = r.buffer, between = r.between]() mutable {
    destroyBuffer(buffer);
    destroyImage(between);
  };
  if (r.frame && m_inFlight && m_done.index < r.frame) {
    later(free_);
  } else {
    free_();
  }
  r.buffer = {};
  r.between = {};
}

bool Renderer::readTexture(const Texture& t, uint32_t& width, uint32_t& height, std::vector<uint8_t>& rgba) {
  ScopedCpuProfileZoneN("Read texture back");
  if (t.texelWords) { // the largest level that was kept
    const uint32_t* row = &m_textureTable[size_t(t.slot) * 4]; width = row[1] & 0xffffu; height = row[1] >> 16; rgba.resize(size_t(width) * height * 4); std::memcpy(rgba.data(), wordsOf(m_texels) + t.texelsAt, rgba.size()); return true;
  }
  const bool swap = t.format == VK_FORMAT_B8G8R8A8_UNORM || t.format == VK_FORMAT_B8G8R8A8_SRGB; if (!swap && t.format != VK_FORMAT_R8G8B8A8_UNORM && t.format != VK_FORMAT_R8G8B8A8_SRGB) return false;
  for (const Upload& u : m_uploads) if (u.texture == &t) return false;
  VkFormatProperties p; vkGetPhysicalDeviceFormatProperties(m_phys, t.format, &p); if (!(p.optimalTilingFeatures & VK_FORMAT_FEATURE_TRANSFER_SRC_BIT)) return false;
  width = t.width; height = t.height; Buffer to; if (!createBuffer(VkDeviceSize(width) * height * 4, VK_BUFFER_USAGE_TRANSFER_DST_BIT, MemKind::Readback, to)) return false;
  VkCommandBufferBeginInfo bi{ VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, nullptr, VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT, nullptr }; bool ok = check(vkBeginCommandBuffer(m_cmd, &bi), "vkBeginCommandBuffer");
  if (ok) {
    const auto T = VK_PIPELINE_STAGE_TRANSFER_BIT, C = VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
    imageBarrier(m_cmd, t.image.handle, 0, 1, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, C, VK_ACCESS_SHADER_READ_BIT, T, VK_ACCESS_TRANSFER_READ_BIT);
    VkBufferImageCopy r{}; r.imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 }; r.imageExtent = { width, height, 1 }; vkCmdCopyImageToBuffer(m_cmd, t.image.handle, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, to.handle, 1, &r);
    imageBarrier(m_cmd, t.image.handle, 0, 1, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, T, VK_ACCESS_TRANSFER_READ_BIT, C, VK_ACCESS_SHADER_READ_BIT);
    barrier(T, VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_HOST_BIT, VK_ACCESS_HOST_READ_BIT);
    VkSubmitInfo si{ VK_STRUCTURE_TYPE_SUBMIT_INFO }; si.commandBufferCount = 1; si.pCommandBuffers = &m_cmd; vkResetFences(m_dev, 1, &m_fence);
    ok = check(vkEndCommandBuffer(m_cmd), "vkEndCommandBuffer") && check(vkQueueSubmit(m_queue, 1, &si, m_fence), "vkQueueSubmit") && check(vkWaitForFences(m_dev, 1, &m_fence, VK_TRUE, 30000000000ull), "vkWaitForFences");
  }
  if (ok) { rgba.resize(size_t(width) * height * 4); std::memcpy(rgba.data(), to.map, rgba.size()); if (swap) for (size_t i = 0; i < rgba.size(); i += 4) std::swap(rgba[i], rgba[i + 2]); }
  destroyBuffer(to); return ok;
}

void Renderer::buildMeshes(uint32_t budget) {
  ScopedCpuProfileZoneN("Prepare new meshes");
  if (m_soft) { buildTrees(budget); return; }
  uint32_t used = 0; size_t n = 0;
  while (n < m_unbuilt.size() && (n == 0 || used + m_unbuilt[n]->triangles <= budget)) used += m_unbuilt[n++]->triangles;
  std::vector<Mesh*> batch(m_unbuilt.begin(), m_unbuilt.begin() + n);
  m_unbuilt.erase(m_unbuilt.begin(), m_unbuilt.begin() + n);
  for (Mesh* mesh : batch) {
    std::vector<VkAccelerationStructureGeometryKHR> geo; std::vector<uint32_t> counts;
    for (const SurfaceRange& s : mesh->surfaces) { geo.push_back({ VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR, nullptr, VK_GEOMETRY_TYPE_TRIANGLES_KHR, {}, 0 }); counts.push_back(s.indexCount / 3);
      auto& t = geo.back().geometry.triangles; t = { VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_TRIANGLES_DATA_KHR }; t.vertexFormat = VK_FORMAT_R32G32B32_SFLOAT; t.vertexStride = sizeof(Vertex); t.maxVertex = s.vertexCount - 1; t.indexType = VK_INDEX_TYPE_UINT32; }
    VkAccelerationStructureBuildGeometryInfoKHR bi{ VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR };
    bi.type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR; bi.flags = m_gentle ? VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_BUILD_BIT_KHR : VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR; bi.geometryCount = uint32_t(geo.size()); bi.pGeometries = geo.data();
    VkAccelerationStructureBuildSizesInfoKHR sz{ VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR };
    m_asSizes(m_dev, VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, &bi, counts.data(), &sz);
    if (!createBuffer(sz.accelerationStructureSize, VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR, MemKind::Gpu, mesh->asBuffer)) continue;
    VkAccelerationStructureCreateInfoKHR ci{ VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR, nullptr, 0, mesh->asBuffer.handle, 0, sz.accelerationStructureSize, VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR, 0 };
    if (!check(m_createAS(m_dev, &ci, nullptr, &mesh->blas), "vkCreateAccelerationStructureKHR")) { destroyBuffer(mesh->asBuffer); continue; }
    VkAccelerationStructureDeviceAddressInfoKHR ai{ VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_DEVICE_ADDRESS_INFO_KHR, nullptr, mesh->blas };
    mesh->blasAddress = m_asAddress(m_dev, &ai);
    m_building.push_back(mesh); mesh->ready = true;
  }
}

bool Renderer::recordBlasBuilds() {
  if (m_building.empty()) return true;
  size_t n = m_building.size();
  std::vector<std::vector<VkAccelerationStructureGeometryKHR>> geos(n); std::vector<std::vector<VkAccelerationStructureBuildRangeInfoKHR>> ranges(n);
  std::vector<VkAccelerationStructureBuildGeometryInfoKHR> infos(n); std::vector<const VkAccelerationStructureBuildRangeInfoKHR*> rangePtrs(n); std::vector<VkDeviceSize> scratch(n);
  VkDeviceSize total = 0;
  for (size_t i = 0; i < n; ++i) {
    Mesh* m = m_building[i]; std::vector<uint32_t> counts;
    for (const SurfaceRange& s : m->surfaces) {
      VkAccelerationStructureGeometryKHR g{ VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR }; g.geometryType = VK_GEOMETRY_TYPE_TRIANGLES_KHR; g.flags = VK_GEOMETRY_NO_DUPLICATE_ANY_HIT_INVOCATION_BIT_KHR;
      auto& t = g.geometry.triangles; t = { VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_TRIANGLES_DATA_KHR };
      t.vertexFormat = VK_FORMAT_R32G32B32_SFLOAT; t.vertexData.deviceAddress = m->geometry.address + s.firstVertex * sizeof(Vertex); t.vertexStride = sizeof(Vertex); t.maxVertex = s.vertexCount - 1;
      t.indexType = VK_INDEX_TYPE_UINT32; t.indexData.deviceAddress = m->geometry.address + m->indexOffset + s.firstIndex * 4ull;
      geos[i].push_back(g); counts.push_back(s.indexCount / 3); ranges[i].push_back({ s.indexCount / 3, 0, 0, 0 });
    }
    auto& bi = infos[i]; bi = { VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR };
    bi.type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR; bi.flags = m_gentle ? VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_BUILD_BIT_KHR : VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR; bi.mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
    bi.dstAccelerationStructure = m->blas; bi.geometryCount = uint32_t(geos[i].size()); bi.pGeometries = geos[i].data(); rangePtrs[i] = ranges[i].data();
    VkAccelerationStructureBuildSizesInfoKHR sz{ VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR };
    m_asSizes(m_dev, VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, &bi, counts.data(), &sz);
    scratch[i] = total; total += alignUp(sz.buildScratchSize, m_scratchAlign);
  }
  if (!reserve(m_scratch, total, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, MemKind::Gpu, m_scratchAlign)) return false;
  for (size_t i = 0; i < n; ++i) infos[i].scratchData.deviceAddress = m_scratch.address + scratch[i];
  if (!m_gentle) {
    // In several jobs when there is much to build, such as at the start of a level.
    constexpr uint64_t kTrianglesPerJob = 100000;
    uint64_t triangles = 0;
    size_t first = 0;
    for (size_t i = 0; i < n; ++i) {
      for (const auto& r : ranges[i]) {
        triangles += r.primitiveCount;
      }
      if (triangles < kTrianglesPerJob && i + 1 < n) {
        continue;
      }
      m_buildAS(m_cmd, uint32_t(i + 1 - first), &infos[first], &rangePtrs[first]);
      first = i + 1;
      triangles = 0;
      if (first < n && !submitPiece(false)) {
        return false;
      }
    }
  } else for (size_t i = 0; i < n; ++i) {
    m_buildAS(m_cmd, 1, &infos[i], &rangePtrs[i]);
    barrier(VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR, VK_ACCESS_ACCELERATION_STRUCTURE_WRITE_BIT_KHR,
            VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR, VK_ACCESS_ACCELERATION_STRUCTURE_READ_BIT_KHR | VK_ACCESS_ACCELERATION_STRUCTURE_WRITE_BIT_KHR);
  }
  m_building.clear();
  barrier(VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR, VK_ACCESS_ACCELERATION_STRUCTURE_WRITE_BIT_KHR,
          VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR, VK_ACCESS_ACCELERATION_STRUCTURE_READ_BIT_KHR | VK_ACCESS_ACCELERATION_STRUCTURE_WRITE_BIT_KHR);
  return true;
}

bool Renderer::recordTlas(const FrameInput& in) {
  std::vector<VkAccelerationStructureInstanceKHR> list; list.reserve(in.instances.size());
  for (const InstanceInput& i : in.instances) {
    VkAccelerationStructureInstanceKHR a{};
    std::memcpy(&a.transform, i.transform, sizeof(a.transform));
    a.instanceCustomIndex = i.firstSurface; a.mask = i.mask; a.accelerationStructureReference = i.mesh->blasAddress;
    const auto& m = i.transform;
    float det = m[0][0] * (m[1][1] * m[2][2] - m[1][2] * m[2][1]) - m[0][1] * (m[1][0] * m[2][2] - m[1][2] * m[2][0]) + m[0][2] * (m[1][0] * m[2][1] - m[1][1] * m[2][0]);
    // Front means cross(e1, e2) points at the viewer in world space: clockwise in Remix's left-handed worlds, counter-clockwise in GL's
    // right-handed ones. Vulkan judges in object space, so a mirroring transform flips it.
    VkGeometryInstanceFlagsKHR f = det < 0 ? VK_GEOMETRY_INSTANCE_TRIANGLE_FRONT_COUNTERCLOCKWISE_BIT_KHR : 0;
    if (i.doubleSided) f |= VK_GEOMETRY_INSTANCE_TRIANGLE_FACING_CULL_DISABLE_BIT_KHR;
    a.flags = f | (i.opaque ? VK_GEOMETRY_INSTANCE_FORCE_OPAQUE_BIT_KHR : VK_GEOMETRY_INSTANCE_FORCE_NO_OPAQUE_BIT_KHR);
    list.push_back(a);
  }
  uint32_t count = uint32_t(list.size());
  if (!reserve(m_instanceBuf, std::max<size_t>(count, 1) * sizeof(list[0]), VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR, MemKind::Upload, 16)) return false;
  if (count) std::memcpy(m_instanceBuf.map, list.data(), count * sizeof(list[0]));
  VkAccelerationStructureGeometryKHR g{ VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR }; g.geometryType = VK_GEOMETRY_TYPE_INSTANCES_KHR;
  g.geometry.instances = { VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_INSTANCES_DATA_KHR }; g.geometry.instances.data.deviceAddress = m_instanceBuf.address;
  VkAccelerationStructureBuildGeometryInfoKHR bi{ VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR };
  bi.type = VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR; bi.flags = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR; bi.mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR; bi.geometryCount = 1; bi.pGeometries = &g;
  VkAccelerationStructureBuildSizesInfoKHR sz{ VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR };
  m_asSizes(m_dev, VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, &bi, &count, &sz);
  if (!m_tlas || m_tlasSize < sz.accelerationStructureSize) {
    if (m_tlas) m_destroyAS(m_dev, m_tlas, nullptr);
    m_tlas = VK_NULL_HANDLE; m_tlasSize = sz.accelerationStructureSize * 3 / 2;
    if (!reserve(m_tlasBuf, m_tlasSize, VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR, MemKind::Gpu)) return false;
    VkAccelerationStructureCreateInfoKHR ci{ VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR, nullptr, 0, m_tlasBuf.handle, 0, m_tlasSize, VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR, 0 };
    if (!check(m_createAS(m_dev, &ci, nullptr, &m_tlas), "vkCreateAccelerationStructureKHR")) return false;
  }
  // The BLAS builds of this command buffer may still use m_scratch, so growing it here has to keep the old one alive.
  if (m_scratch.size < sz.buildScratchSize) {
    Buffer old = m_scratch; m_scratch = {}; later([this, old]() mutable { destroyBuffer(old); });
    if (!reserve(m_scratch, sz.buildScratchSize, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, MemKind::Gpu, m_scratchAlign)) return false;
  }
  bi.dstAccelerationStructure = m_tlas; bi.scratchData.deviceAddress = m_scratch.address;
  VkAccelerationStructureBuildRangeInfoKHR range{ count, 0, 0, 0 }; const VkAccelerationStructureBuildRangeInfoKHR* pr = &range;
  m_buildAS(m_cmd, 1, &bi, &pr);
  barrier(VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR, VK_ACCESS_ACCELERATION_STRUCTURE_WRITE_BIT_KHR, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_ACCELERATION_STRUCTURE_READ_BIT_KHR);
  return true;
}

void Renderer::dropOldImages() {
  destroyImage(m_oldNormal);
  destroyImage(m_oldHistory);
  destroyBuffer(m_oldScreen);
  m_oldWidth = m_oldHeight = 0;
}

// The light of the last frame stays for one more frame, so that the picture does not start over with noise.
bool Renderer::resize(uint32_t w, uint32_t h) {
  dropOldImages();
  m_resetHistory |= m_resized;                                    // the frame of that change was never handed in
  if (w == m_width && h == m_height) return true;
  if (m_width && !m_resetHistory) {
    const uint32_t last = uint32_t(m_next & 1) ^ 1;
    if (m_images) {
      std::swap(m_oldNormal, m_normal[last]);
      std::swap(m_oldHistory, m_history[last]);
    } else {
      std::swap(m_oldScreen, m_screen);
    }
    m_oldWidth = m_width;
    m_oldHeight = m_height;
  }
  Image* all[] = { &m_light, &m_albedo, &m_base, &m_normal[0], &m_normal[1], &m_motion, &m_history[0], &m_history[1], &m_ping, &m_pong };
  for (Image* i : all) destroyImage(*i);
  m_width = m_height = 0;
  if (!m_images) { destroyBuffer(m_screen); if (!createBuffer((VkDeviceSize(w) * h * kStorageImages + VkDeviceSize(m_oldWidth) * m_oldHeight * 2) * 8, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT, MemKind::Gpu, m_screen)) return false; }
  else for (Image* i : all) if (!createImage(w, h, 1, i == &m_albedo ? VK_FORMAT_R8G8B8A8_UNORM : VK_FORMAT_R16G16B16A16_SFLOAT, VK_IMAGE_USAGE_STORAGE_BIT, *i)) return false;
  m_width = w; m_height = h; m_imagesNew = true;
  m_resized = true; m_resetHistory |= !m_oldWidth;
  m_sky->forgetImages();
  return true;
}

void Renderer::writeFrameDescriptors() {
  const uint32_t s = uint32_t(m_next & 1);
  VkDescriptorBufferInfo buf[6] = { { m_frameBuf.handle, 0, VK_WHOLE_SIZE }, {}, { m_surfaceBuf.handle, 0, VK_WHOLE_SIZE }, { m_materialBuf.handle, 0, VK_WHOLE_SIZE }, { m_lightBuf.handle, 0, VK_WHOLE_SIZE }, { m_output[s].handle, 0, VK_WHOLE_SIZE } };
  const Image* img[kStorageImages] = { &m_light, &m_albedo, &m_base, &m_normal[s], m_oldWidth ? &m_oldNormal : &m_normal[s ^ 1], &m_motion, m_oldWidth ? &m_oldHistory : &m_history[s ^ 1], &m_history[s], &m_ping, &m_pong };
  VkDescriptorImageInfo ii[kStorageImages];
  VkWriteDescriptorSetAccelerationStructureKHR as{ VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR, nullptr, 1, &m_tlas };
  std::vector<VkWriteDescriptorSet> w;
  if (m_soft) { buf[2].buffer = m_scene.buffer.handle; buf[3].buffer = m_texels.buffer.handle; }
  const VkDescriptorBufferInfo screen{ m_screen.handle, 0, VK_WHOLE_SIZE };
  for (uint32_t b = 0; b < 6; ++b) if (!m_soft || (b != 1 && b != 4))
    w.push_back({ VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, b == 1 ? &as : nullptr, m_sets[s], b, 0, 1, b == 0 ? VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER : b == 1 ? VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR : VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, nullptr, b == 1 ? nullptr : &buf[b], nullptr });
  if (!m_images) w.push_back({ VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, m_sets[s], 6, 0, 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, nullptr, &screen, nullptr });
  const VkDescriptorBufferInfo cache{ m_lightCache.handle, 0, VK_WHOLE_SIZE };
  if (!m_soft) w.push_back({ VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, m_sets[s], 21, 0, 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, nullptr, &cache, nullptr });
  for (uint32_t i = 0; m_images && i < kStorageImages; ++i) {
    ii[i] = { VK_NULL_HANDLE, img[i]->view, VK_IMAGE_LAYOUT_GENERAL };
    w.push_back({ VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, m_sets[s], 6 + i, 0, 1, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, &ii[i], nullptr, nullptr });
  }
  VkDescriptorImageInfo sky[2] = { { VK_NULL_HANDLE, m_environment.view, VK_IMAGE_LAYOUT_GENERAL }, { VK_NULL_HANDLE, m_cloudShadow.view, VK_IMAGE_LAYOUT_GENERAL } };
  for (uint32_t i = 0; i < 2; ++i) w.push_back({ VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, m_sets[s], 18 + i, 0, 1, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, &sky[i], nullptr, nullptr });
  const VkDescriptorImageInfo fog{ VK_NULL_HANDLE, m_fogOn ? m_fog->sum() : m_fog->view(), VK_IMAGE_LAYOUT_GENERAL };
  w.push_back({ VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, m_sets[s], 20, 0, 1, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, &fog, nullptr, nullptr });
  vkUpdateDescriptorSets(m_dev, uint32_t(w.size()), w.data(), 0, nullptr);
}

// Records the sky and adds its sun, moon and lightning to the frame's lights.
bool Renderer::beginSky(FrameInput& in) {
  GpuFrame& f = in.frame;
  const bool drawn = m_sky->update(in.numos, in.sync);
  if (!drawn) return false;
  const auto image = [](const Image& i, numos::Format format, uint32_t w, uint32_t h) { return SkyImage{ i.handle, format, w, h }; };
  const auto F16 = numos::Format::RGBA16Float; const uint32_t w = in.width, h = in.height;
  const SkyImages images{ image(m_environment, F16, kSkyMapSize, kSkyMapSize), image(m_cloudShadow, F16, kSkyMapSize, kSkyMapSize), image(m_ping, F16, w, h), image(m_pong, F16, w, h),
    image(m_albedo, numos::Format::RGBA8Unorm, w, h), image(m_base, F16, w, h), { image(m_normal[0], F16, w, h), image(m_normal[1], F16, w, h) } };
  in.sky.tlas = m_tlas; in.sky.width = w; in.sky.height = h; in.sky.cameraCut = m_resetHistory || m_oldWidth || (f.counts[3] & kFlagReset);
  SkyOutput out;
  if (!m_sky->begin(m_cmd, in.sky, images, out)) return false;
  const float scale = out.radianceScale;
  if (scale != m_radianceScale) { m_radianceScale = scale; f.counts[3] |= kFlagReset; }   // the light kept so far was in other units
  if (in.fallbackLight >= 0) { in.lights.erase(in.lights.begin() + in.fallbackLight); --f.counts[1]; }
  for (GpuLight& l : in.lights) for (int c = 0; c < 3; ++c) l.radianceType[c] *= scale;
  f.params[3] *= scale; f.glow[3] *= scale; in.exposure /= scale;
  for (const SkyLight& s : out.lights) {
    GpuLight l{};
    std::memcpy(l.radianceType, s.radiance, 12);
    if (s.distant) {
      l.radianceType[3] = 3; std::memcpy(l.dir, s.direction, 12); l.dir[3] = s.cosHalfAngle; l.shapeDir[0] = float(s.shadowChannel);
      in.lights.push_back(l); ++f.counts[1];
    } else {
      std::memcpy(l.posRadius, s.position, 12); l.posRadius[3] = s.radius; l.shapeDir[3] = -2;
      in.lights.insert(in.lights.begin() + f.counts[0], l); ++f.counts[0];
    }
  }
  f.meter[1] *= scale; f.meter[2] *= scale;
  std::memcpy(f.skySun, out.toSun, 12); std::memcpy(f.skyMoon, out.toMoon, 12); f.skySun[3] = 0.5f / out.shadowHalfExtent;
  f.counts[3] |= kFlagNumos;
  return true;
}

// Sends what was recorded so far to the GPU and goes on in another command buffer. Drivers stop a job that runs for some seconds, and the
// phone's own screen has to wait for each job.
bool Renderer::submitPiece(bool bindSet) {
  if (!check(vkEndCommandBuffer(m_cmd), "vkEndCommandBuffer")) return false;
  VkSubmitInfo si{ VK_STRUCTURE_TYPE_SUBMIT_INFO }; si.commandBufferCount = 1; si.pCommandBuffers = &m_cmd;
  if (!check(vkQueueSubmit(m_queue, 1, &si, VK_NULL_HANDLE), "vkQueueSubmit")) { m_lost = true; return false; }
  if (++m_cmdUsed == m_cmds.size()) {
    VkCommandBufferAllocateInfo ci{ VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, nullptr, m_cmdPool, VK_COMMAND_BUFFER_LEVEL_PRIMARY, 1 }; VkCommandBuffer more;
    if (!check(vkAllocateCommandBuffers(m_dev, &ci, &more), "vkAllocateCommandBuffers")) { m_lost = true; return false; }
    m_cmds.push_back(more);
  }
  m_cmd = m_cmds[m_cmdUsed];
  VkCommandBufferBeginInfo bi{ VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, nullptr, VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT, nullptr };
  if (!check(vkBeginCommandBuffer(m_cmd, &bi), "vkBeginCommandBuffer")) { m_lost = true; return false; }
  if (!bindSet) return true;
  vkCmdBindDescriptorSets(m_cmd, VK_PIPELINE_BIND_POINT_COMPUTE, m_layout, 0, 1, &m_sets[m_next & 1], 0, nullptr);
  return true;
}

bool Renderer::superResolutionSupported() {
  if (!m_super) {
    const auto shaders = !m_soft ? SuperResolution::Hardware : m_images ? SuperResolution::Software : SuperResolution::SoftwareScreenBuffer;
    m_super = std::make_unique<SuperResolution>(m_phys, m_dev, m_setLayout, shaders, m_images ? kStorageImages : 0);
  }
  return m_super->supported();
}

bool Renderer::superResolutionReady(bool wait) {
  return superResolutionSupported() && m_super->ready(wait);
}

bool Renderer::upscalerSupported() {
  if (!m_upscaler && m_images) {
    m_upscaler = std::make_unique<Upscaler>(m_phys, m_dev, m_setLayout, m_soft);
  }
  return m_upscaler && m_upscaler->supported();
}

bool Renderer::upscalerReady(bool wait) {
  return upscalerSupported() && m_upscaler->ready(wait);
}

// In how many jobs to trace the picture, so that none takes long. One, once the GPU has shown that it is fast enough.
uint32_t Renderer::piecesFor(const FrameInput& in) const {
  // The screen is drawn by the same GPU, and it only gets a turn between two jobs.
  constexpr float kPieceMs = 16; constexpr uint32_t kMost = 64;
  const float pixels = float(m_done.width) * float(m_done.height), ms = pixels > 0 ? m_gpuMs * float(in.width) * float(in.height) / pixels : 0;
  uint32_t pieces = 16;                               // the speed is not known yet
  if (m_next > 3 && ms > 0) pieces = uint32_t(std::clamp(std::ceil(ms / kPieceMs), 1.0f, float(kMost)));
  return std::min({ pieces << std::min(in.care, 3u), kMost, (in.height + 7) / 8 });
}

bool Renderer::render(FrameInput& in) {
  ScopedCpuProfileZoneN("Record the frame");
  if (!m_pipelinesReady || m_lost || !resize(in.width, in.height)) return false;
  const uint32_t finerWidth = in.detailWidth ? in.detailWidth : in.width, finerHeight = in.detailWidth ? in.detailHeight : in.height;
  if (in.largeWidth) {
    Upscaler::Frame u{ finerWidth, finerHeight, in.largeWidth, in.largeHeight };
    if (in.superResolution ? !m_super->resize(in.largeWidth, in.largeHeight) : !m_upscaler->resize(u)) {                                     // no memory for its images
      in.largeWidth = in.largeHeight = 0;
      in.frame.jitter[0] = in.frame.jitter[1] = 0;
      in.frame.jitter[2] = 1;
    }
  }
  // The debug view collects four numbers for each pixel, and counts two waveforms of 256 x 128 places in three colors (WAVES in debug_pass.glsl).
  const bool debugs = (in.frame.modes[1] || in.frame.debug[0]) && readyDebug(in.sync), collects = debugs && in.frame.debugMore[2] > 0, waves = debugs && in.frame.debug[1] == 3;
  constexpr VkDeviceSize kWaveBytes = 256 * 128 * 3 * 4;
  const VkDeviceSize debugBytes = (collects ? VkDeviceSize(in.width) * in.height * 16 : 0) + (waves ? 2 * kWaveBytes : 0);
  // The light meter's sums follow the pixels, and then two pictures of a quarter of the size for the bloom, then the one in full detail, the one of GSR 2,
  // what the eye sees at every fourth pixel, and the answer to a pick. The other buffer holds the picture that is on the screen.
  const VkDeviceSize bytes = VkDeviceSize(in.width) * in.height * 4 + kMeterBytes + VkDeviceSize((in.width + 3) / 4) * ((in.height + 3) / 4) * 16 + VkDeviceSize(in.detailWidth) * in.detailHeight * 4 + VkDeviceSize(in.largeWidth) * in.largeHeight * 4 + (in.seen ? VkDeviceSize(in.width / 4) * (in.height / 4) * 12 : 0) + debugBytes + 4;
  if (Buffer& b = m_output[m_next & 1]; m_outputBytes[m_next & 1] != bytes) {
    destroyBuffer(b);
    m_outputBytes[m_next & 1] = 0;
    if (!createBuffer(bytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT, MemKind::Readback, b)) return false;
    m_outputBytes[m_next & 1] = bytes;
    m_debugFrames[m_next & 1] = 0;
    std::memset(b.map, 0, size_t(bytes));
  }
  if (m_resetHistory) in.frame.counts[3] |= kFlagReset;
  // The fog needs shaders of its own, and the larger ones to show it.
  m_fogOn = in.fog && m_fog->ready(in.sync) && readyTagged(in.detailWidth != 0, in.sync);
  if (!m_fogOn) {
    in.frame.fogReach[0] = 0;
    m_fog->forget();
  } else if (m_fog->fresh() || (in.frame.counts[3] & kFlagReset)) {
    in.frame.fogReach[3] = 1;
  }
  in.frame.size[0] = in.width; in.frame.size[1] = in.height; in.frame.counts[2] = uint32_t(m_next);
  const uint32_t behind = in.width * in.height + uint32_t(kMeterBytes / 4) + ((in.width + 3) / 4) * ((in.height + 3) / 4) * 4;
  const uint32_t detailAt = in.detailWidth ? behind : 0, largeAt = in.largeWidth ? behind + in.detailWidth * in.detailHeight : 0;
  const uint32_t seenAt = in.seen ? behind + in.detailWidth * in.detailHeight + in.largeWidth * in.largeHeight : 0;
  in.frame.pick[0] = in.pickX; in.frame.pick[1] = in.pickY; in.frame.pick[2] = m_pickAt = in.pick ? uint32_t(bytes / 4) - 1 : 0; in.frame.pick[3] = seenAt;
  if (const uint32_t debugAt = uint32_t((bytes - 4 - debugBytes) / 4); debugs) {
    const uint32_t s = uint32_t(m_next & 1);
    if (in.debugFresh) m_debugFrames[0] = m_debugFrames[1] = 0;
    if (collects) {
      in.frame.debugAt[0] = debugAt;
      in.frame.debugAt[3] = m_debugFrames[s]++;
    }
    if (waves) {
      const uint32_t first = debugAt + (collects ? in.width * in.height * 4 : 0), turn = uint32_t(m_next >> 1 & 1);
      in.frame.debugAt[1] = first + turn * uint32_t(kWaveBytes / 4);
      in.frame.debugAt[2] = first + (turn ^ 1) * uint32_t(kWaveBytes / 4);
      std::memset(static_cast<uint32_t*>(m_output[s].map) + in.frame.debugAt[1], 0, size_t(kWaveBytes));
    }
  }
  in.frame.before[0] = m_oldWidth; in.frame.before[1] = m_oldHeight;
  in.frame.detail[0] = in.detailWidth; in.frame.detail[1] = in.detailHeight; in.frame.detail[2] = detailAt;
  in.frame.large[0] = in.largeWidth; in.frame.large[1] = in.largeHeight; in.frame.large[2] = largeAt;
  VkCommandBufferBeginInfo bi{ VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, nullptr, VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT, nullptr };
  m_cmdUsed = 0; m_cmd = m_cmds[0];
  if (m_queries) profile::beginGpu(m_phys, m_dev, m_queue, m_cmd);
  if (!check(vkBeginCommandBuffer(m_cmd, &bi), "vkBeginCommandBuffer")) return false;
  profile::collectGpu(m_cmd);
  {
    std::lock_guard<std::mutex> l(*m_stepLock);
    m_steps.clear();
  }
  if (m_queries) { vkCmdResetQueryPool(m_cmd, m_queries, 0, 2 + kMostSteps); vkCmdWriteTimestamp(m_cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, m_queries, 0); }
  const auto C = VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
  auto toGeneral = [&](Image* i) { imageBarrier(m_cmd, i->handle, 0, 1, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, 0, C, VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT); };
  if (m_imagesNew) {
    if (m_images) for (Image* i : { &m_light, &m_albedo, &m_base, &m_normal[0], &m_normal[1], &m_motion, &m_history[0], &m_history[1], &m_ping, &m_pong }) toGeneral(i);
    m_imagesNew = false;
  }
  if (m_oldScreen.handle) {
    const uint32_t last = uint32_t(m_next & 1) ^ 1;                 // see LAYER_NORMAL and LAYER_HISTORY in common.glsl
    const VkDeviceSize layer = VkDeviceSize(m_oldWidth) * m_oldHeight * 8, behind = VkDeviceSize(in.width) * in.height * 8 * kStorageImages;
    const VkBufferCopy parts[2] = { { layer * (3 + last), behind, layer }, { layer * (6 + last), behind + layer, layer } };
    barrier(C, VK_ACCESS_SHADER_WRITE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_READ_BIT);
    vkCmdCopyBuffer(m_cmd, m_oldScreen.handle, m_screen.handle, 2, parts);
    barrier(VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT, C, VK_ACCESS_SHADER_READ_BIT);
  }
  if (m_next == 1) { toGeneral(&m_environment); toGeneral(&m_cloudShadow); }
  m_fog->prepare(m_cmd);
  // It has four words for each of the cells in light_cache.glsl, and next to no memory while it is off.
  if (const VkDeviceSize bytes = in.frame.cache[0] > 0 ? (VkDeviceSize(1) << 18) * 16 : 256; !m_soft && m_lightCache.size != bytes) {
    destroyBuffer(m_lightCache);
    if (!createBuffer(bytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT, MemKind::Gpu, m_lightCache)) { vkEndCommandBuffer(m_cmd); return false; }
    m_cacheNew = true;
  }
  if (m_cacheNew) {                                                    // no cell of the light cache is taken
    vkCmdFillBuffer(m_cmd, m_lightCache.handle, 0, VK_WHOLE_SIZE, 0);
    barrier(VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT, C, VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT);
    m_cacheNew = false;
  }
  { ScopedGpuProfileZone(m_cmd, "Upload textures"); recordUploads(); }
  step("Upload textures");
  bool built = true;
  if (!m_soft) { ScopedGpuProfileZone(m_cmd, "Build geometry"); built = recordBlasBuilds() && recordTlas(in); }
  if (!built) { vkEndCommandBuffer(m_cmd); return false; }
  if (!m_soft) {
    step("Build geometry");
  }
  bool sky;
  { ScopedGpuProfileZone(m_cmd, "Numos sky"); sky = beginSky(in); }
  if (sky) {
    step("Numos sky");
  }
  if (m_soft && !fillTables(in)) { vkEndCommandBuffer(m_cmd); return false; }
  in.frame.params[0] = in.exposure;

  auto fill = [&](Buffer& b, const void* data, size_t bytes, VkBufferUsageFlags usage) {
    if (!reserve(b, std::max<size_t>(bytes, 128), usage, MemKind::Upload)) return false;
    if (bytes) std::memcpy(b.map, data, bytes);
    return true;
  };
  if (!fill(m_frameBuf, &in.frame, sizeof(in.frame), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT) || (!m_soft && (
      !fill(m_surfaceBuf, in.surfaces.data(), in.surfaces.size() * sizeof(GpuSurface), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT) ||
      !fill(m_materialBuf, in.materials.data(), in.materials.size() * sizeof(GpuMaterial), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT) ||
      !fill(m_lightBuf, in.lights.data(), in.lights.size() * sizeof(GpuLight), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT)))) { vkEndCommandBuffer(m_cmd); return false; }

  writeFrameDescriptors();

  vkCmdBindDescriptorSets(m_cmd, VK_PIPELINE_BIND_POINT_COMPUTE, m_layout, 0, 1, &m_sets[m_next & 1], 0, nullptr);
  const uint32_t none = 0; vkCmdPushConstants(m_cmd, m_layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, 4, &none);
  auto dispatch = [&](VkPipeline p, uint32_t w = 0, uint32_t h = 0) {
    vkCmdBindPipeline(m_cmd, VK_PIPELINE_BIND_POINT_COMPUTE, p);
    vkCmdDispatch(m_cmd, ((w ? w : in.width) + 7) / 8, ((h ? h : in.height) + 7) / 8, 1);
    barrier(C, VK_ACCESS_SHADER_WRITE_BIT, C, VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT);
  };
  const uint32_t pieces = piecesFor(in);
  // One tracing pass over a picture of this size, in as many jobs.
  auto trace = [&](VkPipeline p, bool detail, uint32_t w, uint32_t h) {
    const uint32_t rows = (h + 7) / 8;
    for (uint32_t i = 0; i < pieces; ++i) {
      if (pieces > 1 && !submitPiece()) return false;
      const uint32_t from = rows * i / pieces, to = rows * (i + 1) / pieces, firstRow = from * 8;
      vkCmdBindPipeline(m_cmd, VK_PIPELINE_BIND_POINT_COMPUTE, p); vkCmdPushConstants(m_cmd, m_layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, 4, &firstRow);
      if (detail) { ScopedGpuProfileZone(m_cmd, "Full detail"); vkCmdDispatch(m_cmd, (w + 7) / 8, to - from, 1); }
      else { ScopedGpuProfileZone(m_cmd, "Path trace"); vkCmdDispatch(m_cmd, (w + 7) / 8, to - from, 1); }
      step(detail ? "Full detail" : "Path trace");
    }
    barrier(C, VK_ACCESS_SHADER_WRITE_BIT, C, VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT);
    return pieces == 1 || submitPiece();
  };
  if (m_fogOn) {
    ScopedGpuProfileZone(m_cmd, "Volumetric light");
    if (!m_fog->record(m_cmd, m_sets[m_next & 1], pieces, [&] { return submitPiece() ? m_cmd : VK_NULL_HANDLE; })) return false;
    vkCmdBindDescriptorSets(m_cmd, VK_PIPELINE_BIND_POINT_COMPUTE, m_layout, 0, 1, &m_sets[m_next & 1], 0, nullptr);
    step("Volumetric light");
  }
  const bool tagged = (in.tagged || m_fogOn) && readyTagged(detailAt != 0, in.sync);
  if (!trace(tagged ? m_taggedTrace : m_trace, false, in.width, in.height)) return false;
  { ScopedGpuProfileZone(m_cmd, "Denoise over time"); dispatch(m_temporal); }
  step("Denoise over time");
  uint32_t passes = std::min<uint32_t>(in.denoisePasses, uint32_t(m_atrous.size()));
  { ScopedGpuProfileZone(m_cmd, "Denoise"); for (uint32_t i = 0; i < passes; ++i) dispatch(m_atrous[i]); }
  step("Denoise");
  if (sky) {
    ScopedGpuProfileZone(m_cmd, "Numos clouds and haze");
    m_sky->finish(m_cmd, uint32_t(m_next & 1), passes & 1);
    step("Numos clouds and haze");
    vkCmdBindDescriptorSets(m_cmd, VK_PIPELINE_BIND_POINT_COMPUTE, m_layout, 0, 1, &m_sets[m_next & 1], 0, nullptr);
  }
  if (in.frame.glow[1] > 0) { ScopedGpuProfileZone(m_cmd, "Bloom"); for (uint32_t stage : { passes & 1, 2u, 3u }) dispatch(m_bloom[stage], (in.width + 3) / 4, (in.height + 3) / 4); }
  barrier(C, VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT);
  vkCmdFillBuffer(m_cmd, m_output[m_next & 1].handle, VkDeviceSize(in.width) * in.height * 4, kMeterBytes, 0);
  barrier(VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT, C, VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT);
  { ScopedGpuProfileZone(m_cmd, "Compose"); dispatch(m_compose[passes & 1]); }
  step("Bloom and picture");
  if (debugs) {
    if (!trace(m_debug[passes & 1], true, in.width, in.height)) return false;
    step("Debug view");
  }
  if (detailAt && !trace((tagged ? m_taggedDetail : m_detail)[passes & 1], true, in.detailWidth, in.detailHeight)) return false;
  if (largeAt && in.superResolution) {
    ScopedGpuProfileZone(m_cmd, "Remix Plus SR");
    m_super->record(m_cmd, m_sets[m_next & 1], !m_wasUpscaled || (in.frame.counts[3] & kFlagReset), in.sharpness);
    step("Remix Plus SR");
  } else if (largeAt) {
    ScopedGpuProfileZone(m_cmd, "Snapdragon GSR 2");
    Upscaler::Frame u{ finerWidth, finerHeight, in.largeWidth, in.largeHeight, { in.frame.jitter[0], in.frame.jitter[1] }, std::fabs(1 / in.frame.projXY[0]), in.still, !m_wasUpscaled || (in.frame.counts[3] & kFlagReset) != 0, (passes & 1) != 0 };
    m_upscaler->record(m_cmd, m_sets[m_next & 1], u);
    step("Snapdragon GSR 2");
  }
  m_wasUpscaled = largeAt != 0;
  barrier(C, VK_ACCESS_SHADER_WRITE_BIT, VK_PIPELINE_STAGE_HOST_BIT, VK_ACCESS_HOST_READ_BIT);
  if (m_queries) vkCmdWriteTimestamp(m_cmd, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, m_queries, 1);
  if (!check(vkEndCommandBuffer(m_cmd), "vkEndCommandBuffer")) return false;
  vkResetFences(m_dev, 1, &m_fence);
  VkSubmitInfo si{ VK_STRUCTURE_TYPE_SUBMIT_INFO }; si.commandBufferCount = 1; si.pCommandBuffers = &m_cmd;
  if (!check(vkQueueSubmit(m_queue, 1, &si, m_fence), "vkQueueSubmit")) { m_lost = true; return false; }
  recorder::submitted(m_next, in.width, in.height, in.detailWidth, in.instances.size(), pieces, m_gpuMs);
  m_pendingScale = sky ? m_radianceScale : 1.0f; m_inFlight = true; m_submitted = std::chrono::steady_clock::now(); m_pending = { m_next++, in.width, in.height, largeAt ? in.largeWidth : in.detailWidth, largeAt ? in.largeHeight : in.detailHeight, largeAt ? largeAt : detailAt, seenAt }; m_resetHistory = m_resized = false;
  ProfilerFrameN("Traced frame"); ProfilerPlotValueI64("Traced pixels", int64_t(in.width) * in.height); ProfilerPlotValueI64("Traced objects", in.instances.size()); ProfilerPlotValueI64("Lights", in.lights.size());
  if (in.sync) finishFrame();
  return !m_lost;
}

} // namespace rpm
