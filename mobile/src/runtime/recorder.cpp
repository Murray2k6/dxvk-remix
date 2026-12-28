#include "recorder.h"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <thread>

#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

namespace rpm {
void logf(const char* fmt, ...) __attribute__((format(printf, 1, 2)));
}

namespace rpm::recorder {
namespace {

constexpr uint32_t kMagic = 0x52504d34;
constexpr int64_t kStuckMs = 3000;

struct Record {
  uint32_t magic;
  int32_t freezes;
  int32_t resets;
  int32_t stuck;             // a frame never came back
  int32_t busy;              // a frame is on the GPU
  int64_t busyMs;            // for how long, as last seen by the watching thread
  char version[16];
  char stage[64];
  char frame[160];
  char gpu[800];             // the step the GPU was in, and what its driver said
};

Record g_own{};              // used without a file
Record* g_now = &g_own;
std::string g_last;
int g_freezes = 0;
bool g_resets = false;
std::atomic<int64_t> g_since{ 0 };   // when the frame went to the GPU, or 0

std::mutex g_askLock;
std::function<std::string()> g_ask;

int64_t milliseconds() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

// The game's own threads may all be waiting when something is wrong, so this one takes the time.
void watch() {
  for (;;) {
    std::this_thread::sleep_for(std::chrono::milliseconds(250));
    const int64_t since = g_since;
    const int64_t busy = since ? milliseconds() - since : 0;
    g_now->busyMs = busy;
    if (busy > 1000) {
      std::lock_guard<std::mutex> l(g_askLock);
      if (g_ask) {
        std::snprintf(g_now->gpu, sizeof(g_now->gpu), "%s", g_ask().c_str());
      }
    }
    if (busy > 1000 && g_now != &g_own) {
      msync(g_now, sizeof(Record), MS_SYNC);                          // a phone that is switched off by force forgets what is not on its storage
    }
  }
}

std::string describe(const Record& r) {
  char text[1300];
  std::snprintf(text, sizeof(text), "wrapper %.15s, %.63s; %.159s; %s for %.1f s; %d resets%s%.799s", r.version, r.stage, r.frame, r.busy ? "on the GPU" : "idle", double(r.busyMs) / 1000, r.resets, r.gpu[0] ? "; " : "", r.gpu);
  return text;
}

} // namespace

void open(const std::string& folder, const char* version) {
  static bool opened = false;
  if (opened) {
    return;
  }
  opened = true;
  std::snprintf(g_own.version, sizeof(g_own.version), "%s", version);
  g_own.magic = kMagic;
  if (folder.empty()) {
    return;
  }
  const int file = ::open((folder + "remix_last_run").c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0600);
  if (file < 0) {
    return;
  }
  Record before{};
  const bool known = pread(file, &before, sizeof(before), 0) == ssize_t(sizeof(before)) && before.magic == kMagic;
  void* const map = ftruncate(file, sizeof(Record)) == 0 ? mmap(nullptr, sizeof(Record), PROT_READ | PROT_WRITE, MAP_SHARED, file, 0) : MAP_FAILED;
  ::close(file);
  if (map == MAP_FAILED) {
    return;
  }
  if (known) {
    const bool stuck = before.stuck || (before.busy && before.busyMs >= kStuckMs);
    g_resets = before.resets != 0;
    g_freezes = stuck ? before.freezes + 1 : before.freezes;
    if (stuck || before.resets) {
      g_last = describe(before);
      logf("the last run had trouble with the GPU: %s", g_last.c_str());
    }
  }
  g_own.freezes = g_freezes;
  g_now = static_cast<Record*>(map);
  *g_now = g_own;
  std::thread(watch).detach();
}

void stage(const char* what) {
  std::snprintf(g_now->stage, sizeof(g_now->stage), "%s", what);
}

void submitted(uint64_t frame, uint32_t width, uint32_t height, uint32_t detailWidth, size_t objects, uint32_t jobs, float lastMs) {
  std::snprintf(g_now->frame, sizeof(g_now->frame), "frame %llu at %u x %u, detail %u, %zu objects, %u jobs, the one before took %.0f ms",
    static_cast<unsigned long long>(frame), width, height, detailWidth, objects, jobs, double(lastMs));
  g_since = milliseconds();
  g_now->busy = 1;
}

void finished() {
  g_since = 0;
  g_now->busy = 0;
  g_now->busyMs = 0;
}

void askGpu(std::function<std::string()> where) {
  std::lock_guard<std::mutex> l(g_askLock);
  g_ask = std::move(where);
}

void gaveUp(bool stuck, const std::string& details) {
  ++g_now->resets;
  g_now->stuck = stuck;
  std::snprintf(g_now->gpu, sizeof(g_now->gpu), "%s", details.c_str());
}

void steady() {
  g_now->freezes = 0;
  g_now->resets = 0;
}

bool hadResets() {
  return g_resets;
}

int freezes() {
  return g_freezes;
}

const std::string& lastRun() {
  return g_last;
}

std::string now() {
  return describe(*g_now);
}

} // namespace rpm::recorder
