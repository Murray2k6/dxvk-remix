// Writes what a Tracy recording of a game holds as JSON: which game, the time of each pass on the GPU and of each zone on the CPU, and the plots.
// usage: tracy-report FILE.tracy
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <map>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include "server/TracyFileRead.hpp"
#include "server/TracyWorker.hpp"

namespace {

std::string quoted(const std::string& s) {
  std::string out = "\"";
  for (unsigned char c : s) {
    if (c == '"' || c == '\\') { out += '\\'; out += char(c); }
    else if (c < 32) { char b[8]; std::snprintf(b, sizeof(b), "\\u%04x", c); out += b; }
    else out += char(c);
  }
  return out + "\"";
}

// Times in milliseconds. The median does not mind one slow frame, such as the first.
void writeZones(const char* title, std::map<std::string, std::vector<int64_t>>& zones) {
  std::printf("  %s: {", quoted(title).c_str());
  const char* comma = "";
  for (auto& [name, times] : zones) {
    std::sort(times.begin(), times.end());
    double total = 0;
    for (int64_t t : times) { total += double(t); }
    std::printf("%s\n    %s: { \"count\": %zu, \"total\": %.4f, \"median\": %.4f, \"longest\": %.4f }", comma, quoted(name).c_str(), times.size(), total / 1e6, double(times[times.size() / 2]) / 1e6, double(times.back()) / 1e6);
    comma = ",";
  }
  std::printf("\n  },\n");
}

} // namespace

int main(int argc, char** argv) {
  if (argc != 2) { std::fprintf(stderr, "usage: tracy-report FILE.tracy\n"); return 2; }
  std::unique_ptr<tracy::FileRead> file(tracy::FileRead::Open(argv[1]));
  if (!file) { std::fprintf(stderr, "cannot open %s\n", argv[1]); return 1; }
  try {
    tracy::Worker worker(*file);
    while (!worker.AreSourceLocationZonesReady()) { std::this_thread::sleep_for(std::chrono::milliseconds(5)); }

    std::map<std::string, std::vector<int64_t>> cpu, gpu;
    for (const auto& [id, all] : worker.GetSourceLocationZones()) {
      auto& times = cpu[worker.GetZoneName(worker.GetSourceLocation(id))];
      for (const auto& z : all.zones) { if (z.Zone()->IsEndValid()) times.push_back(z.Zone()->End() - z.Zone()->Start()); }
    }
    for (const auto& [id, all] : worker.GetGpuSourceLocationZones()) {
      auto& times = gpu[worker.GetZoneName(worker.GetSourceLocation(id))];
      for (const auto& z : all.zones) { if (z.Zone()->GpuEnd() >= z.Zone()->GpuStart() && z.Zone()->GpuStart() >= 0) times.push_back(z.Zone()->GpuEnd() - z.Zone()->GpuStart()); }
    }
    for (auto* zones : { &cpu, &gpu }) {
      for (auto it = zones->begin(); it != zones->end();) { if (it->second.empty()) it = zones->erase(it); else ++it; }
    }

    std::printf("{\n  \"game\": %s,\n  \"info\": [", quoted(worker.GetCaptureProgram()).c_str());
    const char* comma = "";
    for (const auto& i : worker.GetAppInfo()) { std::printf("%s%s", comma, quoted(worker.GetString(i)).c_str()); comma = ", "; }
    std::printf("],\n  \"frames\": {"); comma = "";
    for (const auto* f : worker.GetFrames()) { std::printf("%s%s: %zu", comma, quoted(f->name ? worker.GetString(f->name) : "Game").c_str(), worker.GetFrameCount(*f)); comma = ", "; }
    std::printf("},\n");
    writeZones("gpu", gpu);
    writeZones("cpu", cpu);
    std::printf("  \"plots\": {"); comma = "";
    for (const auto* p : worker.GetPlots()) {
      if (p->type != tracy::PlotType::User || p->data.empty()) { continue; }
      std::printf("%s\n    %s: { \"min\": %g, \"average\": %g, \"max\": %g }", comma, quoted(worker.GetString(p->name)).c_str(), p->min, p->sum / double(p->data.size()), p->max); comma = ",";
    }
    std::printf("\n  },\n  \"log\": ["); comma = "";
    for (const auto& m : worker.GetMessages()) { std::printf("%s\n    %s", comma, quoted(worker.GetString(m->ref)).c_str()); comma = ","; }
    std::printf("\n  ]\n}\n");
  } catch (const std::exception& e) { std::fprintf(stderr, "%s: %s\n", argv[1], e.what()); return 1; }
  catch (...) { std::fprintf(stderr, "%s was not written by Tracy 0.8\n", argv[1]); return 1; }
  return 0;
}
