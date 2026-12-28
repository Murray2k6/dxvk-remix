// Counts the shaders that are being compiled, for the wait screen and its rules, which are those of the desktop (rtx_initializer.h).
// It also keeps the compiled shaders on the storage, so that only the first start after an update has to wait.
#pragma once
#include <cstdint>
#include <string>
#include <vulkan/vulkan.h>

namespace rpm::shader_build {

struct CacheOptions { bool persist = true, keepAcrossBuilds = false; int maxSizeMb = 2048; };

// Where the compiled shaders are kept. It is read when the first shader is compiled.
void setCacheFile(const std::string& path);
void setCacheOptions(const CacheOptions& options);
// The cache for all shaders of the device.
VkPipelineCache cache(VkDevice device, const VkPhysicalDeviceProperties& properties);
// Whether the cache came from an earlier run.
bool cacheWasKept();
// Writes the cache if anything new is in it.
void saveCache(VkDevice device, const VkPhysicalDeviceProperties& properties);
void closeCache(VkDevice device);

// How many shaders are compiled at the same time.
void setThreads(uint32_t threads);

// This many shaders are going to be compiled. Each needs a Compile of its own afterwards, also when it is left out.
void queue(uint32_t count);
struct Compile {
  Compile();                                                            // waits for its turn
  ~Compile();
  Compile(const Compile&) = delete;
  Compile& operator=(const Compile&) = delete;
private:
  int m_slot;
};

struct Counts {
  uint32_t queued = 0, pending = 0;                                     // since the start, and not done yet
  uint32_t slow = 0;                                                    // in the compiler for longer than a shader from the cache takes
};
Counts counts();

} // namespace rpm::shader_build
