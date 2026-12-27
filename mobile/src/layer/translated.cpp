#include "translated.h"

#include "vulkan_game.h"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#ifdef __ANDROID__
#include <android/dlext.h>
#endif
#include <dlfcn.h>
#include <link.h>
#include <mutex>
#include <string>
#include <sys/mman.h>
#include <thread>
#include <unistd.h>
#include <EGL/egl.h>

namespace rpm { void logf(const char* fmt, ...) __attribute__((format(printf, 1, 2))); }

namespace {

using Swap = std::pair<uintptr_t, uintptr_t>;
using Swaps = std::vector<Swap>;   // what to look for and what to put there, in order

std::mutex g_lock;
Swaps g_swaps, g_vulkanSwaps;

#ifdef __ANDROID__
constexpr const char* kLibraries[] = { "libGLESv2.so", "libGLESv3.so", "libEGL.so" };
#else
constexpr const char* kLibraries[] = { "libGLESv2.so.2", "libEGL.so.1" };
#endif

void* library(size_t i) {
  static void* handles[std::size(kLibraries)] = {};
  if (!handles[i]) {
    handles[i] = dlopen(kLibraries[i], RTLD_NOW | RTLD_LOCAL);
  }
  return handles[i];
}

uintptr_t replacement(const Swaps& swaps, uintptr_t function) {
  const auto it = std::lower_bound(swaps.begin(), swaps.end(), Swap(function, 0));
  return it != swaps.end() && it->first == function ? it->second : 0;
}

// Games also look functions up by name.
void* caughtDlsym(void* handle, const char* name) {
  void* const found = dlsym(handle, name);
  const std::lock_guard<std::mutex> lock(g_lock);
  uintptr_t ours = replacement(g_swaps, reinterpret_cast<uintptr_t>(found));
  if (!ours) {
    ours = replacement(g_vulkanSwaps, reinterpret_cast<uintptr_t>(found));
  }
  return ours ? reinterpret_cast<void*>(ours) : found;
}

// What a game loads may draw right away, before the end of the frame. An emulator's core does.
void catchNewLibrary();

void* caughtDlopen(const char* name, int flags) {
  void* const handle = dlopen(name, flags);
  if (handle) {
    catchNewLibrary();
  }
  return handle;
}

#ifdef __ANDROID__
void* caughtDlopenExt(const char* name, int flags, const android_dlextinfo* info) {
  void* const handle = android_dlopen_ext(name, flags, info);
  if (handle) {
    catchNewLibrary();
  }
  return handle;
}
#endif

std::vector<std::pair<const char*, void*>> g_functions;

__eglMustCastToProperFunctionPointerType caughtEglGetProcAddress(const char* name) {
  static const auto real = reinterpret_cast<__eglMustCastToProperFunctionPointerType (*)(const char*)>(rpm::translatedFunction("eglGetProcAddress"));
  const auto found = real(name);
  if (found && name) {
    for (const auto& f : g_functions) {
      if (!std::strcmp(f.first, name)) {
        return reinterpret_cast<__eglMustCastToProperFunctionPointerType>(f.second);
      }
    }
  }
  return found;
}

void add(Swaps& swaps, void* from, void* to) {
  if (from && to && from != to) {
    swaps.emplace_back(reinterpret_cast<uintptr_t>(from), reinterpret_cast<uintptr_t>(to));
  }
}

void inOrder(Swaps& swaps) {
  std::sort(swaps.begin(), swaps.end());
  swaps.erase(std::unique(swaps.begin(), swaps.end()), swaps.end());
}

bool isOwn(const dl_phdr_info& i) {
  const uintptr_t here = reinterpret_cast<uintptr_t>(&isOwn);
  for (int k = 0; k < i.dlpi_phnum; ++k) {
    const auto& h = i.dlpi_phdr[k];
    if (h.p_type == PT_LOAD && here >= i.dlpi_addr + h.p_vaddr && here < i.dlpi_addr + h.p_vaddr + h.p_memsz) {
      return true;
    }
  }
  return false;
}

bool belongsToGame(const dl_phdr_info& i) {
#ifdef __ANDROID__
  return i.dlpi_name && std::strstr(i.dlpi_name, "/data/") && !std::strstr(i.dlpi_name, "RemixPlus") && !isOwn(i);
#else
  // A test can name a library that the game loads while it runs.
  static const char* const late = std::getenv("REMIX_MOBILE_LATE_LIBRARY");
  return i.dlpi_name && (!*i.dlpi_name || (late && std::strstr(i.dlpi_name, late))) && !isOwn(i);
#endif
}

struct Search {
  const Swaps& swaps;
  int count = 0;
};

int searchLibrary(dl_phdr_info* i, size_t, void* argument) {
  Search& search = *static_cast<Search*>(argument);
  if (!belongsToGame(*i)) {
    return 0;
  }
  uintptr_t lockedFrom = 0;
  uintptr_t lockedTo = 0;
  for (int k = 0; k < i->dlpi_phnum; ++k) {
    if (i->dlpi_phdr[k].p_type == PT_GNU_RELRO) {
      lockedFrom = i->dlpi_addr + i->dlpi_phdr[k].p_vaddr;
      lockedTo = lockedFrom + i->dlpi_phdr[k].p_memsz;
    }
  }
  const uintptr_t page = uintptr_t(sysconf(_SC_PAGESIZE));
  const uintptr_t lowest = search.swaps.front().first;
  const uintptr_t highest = search.swaps.back().first;
  for (int k = 0; k < i->dlpi_phnum; ++k) {
    const auto& h = i->dlpi_phdr[k];
    if (h.p_type != PT_LOAD || !(h.p_flags & PF_W)) {
      continue;
    }
    const uintptr_t start = (i->dlpi_addr + h.p_vaddr + sizeof(uintptr_t) - 1) & ~(sizeof(uintptr_t) - 1);
    const uintptr_t end = i->dlpi_addr + h.p_vaddr + h.p_memsz;
    for (uintptr_t at = start; at + sizeof(uintptr_t) <= end; at += sizeof(uintptr_t)) {
      auto* const slot = reinterpret_cast<uintptr_t*>(at);
      const uintptr_t value = __atomic_load_n(slot, __ATOMIC_RELAXED);
      if (value < lowest || value > highest) {
        continue;
      }
      const uintptr_t ours = replacement(search.swaps, value);
      if (!ours) {
        continue;
      }
      // The linker locks its own tables after it has filled them in.
      const bool locked = at >= lockedFrom && at < lockedTo;
      void* const base = reinterpret_cast<void*>(at & ~(page - 1));
      if (locked && mprotect(base, page, PROT_READ | PROT_WRITE)) {
        continue;
      }
      __atomic_store_n(slot, ours, __ATOMIC_RELEASE);
      if (locked) {
        mprotect(base, page, PROT_READ);
      }
      ++search.count;
    }
  }
  return 0;
}

int search(const Swaps& swaps) {
  Search s{ swaps };
  if (!swaps.empty()) {
    dl_iterate_phdr(searchLibrary, &s);
  }
  return s.count;
}

void catchNewLibrary() {
  Swaps gl;
  Swaps vulkan;
  {
    const std::lock_guard<std::mutex> lock(g_lock);
    gl = g_swaps;
    vulkan = g_vulkanSwaps;
  }
  const int count = search(gl) + search(vulkan);
  if (count) {
    rpm::logf("running through a translator: %d calls caught in a library that the game has just loaded", count);
  }
}

unsigned long long libraryChanges() {
  unsigned long long now = 0;
  dl_iterate_phdr([](dl_phdr_info* i, size_t size, void* out) {
    auto& n = *static_cast<unsigned long long*>(out);
    if (size >= offsetof(dl_phdr_info, dlpi_subs) + sizeof(i->dlpi_subs)) {
      n = i->dlpi_adds + i->dlpi_subs;
      return 1;
    }
    ++n;
    return 0;
  }, &now);
  return now;
}

// The Vulkan layer lies next to this library.
void* vulkanLayer() {
  Dl_info own{};
  void* layer = nullptr;
  if (dladdr(reinterpret_cast<void*>(&isOwn), &own) && own.dli_fname) {
    const std::string path = own.dli_fname;
    layer = dlopen((path.substr(0, path.rfind('/') + 1) + "libVkLayer_RemixPlus.so").c_str(), RTLD_NOW | RTLD_LOCAL);
  }
  return layer ? layer : dlopen("libVkLayer_RemixPlus.so", RTLD_NOW | RTLD_LOCAL);
}

void* vulkanLibrary() {
#ifdef __ANDROID__
  static void* const library = dlopen("libvulkan.so", RTLD_NOW | RTLD_LOCAL);
#else
  static void* const library = dlopen("libvulkan.so.1", RTLD_NOW | RTLD_LOCAL);
#endif
  return library;
}

PFN_vkVoidFunction vulkanByName(const char* name) {
  return reinterpret_cast<PFN_vkVoidFunction>(dlsym(vulkanLibrary(), name));
}

Swaps vulkanSwaps() {
  Swaps swaps;
  void* const real = vulkanLibrary();
  void* const layer = real ? vulkanLayer() : nullptr;
  if (!layer) {
    rpm::logf("Vulkan games are not traced here: %s", real ? "the Vulkan layer is missing" : "there is no Vulkan");
    return swaps;
  }
  const auto direct = reinterpret_cast<void (*)(PFN_vkGetInstanceProcAddr, PFN_vkGetDeviceProcAddr, PFN_vkVoidFunction (*)(const char*))>(dlsym(layer, "remixVulkanDirect"));
  const auto ours = reinterpret_cast<PFN_vkGetInstanceProcAddr>(dlsym(layer, "vkGetInstanceProcAddr"));
  const auto instanceProc = reinterpret_cast<PFN_vkGetInstanceProcAddr>(dlsym(real, "vkGetInstanceProcAddr"));
  if (!direct || !ours || !instanceProc) {
    rpm::logf("Vulkan games are not traced here: the Vulkan layer is another version");
    return swaps;
  }
  direct(instanceProc, reinterpret_cast<PFN_vkGetDeviceProcAddr>(dlsym(real, "vkGetDeviceProcAddr")), vulkanByName);
  for (const char* name : { "vkGetInstanceProcAddr", "vkGetDeviceProcAddr", "vkCreateInstance", "vkDestroyInstance", "vkCreateDevice", "vkDestroyDevice" }) {
    add(swaps, dlsym(real, name), reinterpret_cast<void*>(ours(VK_NULL_HANDLE, name)));
  }
  uint32_t count = 0;
  const char* const* const names = remixVulkanNames(&count);
  for (uint32_t i = 0; i < count; ++i) {
    void* const function = dlsym(real, names[i]);
    add(swaps, function, reinterpret_cast<void*>(remixVulkanGuarded(names[i], reinterpret_cast<PFN_vkVoidFunction>(function))));
  }
  add(swaps, reinterpret_cast<void*>(&dlsym), reinterpret_cast<void*>(caughtDlsym));
  inOrder(swaps);
  return swaps;
}

} // namespace

