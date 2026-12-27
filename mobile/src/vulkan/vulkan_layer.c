// The Vulkan side of the wrapper, a small library of its own that Android's Vulkan loader puts between a game and the driver.
// It hands a game's device to the main library, which traces it (vulkan_game.cpp).
// Games that can draw with both Vulkan and OpenGL ES get "no Vulkan on this device" from it, and then draw with OpenGL ES, which the
// wrapper can trace. Android's own windows, the wrapper's ray tracing and OpenGL drivers that are built on Vulkan pass through untouched.
// See docs/Vulkan.md.
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <dlfcn.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <vulkan/vulkan.h>
#include <vulkan/vk_layer.h>
#include "vulkan_game.h"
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
// Without a loader above this layer, the functions of Android's loader itself. See remixVulkanDirect().
static PFN_vkGetInstanceProcAddr g_directInstance;
static PFN_vkGetDeviceProcAddr g_directDevice;
static PFN_vkVoidFunction (*g_directByName)(const char* name);
static struct { VkInstance instance; PFN_vkGetInstanceProcAddr next; int game; } g_instances[kMaxInstances];
static struct { VkDevice device; PFN_vkGetDeviceProcAddr next; int game; } g_devices[kMaxInstances];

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

// The main library, which lies next to this one.
static struct { void (*device)(const struct RemixVulkanDevice*); void (*gone)(VkDevice); PFN_vkVoidFunction (*proc)(const char*); int (*wanted)(void); } g_main;
static int findMain(void) {
  static int answer = -1;
  pthread_mutex_lock(&g_lock);
  if (answer < 0) {
    char path[1024] = { 0 };
    Dl_info own;
    void* library = NULL;
    if (dladdr((const void*)findMain, &own) && own.dli_fname) {
      const char* const slash = strrchr(own.dli_fname, '/');
      snprintf(path, sizeof(path), "%.*slibRemixPlusMobile.so", slash ? (int)(slash - own.dli_fname + 1) : 0, own.dli_fname);
      library = dlopen(path, RTLD_NOW);
    }
    if (!library) {
      library = dlopen("libRemixPlusMobile.so", RTLD_NOW);
    }
    if (library) {
      *(void**)&g_main.device = dlsym(library, "remixVulkanDevice");
      *(void**)&g_main.gone = dlsym(library, "remixVulkanDeviceGone");
      *(void**)&g_main.proc = dlsym(library, "remixVulkanProc");
      *(void**)&g_main.wanted = dlsym(library, "remixVulkanWanted");
    }
    answer = g_main.device && g_main.gone && g_main.proc && g_main.wanted;
    if (!answer) {
      LOG("the main library was not found next to the Vulkan layer");
    }
  }
  pthread_mutex_unlock(&g_lock);
  return answer;
}

