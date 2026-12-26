#include "profile.h"

#ifdef TRACY_ENABLE
#include <signal.h>
#include <sys/socket.h>
#include <unistd.h>

#include <chrono>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <thread>
#include <vector>

namespace rpm::profile {

std::atomic<bool> g_on{ false };
TracyVkCtx g_gpu = nullptr;

namespace {

std::mutex g_lock;
bool g_started = false, g_noNetwork = false;
std::vector<std::string> g_infos;

void send(const std::string& text) { TracyAppInfo(text.data(), text.size()); }

void start() {
  // Tracy listens on the phone for the PC. A game without the permission for the network cannot do that.
  const int probe = socket(AF_INET, SOCK_STREAM, 0);
  g_noNetwork = probe < 0;
  if (g_noNetwork) return;
  close(probe);

  // Tracy handles crashes itself. Games have crash reports of their own, so their handlers are put back.
  const int signals[] = { SIGILL, SIGFPE, SIGSEGV, SIGPIPE, SIGBUS, SIGABRT, SIGPWR };
  struct sigaction before[sizeof(signals) / sizeof(*signals)];
  for (size_t i = 0; i < std::size(signals); ++i) sigaction(signals[i], nullptr, &before[i]);
  tracy::StartupProfiler();
  for (size_t i = 0; i < std::size(signals); ++i) sigaction(signals[i], &before[i], nullptr);

  g_started = true;
  for (const std::string& text : g_infos) send(text);
  // For the tests, which measure from the first frame on.
  if (const char* wait = std::getenv("REMIX_MOBILE_PROFILER_WAIT")) {
    const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(std::atoi(wait));
    while (!TracyIsConnected && std::chrono::steady_clock::now() < end) std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
}

} // namespace

void enable(bool wanted) {
  std::lock_guard<std::mutex> l(g_lock);
  if (wanted && !g_started) start();
  // The profiler itself stays until the game ends, because other threads may be inside of a zone.
  g_on.store(wanted && g_started, std::memory_order_release);
}

State state() {
  std::lock_guard<std::mutex> l(g_lock);
  if (g_noNetwork) return State::NoNetwork;
  return !on() ? State::Off : TracyIsConnected ? State::Connected : State::Waiting;
}

void info(const std::string& text) {
  std::lock_guard<std::mutex> l(g_lock);
  g_infos.push_back(text);
  if (g_started) send(text);
}

void message(const char* text) { if (on()) TracyMessage(text, std::strlen(text)); }

void beginGpu(VkPhysicalDevice phys, VkDevice dev, VkQueue queue, VkCommandBuffer cmd) {
  if (!on() || g_gpu) return;
  g_gpu = TracyVkContext(phys, dev, queue, cmd);
  TracyVkContextName(g_gpu, "Ray tracing", 11);
}

void collectGpu(VkCommandBuffer cmd) { if (on() && g_gpu) TracyVkCollect(g_gpu, cmd); }

void endGpu() {
  if (g_gpu) TracyVkDestroy(g_gpu);
  g_gpu = nullptr;
}

} // namespace rpm::profile
#endif
