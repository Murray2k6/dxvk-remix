#include "shader_build.h"

#include "version.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <mutex>
#include <thread>
#include <vector>

namespace rpm {
void logf(const char* fmt, ...) __attribute__((format(printf, 1, 2)));
}

namespace rpm::shader_build {
namespace {

constexpr int64_t kSlowMs = 50;                                         // as on the desktop
constexpr uint32_t kMostThreads = 8;

std::mutex g_lock;
std::condition_variable g_free;
uint32_t g_threads = 2, g_running = 0;
std::atomic<uint32_t> g_queued{ 0 }, g_done{ 0 };
std::array<std::atomic<int64_t>, kMostThreads> g_since{};               // when the compile in each slot began, or 0

std::string g_path;
CacheOptions g_options;
VkPipelineCache g_cache = VK_NULL_HANDLE;
size_t g_savedSize = 0;
bool g_kept = false;

// What comes before the driver's own data in the file.
struct Header {
  char magic[8];
  char build[24];
  uint32_t vendor, device, driver;
  uint8_t uuid[VK_UUID_SIZE];
  uint64_t size;
};

Header headerFor(const VkPhysicalDeviceProperties& p, uint64_t size) {
  Header h{};
  std::memcpy(h.magic, "RPMCACH1", 8);
  std::snprintf(h.build, sizeof(h.build), "%s", kWrapperVersion);
  h.vendor = p.vendorID;
  h.device = p.deviceID;
  h.driver = p.driverVersion;
  std::memcpy(h.uuid, p.pipelineCacheUUID, VK_UUID_SIZE);
  h.size = size;
  return h;
}

int64_t milliseconds() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

// Some drivers crash on the file of another driver version instead of ignoring it, so a file that does not match is not used.
std::vector<char> readCache(const VkPhysicalDeviceProperties& p) {
  std::ifstream f(g_path, std::ios::binary);
  Header h{};
  if (!g_options.persist || g_path.empty() || !f.read(reinterpret_cast<char*>(&h), sizeof(h))) {
    return {};
  }
  Header want = headerFor(p, h.size);
  if (g_options.keepAcrossBuilds) {
    std::memcpy(want.build, h.build, sizeof(h.build));
  }
  if (std::memcmp(&h, &want, sizeof(h)) || h.size > uint64_t(std::max(g_options.maxSizeMb, 1)) << 20) {
    logf("the compiled shaders of the last run belong to another version, GPU or driver");
    return {};
  }
  std::vector<char> data(size_t(h.size));
  f.read(data.data(), std::streamsize(data.size()));
  return size_t(f.gcount()) == data.size() ? data : std::vector<char>();
}

} // namespace

void setCacheFile(const std::string& path) {
  std::lock_guard<std::mutex> l(g_lock);
  g_path = path;
}

void setCacheOptions(const CacheOptions& options) {
  std::lock_guard<std::mutex> l(g_lock);
  g_options = options;
}

VkPipelineCache cache(VkDevice device, const VkPhysicalDeviceProperties& properties) {
  std::lock_guard<std::mutex> l(g_lock);
  if (!g_cache) {
    const std::vector<char> old = readCache(properties);
    VkPipelineCacheCreateInfo ci{ VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO, nullptr, 0, old.size(), old.data() };
    if (vkCreatePipelineCache(device, &ci, nullptr, &g_cache) != VK_SUCCESS) {
      g_cache = VK_NULL_HANDLE;
    }
    g_savedSize = old.size();
    g_kept = !old.empty();
  }
  return g_cache;
}

bool cacheWasKept() {
  std::lock_guard<std::mutex> l(g_lock);
  return g_kept;
}

void saveCache(VkDevice device, const VkPhysicalDeviceProperties& properties) {
  std::lock_guard<std::mutex> l(g_lock);
  size_t size = 0;
  if (!g_options.persist || g_path.empty() || !g_cache || vkGetPipelineCacheData(device, g_cache, &size, nullptr) != VK_SUCCESS || !size || size == g_savedSize) {
    return;
  }
  if (size > size_t(std::max(g_options.maxSizeMb, 1)) << 20) {
    std::remove(g_path.c_str());
    return;
  }
  std::vector<char> data(size);
  if (vkGetPipelineCacheData(device, g_cache, &size, data.data()) != VK_SUCCESS) {
    return;
  }
  // It is written next to the file and moved over it, so that a game closed in the middle keeps the old one.
  const std::string beside = g_path + ".tmp";
  {
    std::ofstream f(beside, std::ios::binary);
    const Header h = headerFor(properties, size);
    f.write(reinterpret_cast<const char*>(&h), sizeof(h));
    f.write(data.data(), std::streamsize(size));
    if (!f) {
      return;
    }
  }
  if (!std::rename(beside.c_str(), g_path.c_str())) {
    g_savedSize = size;
  }
}

void closeCache(VkDevice device) {
  std::lock_guard<std::mutex> l(g_lock);
  vkDestroyPipelineCache(device, g_cache, nullptr);
  g_cache = VK_NULL_HANDLE;
}

void setThreads(uint32_t threads) {
  {
    std::lock_guard<std::mutex> l(g_lock);
    g_threads = std::clamp(threads, 1u, kMostThreads);
  }
  g_free.notify_all();
}

void queue(uint32_t count) { g_queued += count; }

Compile::Compile() {
  std::unique_lock<std::mutex> l(g_lock);
  g_free.wait(l, [] { return g_running < g_threads; });
  ++g_running;
  m_slot = 0;
  while (m_slot + 1 < int(kMostThreads) && g_since[size_t(m_slot)]) {
    ++m_slot;
  }
  g_since[size_t(m_slot)] = milliseconds();
  l.unlock();
  // For the tests: REMIX_MOBILE_SLOW_SHADERS=300 makes every shader take 300 ms longer.
  if (static const char* const slow = std::getenv("REMIX_MOBILE_SLOW_SHADERS"); slow) {
    std::this_thread::sleep_for(std::chrono::milliseconds(std::atoi(slow)));
  }
}

Compile::~Compile() {
  {
    std::lock_guard<std::mutex> l(g_lock);
    g_since[size_t(m_slot)] = 0;
    --g_running;
  }
  ++g_done;
  g_free.notify_one();
}

Counts counts() {
  Counts c;
  const uint32_t done = g_done;
  c.queued = g_queued;
  c.pending = c.queued - std::min(done, c.queued);
  const int64_t now = milliseconds();
  for (const auto& since : g_since) {
    const int64_t start = since;
    c.slow += start && now - start >= kSlowMs;
  }
  return c;
}

} // namespace rpm::shader_build
