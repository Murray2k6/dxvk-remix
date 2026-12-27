#include "translated.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dlfcn.h>
#include <link.h>
#include <sys/mman.h>
#include <unistd.h>
#include <EGL/egl.h>

namespace {

using Swap = std::pair<uintptr_t, uintptr_t>;
std::vector<Swap> g_swaps;   // what to look for and what to put there, in order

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

uintptr_t replacement(uintptr_t function) {
  const auto it = std::lower_bound(g_swaps.begin(), g_swaps.end(), Swap(function, 0));
  return it != g_swaps.end() && it->first == function ? it->second : 0;
}

// Games also look functions up by name.
void* caughtDlsym(void* handle, const char* name) {
  void* const found = dlsym(handle, name);
  const uintptr_t ours = replacement(reinterpret_cast<uintptr_t>(found));
  return ours ? reinterpret_cast<void*>(ours) : found;
}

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

void add(void* from, void* to) {
  if (from && from != to) {
    g_swaps.emplace_back(reinterpret_cast<uintptr_t>(from), reinterpret_cast<uintptr_t>(to));
  }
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
  return i.dlpi_name && std::strstr(i.dlpi_name, "/data/") && !isOwn(i);
#else
  return i.dlpi_name && !*i.dlpi_name && !isOwn(i);
#endif
}

int searchLibrary(dl_phdr_info* i, size_t, void* count) {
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
  const uintptr_t lowest = g_swaps.front().first;
  const uintptr_t highest = g_swaps.back().first;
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
      const uintptr_t ours = replacement(value);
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
      ++*static_cast<int*>(count);
    }
  }
  return 0;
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
    for (const auto& f : functions) {
      // The same function can have a different address in each of the libraries.
      for (size_t i = 0; i < std::size(kLibraries); ++i) {
        add(library(i) ? dlsym(library(i), f.first) : nullptr, f.second);
      }
      add(dlsym(RTLD_DEFAULT, f.first), f.second);
      add(translatedFunction(f.first), f.second);
    }
    add(translatedFunction("eglGetProcAddress"), reinterpret_cast<void*>(caughtEglGetProcAddress));
    add(dlsym(RTLD_DEFAULT, "eglGetProcAddress"), reinterpret_cast<void*>(caughtEglGetProcAddress));
    add(reinterpret_cast<void*>(&dlsym), reinterpret_cast<void*>(caughtDlsym));
    std::sort(g_swaps.begin(), g_swaps.end());
    g_swaps.erase(std::unique(g_swaps.begin(), g_swaps.end()), g_swaps.end());
    if (g_swaps.empty()) {
      return 0;
    }
  }
  int count = 0;
  dl_iterate_phdr(searchLibrary, &count);
  return count;
}

bool librariesChanged() {
  static unsigned long long last = 0;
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
  const bool changed = now != last;
  last = now;
  return changed;
}

} // namespace rpm
