// Timing zones for the Tracy profiler. The names are the desktop's (src/dxvk/dxvk_scoped_annotation.h). See docs/Profiling.md.
#pragma once
#include <signal.h>
#include <vulkan/vulkan.h>

#include <atomic>
#include <string>

#ifdef TRACY_ENABLE
// TracyVulkan.hpp names this even in a build without call stacks, where Tracy does not have it.
namespace tracy { inline void* Callstack(int) { return nullptr; } }
#include <TracyVulkan.hpp>
#endif

namespace rpm::profile {

enum class State { Off, Waiting, Connected, NoNetwork };

#ifdef TRACY_ENABLE
// Tracy may only be called while this is set. It is never started in a game that does not ask for it.
extern std::atomic<bool> g_on;
inline bool on() { return g_on.load(std::memory_order_acquire); }

void enable(bool wanted);
State state();
// Facts about the game and the phone, shown with the capture. They may come before the profiler is on.
void info(const std::string& text);
void message(const char* text);

// GPU zones need a context for each device. begin() has to be called outside of a command buffer that is being recorded.
void beginGpu(VkPhysicalDevice phys, VkDevice dev, VkQueue queue, VkCommandBuffer cmd);
void collectGpu(VkCommandBuffer cmd);
void endGpu();
extern TracyVkCtx g_gpu;

#define ScopedCpuProfileZoneN(name) ZoneNamedN(TracyConcat(cpuZone, __LINE__), name, rpm::profile::on())
#define ScopedGpuProfileZone(cmd, name) TracyVkNamedZone(rpm::profile::g_gpu, TracyConcat(gpuZone, __LINE__), cmd, name, rpm::profile::on() && rpm::profile::g_gpu)
#define ProfilerPlotValueI64(name, val) do { if (rpm::profile::on()) TracyPlot(name, int64_t(val)); } while (0)
#define ProfilerPlotValueF32(name, val) do { if (rpm::profile::on()) TracyPlot(name, float(val)); } while (0)
#define ProfilerFrame() do { if (rpm::profile::on()) FrameMark; } while (0)
#define ProfilerFrameN(name) do { if (rpm::profile::on()) FrameMarkNamed(name); } while (0)
#else
inline void enable(bool) {}
inline State state() { return State::Off; }
inline void info(const std::string&) {}
inline void message(const char*) {}
inline void beginGpu(VkPhysicalDevice, VkDevice, VkQueue, VkCommandBuffer) {}
inline void collectGpu(VkCommandBuffer) {}
inline void endGpu() {}

#define ScopedCpuProfileZoneN(name)
#define ScopedGpuProfileZone(cmd, name)
#define ProfilerPlotValueI64(name, val) do {} while (0)
#define ProfilerPlotValueF32(name, val) do {} while (0)
#define ProfilerFrame() do {} while (0)
#define ProfilerFrameN(name) do {} while (0)
#endif

} // namespace rpm::profile
