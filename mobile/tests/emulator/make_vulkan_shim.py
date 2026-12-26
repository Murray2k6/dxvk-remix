"""Writes a libvulkan replacement for the emulator, whose own Vulkan has no ray queries. It calls Mesa's software driver from /data/local/tmp/lvp.
With "setprop debug.remixplus.device older" or "budget" it reports the limits of such a phone's GPU instead of its own."""
import re, sys
names = sorted({n for f in sys.argv[2:] for n in re.findall(r'\b(vk[A-Z]\w+)\s*\(', open(f).read())} - {'vkCreateInstance', 'vkGetPhysicalDeviceProperties', 'vkEnumerateDeviceExtensionProperties'})
out = '''#include <vulkan/vulkan.h>
#include <dlfcn.h>
#include <android/log.h>
#include <sys/system_properties.h>
#include <cstring>
#include <vector>
#define LOG(...) __android_log_print(ANDROID_LOG_INFO, "RemixMobile", __VA_ARGS__)
static PFN_vkGetInstanceProcAddr gipa;
extern "C" {
'''
for n in names:
    out += f'__attribute__((visibility("hidden"))) void* p_{n}; __asm__(".text\\n.globl {n}\\n.hidden {n}\\n.type {n},@function\\n{n}:\\n jmpq *p_{n}(%rip)\\n");\n'
out += 'static struct { const char* name; void** p; } table[] = {' + ', '.join(f'{{"{n}", &p_{n}}}' for n in names) + '};\n'
out += '''}
static void resolve(VkInstance i) { for (auto& e : table) if (void* f = reinterpret_cast<void*>(gipa(i, e.name))) *e.p = f; else if (i) LOG("shim: no %s", e.name); }
__attribute__((constructor)) static void load() {
  void* lib = dlopen("/data/local/tmp/lvp/libvulkan_lvp.so", RTLD_NOW); if (!lib) { LOG("shim: %s", dlerror()); return; }
  auto negotiate = reinterpret_cast<VkResult (*)(uint32_t*)>(dlsym(lib, "vk_icdNegotiateLoaderICDInterfaceVersion")); uint32_t v = 5; if (negotiate) negotiate(&v);
  gipa = reinterpret_cast<PFN_vkGetInstanceProcAddr>(dlsym(lib, "vk_icdGetInstanceProcAddr")); LOG("shim: Mesa's software driver, interface %u", v); resolve(nullptr);
}
// The phone that is imitated: 0 as the driver is, 1 an older one without ray tracing hardware, 2 a budget one with what a PowerVR GE8320 has.
static int device() { static const int d = [] { char v[PROP_VALUE_MAX] = ""; __system_property_get("debug.remixplus.device", v); const int n = !strcmp(v, "older") ? 1 : !strcmp(v, "budget") ? 2 : 0; LOG("shim: imitates %s", n ? v : "a new phone"); return n; }(); return d; }
static VkInstance g_instance;
extern "C" VKAPI_ATTR void VKAPI_CALL vkGetPhysicalDeviceProperties(VkPhysicalDevice p, VkPhysicalDeviceProperties* out) {
  reinterpret_cast<PFN_vkGetPhysicalDeviceProperties>(gipa(g_instance, "vkGetPhysicalDeviceProperties"))(p, out); if (!device()) return;
  strcpy(out->deviceName, device() == 1 ? "Imitated older GPU" : "Imitated budget GPU"); out->apiVersion = VK_API_VERSION_1_1; auto& l = out->limits; l.maxPerStageDescriptorSampledImages = l.maxDescriptorSetSampledImages = device() == 1 ? 128 : 16;
  if (device() == 2) { l.maxPerStageDescriptorStorageImages = l.maxPerStageDescriptorStorageBuffers = 4; l.maxPerStageResources = 44; l.maxStorageBufferRange = 128u << 20; }
}
extern "C" VKAPI_ATTR VkResult VKAPI_CALL vkEnumerateDeviceExtensionProperties(VkPhysicalDevice p, const char* layer, uint32_t* n, VkExtensionProperties* out) {
  auto real = reinterpret_cast<PFN_vkEnumerateDeviceExtensionProperties>(gipa(g_instance, "vkEnumerateDeviceExtensionProperties")); if (!device()) return real(p, layer, n, out);
  uint32_t all = 0; real(p, layer, &all, nullptr); std::vector<VkExtensionProperties> e(all); real(p, layer, &all, e.data()); uint32_t k = 0;
  for (auto& x : e) if (!strstr(x.extensionName, "ray_") && !strstr(x.extensionName, "acceleration_structure") && !strstr(x.extensionName, "deferred_host")) { if (out && k < *n) out[k] = x; ++k; }
  *n = out && *n < k ? *n : k; return VK_SUCCESS;
}
extern "C" VKAPI_ATTR VkResult VKAPI_CALL vkCreateInstance(const VkInstanceCreateInfo* c, const VkAllocationCallbacks* a, VkInstance* i) {
  if (!gipa) return VK_ERROR_INITIALIZATION_FAILED;
  VkResult r = reinterpret_cast<PFN_vkCreateInstance>(gipa(nullptr, "vkCreateInstance"))(c, a, i); if (r == VK_SUCCESS) { g_instance = *i; resolve(*i); } return r;
}
'''
open(sys.argv[1], 'w').write(out)