namespace rpm {

bool isTranslated() {
  static const bool translated = [] {
#ifdef __ANDROID__
    FILE* f = std::fopen("/proc/self/maps", "r");
    if (!f) {
      return false;
    }
    char line[1024];
    bool found = false;
    while (!found && std::fgets(line, sizeof(line), f)) {
      found = std::strstr(line, "/libhoudini") || std::strstr(line, "/libndk_translation") || std::strstr(line, "/libberberis");
    }
    std::fclose(f);
    return found;
#else
    return std::getenv("REMIX_MOBILE_TRANSLATED") != nullptr;
#endif
  }();
  return translated;
}

void* translatedFunction(const char* name) {
  for (size_t i = 0; i < std::size(kLibraries); ++i) {
    if (void* const p = library(i) ? dlsym(library(i), name) : nullptr) {
      return p;
    }
  }
  if (!std::strcmp(name, "eglGetProcAddress")) {
    return nullptr;
  }
  static const auto byName = reinterpret_cast<__eglMustCastToProperFunctionPointerType (*)(const char*)>(translatedFunction("eglGetProcAddress"));
  return byName ? reinterpret_cast<void*>(byName(name)) : nullptr;
}

int catchCalls(const std::vector<std::pair<const char*, void*>>& functions) {
  if (g_swaps.empty()) {
    g_functions = functions;
    Swaps swaps;
    for (const auto& f : functions) {
      // The same function can have a different address in each of the libraries.
      for (size_t i = 0; i < std::size(kLibraries); ++i) {
        add(swaps, library(i) ? dlsym(library(i), f.first) : nullptr, f.second);
      }
      add(swaps, dlsym(RTLD_DEFAULT, f.first), f.second);
      add(swaps, translatedFunction(f.first), f.second);
    }
    add(swaps, translatedFunction("eglGetProcAddress"), reinterpret_cast<void*>(caughtEglGetProcAddress));
    add(swaps, dlsym(RTLD_DEFAULT, "eglGetProcAddress"), reinterpret_cast<void*>(caughtEglGetProcAddress));
    add(swaps, reinterpret_cast<void*>(&dlsym), reinterpret_cast<void*>(caughtDlsym));
    add(swaps, reinterpret_cast<void*>(&dlopen), reinterpret_cast<void*>(caughtDlopen));
#ifdef __ANDROID__
    add(swaps, reinterpret_cast<void*>(&android_dlopen_ext), reinterpret_cast<void*>(caughtDlopenExt));
#endif
    inOrder(swaps);
    const std::lock_guard<std::mutex> lock(g_lock);
    g_swaps = std::move(swaps);
  }
  return search(g_swaps);
}

void watchVulkan() {
#if defined(__ANDROID__) && !defined(__arm__) && !defined(__aarch64__)
  return;                                                                    // PC code can be a real layer
#endif
  static std::once_flag once;
  std::call_once(once, [] {
    if (!isTranslated()) {
      return;
    }
    Swaps swaps = vulkanSwaps();
    if (swaps.empty()) {
      return;
    }
    {
      const std::lock_guard<std::mutex> lock(g_lock);
      g_vulkanSwaps = std::move(swaps);
    }
    int caught = search(g_vulkanSwaps);
    logf("running through a translator: %d calls to Vulkan caught in the game", caught);
    // The library with the game's engine often comes a moment later, and asks for Vulkan right away.
    std::thread([caught]() mutable {
      const auto start = std::chrono::steady_clock::now();
      for (unsigned long long last = 0;;) {
        const bool starting = std::chrono::steady_clock::now() - start < std::chrono::seconds(20);
        if (const unsigned long long now = libraryChanges(); now != last) {
          last = now;
          if (const int more = search(g_vulkanSwaps)) {
            caught += more;
            logf("running through a translator: %d more calls to Vulkan caught in the game, %d in total", more, caught);
          }
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(starting ? 2 : 250));
      }
    }).detach();
  });
}

bool librariesChanged() {
  static unsigned long long last = 0;
  const unsigned long long now = libraryChanges();
  const bool changed = now != last;
  last = now;
  return changed;
}

} // namespace rpm
