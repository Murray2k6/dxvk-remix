// Checks the Vulkan layer through the normal Vulkan loader, which calls layers the same way as Android's.
// usage: vulkan_layer_test    with VK_LAYER_PATH, VK_INSTANCE_LAYERS and REMIX_MOBILE_VULKAN_MARK set, see run_desktop.sh
#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <vulkan/vulkan.h>

static PFN_vkGetInstanceProcAddr g_get;
static int g_failures;

static void check(int ok, const char* what) {
  printf("%s  %s\n", ok ? "ok    " : "FAILED", what);
  g_failures += !ok;
}

static VkResult create(const char* engine, VkInstance* instance) {
  const VkApplicationInfo app = { .sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .pEngineName = engine, .apiVersion = VK_API_VERSION_1_1 };
  const VkInstanceCreateInfo info = { .sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, .pApplicationInfo = &app };
  *instance = VK_NULL_HANDLE;
  return ((PFN_vkCreateInstance)g_get(NULL, "vkCreateInstance"))(&info, NULL, instance);
}

// Uses the instance down to a device with a queue, so that calls go through the layer.
static int works(VkInstance instance) {
  uint32_t count = 1;
  VkPhysicalDevice gpu;
  const PFN_vkEnumeratePhysicalDevices list = (PFN_vkEnumeratePhysicalDevices)g_get(instance, "vkEnumeratePhysicalDevices");
  const VkResult listed = list(instance, &count, &gpu);
  if (listed < 0 || !count) {
    return 0;
  }
  const float priority = 1;
  const VkDeviceQueueCreateInfo queue = { .sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueCount = 1, .pQueuePriorities = &priority };
  const VkDeviceCreateInfo info = { .sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .queueCreateInfoCount = 1, .pQueueCreateInfos = &queue };
  VkDevice device;
  if (((PFN_vkCreateDevice)g_get(instance, "vkCreateDevice"))(gpu, &info, NULL, &device) != VK_SUCCESS) {
    return 0;
  }
  const PFN_vkGetDeviceProcAddr ofDevice = (PFN_vkGetDeviceProcAddr)g_get(instance, "vkGetDeviceProcAddr");
  VkQueue made = VK_NULL_HANDLE;
  ((PFN_vkGetDeviceQueue)ofDevice(device, "vkGetDeviceQueue"))(device, 0, 0, &made);
  ((PFN_vkDestroyDevice)ofDevice(device, "vkDestroyDevice"))(device, NULL);
  return made != VK_NULL_HANDLE;
}

static void destroy(VkInstance instance) {
  ((PFN_vkDestroyInstance)g_get(instance, "vkDestroyInstance"))(instance, NULL);
}

int main(int argc, char** argv) {
  void* const vulkan = dlopen("libvulkan.so.1", RTLD_NOW);
  g_get = vulkan ? (PFN_vkGetInstanceProcAddr)dlsym(vulkan, "vkGetInstanceProcAddr") : NULL;
  if (!g_get) {
    return puts("FAILED  no Vulkan loader"), 1;
  }
  VkInstance a, b;
  if (argc > 1) {                                         // one start of a game, says what the game got
    const VkResult first = create(argv[1], &a), again = create(argv[1], &b);
    puts(first != again ? "undecided" : first == VK_SUCCESS ? "vulkan" : first == VK_ERROR_INCOMPATIBLE_DRIVER ? "opengl" : "error");
    return 0;
  }
  const char* const others[] = { "android framework", "ANGLE", "remix-plus-mobile", "UnrealEngine", NULL };
  for (int i = 0; i < 5; ++i) {
    char what[96];
    snprintf(what, sizeof(what), "Vulkan works for %s", others[i] ? others[i] : "an app without an engine name");
    const int ok = create(others[i], &a) == VK_SUCCESS && works(a);
    check(ok, what);
    if (a) {
      destroy(a);
    }
  }
  check(create("ANGLE", &a) == VK_SUCCESS && create("android framework", &b) == VK_SUCCESS && works(a) && works(b), "two at once");
  destroy(a);
  check(works(b), "one goes, the other stays");
  destroy(b);
  int made = 0;
  for (int i = 0; i < 40; ++i) {
    if (create("ANGLE", &a) == VK_SUCCESS) {
      ++made;
      destroy(a);
    }
  }
  check(made == 40, "40 in a row");
  check(access(getenv("REMIX_MOBILE_VULKAN_MARK"), F_OK) != 0, "none of them was counted");
  return g_failures != 0;
}