static int isGame(const VkApplicationInfo* app) {
  const char* const engine = app && app->pEngineName ? app->pEngineName : "";
  // An engine that only looks whether there is Vulkan draws nothing with it.
  return !isOneOf(engine, kNotGames, sizeof(kNotGames) / sizeof(*kNotGames)) && strcmp(engine, "VulkanCheckerEngine") != 0;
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

// Stands in for the instance of a game that made it before its calls were caught.
static VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL byNameOnly(VkInstance instance, const char* name) {
  (void)instance;
  return g_directByName(name);
}

static VKAPI_ATTR VkResult VKAPI_CALL createInstance(const VkInstanceCreateInfo* info, const VkAllocationCallbacks* allocator, VkInstance* instance) {
  VkLayerInstanceCreateInfo* link = (VkLayerInstanceCreateInfo*)info->pNext;
  while (link && !(link->sType == VK_STRUCTURE_TYPE_LOADER_INSTANCE_CREATE_INFO && link->function == VK_LAYER_LINK_INFO)) {
    link = (VkLayerInstanceCreateInfo*)link->pNext;
  }
  const int linked = link && link->u.pLayerInfo;
  if (!linked && !g_directInstance) {
    return VK_ERROR_INITIALIZATION_FAILED;
  }
  const int found = findMain(), game = found && isGame(info->pApplicationInfo);
  if (!(found && g_main.wanted()) && sendToOpenGl(info->pApplicationInfo)) {
    return VK_ERROR_INCOMPATIBLE_DRIVER;
  }
  const PFN_vkGetInstanceProcAddr next = linked ? link->u.pLayerInfo->pfnNextGetInstanceProcAddr : g_directInstance;
  const PFN_vkCreateInstance create = (PFN_vkCreateInstance)next(VK_NULL_HANDLE, "vkCreateInstance");
  if (!create) {
    return VK_ERROR_INITIALIZATION_FAILED;
  }
  if (linked) {
    link->u.pLayerInfo = link->u.pLayerInfo->pNext;
  }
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
      g_instances[i].game = game;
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
  const PFN_vkGetInstanceProcAddr known = instance ? nextOf(instance, 1) : NULL, next = known ? known : instance && g_directInstance ? byNameOnly : NULL;
  const PFN_vkDestroyInstance destroy = next ? (PFN_vkDestroyInstance)next(instance, "vkDestroyInstance") : NULL;
  if (destroy) {
    destroy(instance, allocator);
  }
}

static VKAPI_ATTR VkResult VKAPI_CALL createDevice(VkPhysicalDevice gpu, const VkDeviceCreateInfo* info, const VkAllocationCallbacks* allocator, VkDevice* device) {
  VkLayerDeviceCreateInfo* link = (VkLayerDeviceCreateInfo*)info->pNext;
  while (link && !(link->sType == VK_STRUCTURE_TYPE_LOADER_DEVICE_CREATE_INFO && link->function == VK_LAYER_LINK_INFO)) {
    link = (VkLayerDeviceCreateInfo*)link->pNext;
  }
  // The loader's pointer at the beginning of both tells which instance the GPU came from.
  VkInstance instance = VK_NULL_HANDLE;
  int game = 0;
  pthread_mutex_lock(&g_lock);
  for (int i = 0; i < kMaxInstances; ++i) {
    if (g_instances[i].instance && *(void**)g_instances[i].instance == *(void**)gpu) {
      instance = g_instances[i].instance;
      game = g_instances[i].game;
    }
  }
  pthread_mutex_unlock(&g_lock);
  const int late = !instance && g_directInstance;
  if (late) {
    game = findMain();
  }
  // A loader that does not count this layer among those for devices gives no link. The game gets its device all the same.
  const int linked = link && link->u.pLayerInfo;
  const PFN_vkGetInstanceProcAddr nextInstance = linked ? link->u.pLayerInfo->pfnNextGetInstanceProcAddr : late ? byNameOnly : nextOf(instance, 0);
  if (!nextInstance) {
    LOG("no way to create a Vulkan device, instance %s", instance ? "known" : "unknown");
    return VK_ERROR_INITIALIZATION_FAILED;
  }
  const PFN_vkGetDeviceProcAddr next = linked ? link->u.pLayerInfo->pfnNextGetDeviceProcAddr : (PFN_vkGetDeviceProcAddr)nextInstance(instance, "vkGetDeviceProcAddr");
  const PFN_vkCreateDevice create = (PFN_vkCreateDevice)nextInstance(instance, "vkCreateDevice");
  if (!create) {
    LOG("no way to create a Vulkan device, instance %s", instance ? "known" : "unknown");
    return VK_ERROR_INITIALIZATION_FAILED;
  }
  if (linked) {
    link->u.pLayerInfo = link->u.pLayerInfo->pNext;
  }
  const VkResult result = create(gpu, info, allocator, device);
  if (result != VK_SUCCESS) {
    LOG("the driver did not create a Vulkan device (%d)", (int)result);
    return result;
  }
  if (!linked && !g_directInstance) {
    LOG("Android left this layer out of the device, so the game is not traced");
    return result;
  }
  int kept = 0;
  pthread_mutex_lock(&g_lock);
  for (int i = 0; i < kMaxInstances && !kept; ++i) {
    if (!g_devices[i].device) {
      g_devices[i].device = *device;
      g_devices[i].next = next;
      g_devices[i].game = game;
      kept = 1;
    }
  }
  pthread_mutex_unlock(&g_lock);
  if (!kept) {
    const PFN_vkDestroyDevice destroy = (PFN_vkDestroyDevice)next(*device, "vkDestroyDevice");
    if (destroy) {
      destroy(*device, allocator);
    }
    *device = VK_NULL_HANDLE;
    return VK_ERROR_OUT_OF_HOST_MEMORY;
  }
  if (game) {
    const VkLayerDeviceCreateInfo* callback = (const VkLayerDeviceCreateInfo*)info->pNext;
    while (callback && !(callback->sType == VK_STRUCTURE_TYPE_LOADER_DEVICE_CREATE_INFO && callback->function == VK_LOADER_DATA_CALLBACK)) {
      callback = (const VkLayerDeviceCreateInfo*)callback->pNext;
    }
    const struct RemixVulkanDevice made = { instance, gpu, *device, nextInstance, next, info, callback ? callback->u.pfnSetDeviceLoaderData : NULL };
    g_main.device(&made);
  }
  return VK_SUCCESS;
}

static PFN_vkGetDeviceProcAddr nextOfDevice(VkDevice device, int forget, int* game) {
  PFN_vkGetDeviceProcAddr next = NULL;
  *game = 0;
  pthread_mutex_lock(&g_lock);
  for (int i = 0; i < kMaxInstances; ++i) {
    if (g_devices[i].device == device) {
      next = g_devices[i].next;
      *game = g_devices[i].game;
      if (forget) {
        g_devices[i].device = VK_NULL_HANDLE;
      }
      break;
    }
  }
  pthread_mutex_unlock(&g_lock);
  return next;
}

static VKAPI_ATTR void VKAPI_CALL destroyDevice(VkDevice device, const VkAllocationCallbacks* allocator) {
  int game;
  const PFN_vkGetDeviceProcAddr next = device ? nextOfDevice(device, 1, &game) : NULL;
  if (!next) {
    const PFN_vkDestroyDevice direct = device && g_directInstance ? (PFN_vkDestroyDevice)g_directByName("vkDestroyDevice") : NULL;
    if (direct) {
      direct(device, allocator);
    }
    return;
  }
  if (game) {
    g_main.gone(device);
  }
  const PFN_vkDestroyDevice destroy = (PFN_vkDestroyDevice)next(device, "vkDestroyDevice");
  if (destroy) {
    destroy(device, allocator);
  }
}

EXPORT PFN_vkVoidFunction VKAPI_CALL vkGetDeviceProcAddr(VkDevice device, const char* name) {
  if (!strcmp(name, "vkGetDeviceProcAddr")) {
    return (PFN_vkVoidFunction)vkGetDeviceProcAddr;
  }
  if (!strcmp(name, "vkDestroyDevice")) {
    return (PFN_vkVoidFunction)destroyDevice;
  }
  int game;
  const PFN_vkGetDeviceProcAddr next = nextOfDevice(device, 0, &game);
  const PFN_vkVoidFunction driver = next ? next(device, name) : g_directDevice ? g_directDevice(device, name) : NULL;
  // What the driver does not have must stay missing.
  const PFN_vkVoidFunction watched = driver && game ? g_main.proc(name) : NULL;
  return watched ? watched : driver;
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

// Android only puts a layer into a device when it is listed for devices too, with the same properties.
EXPORT VkResult VKAPI_CALL vkEnumerateDeviceLayerProperties(VkPhysicalDevice gpu, uint32_t* count, VkLayerProperties* layers) {
  (void)gpu;
  return vkEnumerateInstanceLayerProperties(count, layers);
}

EXPORT VkResult VKAPI_CALL vkEnumerateDeviceExtensionProperties(VkPhysicalDevice gpu, const char* layer, uint32_t* count, VkExtensionProperties* extensions) {
  (void)gpu;
  return vkEnumerateInstanceExtensionProperties(layer, count, extensions);
}

EXPORT PFN_vkVoidFunction VKAPI_CALL vkGetInstanceProcAddr(VkInstance instance, const char* name) {
  static const struct { const char* name; PFN_vkVoidFunction function; } own[] = {
    { "vkGetInstanceProcAddr", (PFN_vkVoidFunction)vkGetInstanceProcAddr },
    { "vkCreateInstance", (PFN_vkVoidFunction)createInstance },
    { "vkDestroyInstance", (PFN_vkVoidFunction)destroyInstance },
    { "vkCreateDevice", (PFN_vkVoidFunction)createDevice },
    { "vkDestroyDevice", (PFN_vkVoidFunction)destroyDevice },
    { "vkGetDeviceProcAddr", (PFN_vkVoidFunction)vkGetDeviceProcAddr },
    { "vkEnumerateInstanceLayerProperties", (PFN_vkVoidFunction)vkEnumerateInstanceLayerProperties },
    { "vkEnumerateInstanceExtensionProperties", (PFN_vkVoidFunction)vkEnumerateInstanceExtensionProperties }
  };
  // The last two describe the layer to a loader. Without one, a game asks about the driver.
  for (size_t i = 0; i < sizeof(own) / sizeof(*own) - (g_directInstance ? 2 : 0); ++i) {
    if (!strcmp(name, own[i].name)) {
      return own[i].function;
    }
  }
  const PFN_vkGetInstanceProcAddr known = instance ? nextOf(instance, 0) : NULL, next = known ? known : g_directInstance;
  const PFN_vkVoidFunction driver = next ? next(instance, name) : NULL;
  int game = 0;
  pthread_mutex_lock(&g_lock);
  for (int i = 0; i < kMaxInstances; ++i) {
    game |= g_instances[i].instance == instance && g_instances[i].game;
  }
  pthread_mutex_unlock(&g_lock);
  // A game can ask here for the functions of a device too.
  const PFN_vkVoidFunction watched = driver && game ? g_main.proc(name) : NULL;
  return watched ? watched : driver;
}

// With a translator no loader can put this library in between, so the main library does it: it gives the game the functions from here, and
// these go on to the ones given here. See docs/Emulators.md.
// byName: any function of libvulkan.so, for games that were quicker than the catching.
EXPORT void remixVulkanDirect(PFN_vkGetInstanceProcAddr instance, PFN_vkGetDeviceProcAddr device, PFN_vkVoidFunction (*byName)(const char* name)) {
  g_directDevice = device;
  g_directByName = byName;
  g_directInstance = instance;
}
