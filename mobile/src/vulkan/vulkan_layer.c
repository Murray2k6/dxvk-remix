// The Vulkan side of the wrapper, a small library of its own that Android's Vulkan loader puts between a game and the driver.
// Games that can draw with both Vulkan and OpenGL ES get "no Vulkan on this device" from it, and then draw with OpenGL ES, which the
// wrapper can trace. Android's own windows, the wrapper's ray tracing and OpenGL drivers that are built on Vulkan pass through untouched.
// See docs/Vulkan.md.
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <vulkan/vulkan.h>
#include <vulkan/vk_layer.h>
#ifdef __ANDROID__
#include <android/log.h>
#define LOG(...) __android_log_print(ANDROID_LOG_INFO, "RemixMobile", __VA_ARGS__)
#else
#define LOG(...) (fprintf(stderr, "[remix] " __VA_ARGS__), fputc('\n', stderr))
#endif

#define EXPORT __attribute__((visibility("default"))) VKAPI_ATTR
#define LAYER_NAME "VK_LAYER_remixplus_mobile"
enum { kMaxInstances = 16, kTries = 2 };

// The names that engines give Vulkan, of those that try OpenGL ES when Vulkan is missing. PPSSPP looks for Vulkan under another name first.
static const char* const kEngines[] = { "Unity", "PPSSPP", "VulkanCheckerEngine" };
// These use Vulkan in the same process as the game: Android's windows, OpenGL drivers built on Vulkan, and the wrapper itself.
static const char* const kNotGames[] = { "android framework", "ANGLE", "mesa zink", "remix-plus-mobile" };

static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static struct { VkInstance instance; PFN_vkGetInstanceProcAddr next; } g_instances[kMaxInstances];

static int isOneOf(const char* name, const char* const* list, size_t count) {
  for (size_t i = 0; i < count; ++i) {
    if (!strcmp(name, list[i])) {
      return 1;
    }
  }
  return 0;
}

// A Unity game can give any name, but its engine is always this library.
static int hasUnity(void) {
  int found = 0;
  char line[1024];
  FILE* const f = fopen("/proc/self/maps", "r");
  while (f && !found && fgets(line, sizeof(line), f)) {
    found = strstr(line, "/libunity.so") != NULL;
  }
  if (f) {
    fclose(f);
  }
  return found;
}

// The file that counts how often the game was sent to OpenGL ES without getting there. The OpenGL side deletes it.
static void markPath(char* path, size_t size) {
  const char* const own = getenv("REMIX_MOBILE_VULKAN_MARK");
  if (own) {
    snprintf(path, size, "%s", own);
    return;
  }
  char name[256] = { 0 };
  FILE* const f = fopen("/proc/self/cmdline", "r");
  if (f) {
    if (!fgets(name, sizeof(name), f)) {
      name[0] = 0;
    }
    fclose(f);
  }
  name[strcspn(name, ":")] = 0;
  snprintf(path, size, "/data/user/%u/%s/remix_vulkan", (unsigned)getuid() / 100000, name);
}

// A game that has nothing but Vulkan would never start again, so after some tries without OpenGL ES it gets Vulkan.
static int sendToOpenGl(const VkApplicationInfo* app) {
  const char* const engine = app && app->pEngineName ? app->pEngineName : "";
  if (!*engine || isOneOf(engine, kNotGames, sizeof(kNotGames) / sizeof(*kNotGames))) {
    return 0;
  }
  if (!isOneOf(engine, kEngines, sizeof(kEngines) / sizeof(*kEngines)) && !hasUnity()) {
    return 0;
  }
  // Engines ask more than once in a run, and the loader can close this library in between. So the answer stays with the process.
  pthread_mutex_lock(&g_lock);
  const char* const before = getenv("REMIX_MOBILE_VULKAN_ANSWER");
  int answer = before && !strcmp(before, "opengl");
  if (!before) {
    char path[512];
    int tries = 0;
    markPath(path, sizeof(path));
    FILE* f = fopen(path, "r");
    if (f) {
      if (fscanf(f, "%d", &tries) != 1) {
        tries = 0;
      }
      fclose(f);
    }
    answer = tries < kTries;
    if (answer) {
      // Without the count there is no way back, so then the game keeps Vulkan.
      f = fopen(path, "w");
      answer = f && fprintf(f, "%d\n", tries + 1) > 0;
      if (f) {
        answer &= !fclose(f);
      }
    }
    setenv("REMIX_MOBILE_VULKAN_ANSWER", answer ? "opengl" : "vulkan", 1);
    if (answer) {
      setenv("REMIX_MOBILE_VULKAN_MARK", path, 1);
      LOG("%s asked for Vulkan. It is told to use OpenGL ES, try %d of %d", engine, tries + 1, kTries);
    } else {
      LOG("%s asked for Vulkan and gets it, because it did not turn to OpenGL ES before", engine);
    }
  }
  pthread_mutex_unlock(&g_lock);
  return answer;
}

static PFN_vkGetInstanceProcAddr nextOf(VkInstance instance, int forget) {
  PFN_vkGetInstanceProcAddr next = NULL;
  pthread_mutex_lock(&g_lock);
  for (int i = 0; i < kMaxInstances; ++i) {
    if (g_instances[i].instance == instance) {
      next = g_instances[i].next;
      if (forget) {
        g_instances[i].instance = VK_NULL_HANDLE;
      }
      break;
    }
  }
  pthread_mutex_unlock(&g_lock);
  return next;
}

static VKAPI_ATTR VkResult VKAPI_CALL createInstance(const VkInstanceCreateInfo* info, const VkAllocationCallbacks* allocator, VkInstance* instance) {
  VkLayerInstanceCreateInfo* link = (VkLayerInstanceCreateInfo*)info->pNext;
  while (link && !(link->sType == VK_STRUCTURE_TYPE_LOADER_INSTANCE_CREATE_INFO && link->function == VK_LAYER_LINK_INFO)) {
    link = (VkLayerInstanceCreateInfo*)link->pNext;
  }
  if (!link || !link->u.pLayerInfo) {
    return VK_ERROR_INITIALIZATION_FAILED;
  }
  if (sendToOpenGl(info->pApplicationInfo)) {
    return VK_ERROR_INCOMPATIBLE_DRIVER;
  }
  const PFN_vkGetInstanceProcAddr next = link->u.pLayerInfo->pfnNextGetInstanceProcAddr;
  const PFN_vkCreateInstance create = (PFN_vkCreateInstance)next(VK_NULL_HANDLE, "vkCreateInstance");
  if (!create) {
    return VK_ERROR_INITIALIZATION_FAILED;
  }
  link->u.pLayerInfo = link->u.pLayerInfo->pNext;
  const VkResult result = create(info, allocator, instance);
  if (result != VK_SUCCESS) {
    return result;
  }
  int kept = 0;
  pthread_mutex_lock(&g_lock);
  for (int i = 0; i < kMaxInstances && !kept; ++i) {
    if (!g_instances[i].instance) {
      g_instances[i].instance = *instance;
      g_instances[i].next = next;
      kept = 1;
    }
  }
  pthread_mutex_unlock(&g_lock);
  if (!kept) {
    const PFN_vkDestroyInstance destroy = (PFN_vkDestroyInstance)next(*instance, "vkDestroyInstance");
    if (destroy) {
      destroy(*instance, allocator);
    }
    *instance = VK_NULL_HANDLE;
    return VK_ERROR_OUT_OF_HOST_MEMORY;
  }
  return VK_SUCCESS;
}

static VKAPI_ATTR void VKAPI_CALL destroyInstance(VkInstance instance, const VkAllocationCallbacks* allocator) {
  const PFN_vkGetInstanceProcAddr next = instance ? nextOf(instance, 1) : NULL;
  const PFN_vkDestroyInstance destroy = next ? (PFN_vkDestroyInstance)next(instance, "vkDestroyInstance") : NULL;
  if (destroy) {
    destroy(instance, allocator);
  }
}

EXPORT VkResult VKAPI_CALL vkEnumerateInstanceLayerProperties(uint32_t* count, VkLayerProperties* layers) {
  if (!layers) {
    *count = 1;
    return VK_SUCCESS;
  }
  if (*count < 1) {
    return VK_INCOMPLETE;
  }
  *count = 1;
  memset(layers, 0, sizeof(*layers));
  strcpy(layers->layerName, LAYER_NAME);
  strcpy(layers->description, "Remix Plus Mobile");
  layers->specVersion = VK_API_VERSION_1_3;
  layers->implementationVersion = 1;
  return VK_SUCCESS;
}

EXPORT VkResult VKAPI_CALL vkEnumerateInstanceExtensionProperties(const char* layer, uint32_t* count, VkExtensionProperties* extensions) {
  (void)extensions;
  if (!layer || strcmp(layer, LAYER_NAME)) {
    return VK_ERROR_LAYER_NOT_PRESENT;
  }
  *count = 0;
  return VK_SUCCESS;
}

EXPORT PFN_vkVoidFunction VKAPI_CALL vkGetInstanceProcAddr(VkInstance instance, const char* name) {
  static const struct { const char* name; PFN_vkVoidFunction function; } own[] = {
    { "vkGetInstanceProcAddr", (PFN_vkVoidFunction)vkGetInstanceProcAddr },
    { "vkCreateInstance", (PFN_vkVoidFunction)createInstance },
    { "vkDestroyInstance", (PFN_vkVoidFunction)destroyInstance },
    { "vkEnumerateInstanceLayerProperties", (PFN_vkVoidFunction)vkEnumerateInstanceLayerProperties },
    { "vkEnumerateInstanceExtensionProperties", (PFN_vkVoidFunction)vkEnumerateInstanceExtensionProperties }
  };
  for (size_t i = 0; i < sizeof(own) / sizeof(*own); ++i) {
    if (!strcmp(name, own[i].name)) {
      return own[i].function;
    }
  }
  const PFN_vkGetInstanceProcAddr next = instance ? nextOf(instance, 0) : NULL;
  return next ? next(instance, name) : NULL;
}
