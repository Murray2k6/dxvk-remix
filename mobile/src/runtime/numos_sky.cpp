#include "numos_sky.h"
#include "numos_pack.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <exception>
#include <fstream>
#include <iterator>
#include <mutex>
#include <set>
#include <thread>
#include "numos/log.h"
#include "numos/weather.h"
#include "numos_vulkan.h"
#include "shaders/sky/sky_shared.h"

namespace rpm {

void logf(const char* fmt, ...) __attribute__((format(printf, 1, 2)));

namespace {

using namespace numos;

constexpr float kMissLinearViewZ = 1e9f;
constexpr uint32_t kSlots = 39;

const PassBindingInfo kSkyBindings[] = {
#define NUMOS_PASS_BINDING(slot, set, kind, dim, fmt, var) { slot, set, BindingKind::kind, BindingDim::dim, fmt, var },
#include "sky_passes.inc"
};
const PassInfo kSkyPasses[] = {
#define NUMOS_PASS(name, file, hash, lx, ly, lz, push, bBegin, bCount) { #name, file, hash, { lx, ly, lz }, push, kSkyBindings + (bBegin), bCount },
#include "sky_passes.inc"
};
enum SkyPass : uint32_t {
#define NUMOS_PASS(name, file, hash, lx, ly, lz, push, bBegin, bCount) name,
#include "sky_passes.inc"
  SkyPassCount
};

// The passes that the settings need when nothing was changed. Any other pass is added when it is first asked for.
const PassId kFirstPasses[] = {
  PassId::aerial_perspective_far, PassId::aerial_perspective_froxel_integrate, PassId::aerial_perspective_froxel_lighting_traced,
  PassId::aerial_perspective_tile_depth, PassId::aerial_perspective_tile_depth_dilate, PassId::cloud_cumulus_noise_baker,
  PassId::cloud_denoise, PassId::cloud_detail_noise_mip, PassId::cloud_nvdf_jfa,
  PassId::cloud_nvdf_occupancy, PassId::cloud_nvdf_resolve, PassId::cloud_placement_map_baker,
  PassId::cloud_render, PassId::cloud_secondary_lut, PassId::cloud_shadow_map,
  PassId::cloud_sky_ring_lut, PassId::cloud_sky_transmittance_lut, PassId::cloud_vertical_od,
  PassId::generate_mipmap, PassId::ground_probe, PassId::multiscattering_lut,
  PassId::sky_view_lut, PassId::transmittance_lut,
};

std::mutex g_cacheLock; std::string g_cachePath;

std::vector<uint8_t> readFile(const std::string& path) {
  std::ifstream f(path, std::ios::binary);
  return std::vector<uint8_t>(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
}

void saveCache(const vulkan::VulkanGpu& gpu, size_t oldSize) {
  std::string path; { std::lock_guard<std::mutex> l(g_cacheLock); path = g_cachePath; }
  if (path.empty()) {
    return;
  }
  const std::vector<uint8_t> data = gpu.pipelineCacheData();
  if (data.empty() || data.size() == oldSize) {
    return;
  }
  // Written next to the file and moved over it, so that a game closed in the middle keeps the old one.
  const std::string temp = path + ".tmp";
  { std::ofstream f(temp, std::ios::binary); f.write(reinterpret_cast<const char*>(data.data()), std::streamsize(data.size())); if (!f) { return; } }
  std::rename(temp.c_str(), path.c_str());
}

void onLog(LogLevel level, const char* message, void*) { if (level != LogLevel::Info) { logf("%s", message); } }

float luminance(const Vector3& c) { return 0.2126f * c.x + 0.7152f * c.y + 0.0722f * c.z; }

} // namespace

namespace {
// Hands everything on to NUMOS's Vulkan code, except passes that were not compiled. It remembers those.
struct Gate final : IGpu {
  vulkan::VulkanGpu& gpu; const std::set<uint32_t>& passes; std::set<uint32_t> missing;
  Gate(vulkan::VulkanGpu& g, const std::set<uint32_t>& p) : gpu(g), passes(p) {}
  GpuHandle createTexture(const TextureDesc& d) override { return gpu.createTexture(d); }
  GpuHandle createBuffer(const BufferDesc& d) override { return gpu.createBuffer(d); }
  GpuHandle createSampler(const SamplerDesc& d) override { return gpu.createSampler(d); }
  void destroy(GpuHandle r) override { gpu.destroy(r); }
  ConstantsRegion uploadConstants(const void* d, size_t s) override { return gpu.uploadConstants(d, s); }
  void updateBuffer(GpuHandle b, size_t o, size_t s, const void* d) override { gpu.updateBuffer(b, o, s, d); }
  void copyBuffer(GpuHandle d, size_t o, GpuHandle s, size_t so, size_t n) override { gpu.copyBuffer(d, o, s, so, n); }
  void copyTexture(GpuHandle d, GpuHandle s) override { gpu.copyTexture(d, s); }
  void clearTexture(GpuHandle t, const float c[4]) override { gpu.clearTexture(t, c); }
  void uploadTexture(GpuHandle t, uint32_t m, const void* d, size_t s) override { gpu.uploadTexture(t, m, d, s); }
  void barrier() override { gpu.barrier(); }
  bool readBuffer(GpuHandle r, void* d, size_t s) override { return gpu.readBuffer(r, d, s); }
  void dispatch(const DispatchDesc& d) override {
    if (passes.count(d.pass)) {
      gpu.dispatch(d);
    } else {
      missing.insert(d.pass);
    }
  }
};
} // namespace

struct NumosSky::Instance {
  std::set<uint32_t> passes;
  std::unique_ptr<vulkan::VulkanGpu> gpu;
  std::unique_ptr<Gate> gate;
  std::unique_ptr<Renderer> renderer;
  uint32_t passIndex[SkyPassCount] = {};
  GpuHandle environment = 0, shadow = 0, ping = 0, pong = 0, albedo = 0, base = 0, normal[2] = {}, depth = 0;
  uint32_t width = 0, height = 0, frame = 0, lastCut = 1; uint64_t recording = 0; VkCommandBuffer cmd = VK_NULL_HANDLE;
  bool imported = false, hazeV3 = false;
  float prevView[16], prevProjection[16];
  Camera camera{};
  SkyArgs args{};
  std::string weather; WeatherBlender blender; bool useWeather = false;

  // Runs on the worker thread.
  Instance(VkPhysicalDevice phys, VkDevice dev, bool traced, const std::set<uint32_t>& wanted, const std::atomic<bool>& stop) : passes(wanted) {
    wantPasses(passes);
    vulkan::VulkanGpuCreateInfo ci;
    ci.physicalDevice = phys; ci.device = dev; ci.framesInFlight = 2; ci.rayQuerySupported = traced;
    { std::lock_guard<std::mutex> l(g_cacheLock); if (!g_cachePath.empty()) { ci.pipelineCacheData = readFile(g_cachePath); } }
    const size_t oldSize = ci.pipelineCacheData.size();
    gpu = std::make_unique<vulkan::VulkanGpu>(ci); gate = std::make_unique<Gate>(*gpu, passes);
    for (uint32_t i = 0; i < SkyPassCount; ++i) {
      const std::vector<unsigned char> bytes = unpack(kSkyPasses[i].spirvFile);
      std::vector<uint32_t> words(bytes.size() / 4); std::memcpy(words.data(), bytes.data(), words.size() * 4);
      passIndex[i] = gpu->registerPass(kSkyPasses[i], std::move(words));
    }
    // Half of the cores, so that the game goes on running.
    gpu->createPipelines(1 + std::clamp(std::thread::hardware_concurrency() / 2, 1u, 4u), [&](uint32_t, uint32_t) { return !stop; });
    if (stop) {
      return;
    }
    saveCache(*gpu, oldSize);
    renderer = std::make_unique<Renderer>();
    std::vector<unsigned char> stars = unpack("stars.bin"), milkyWay = unpack("milkyway.bin"), starlight = unpack("starlight_low.bin"), moon = unpack("moon.bin");
    NightSkyAssets night;
    night.stars = stars.data(); night.starsSize = stars.size(); night.milkyWay = milkyWay.data(); night.milkyWaySize = milkyWay.size();
    night.starlightLow = starlight.data(); night.starlightLowSize = starlight.size(); night.moon = moon.data(); night.moonSize = moon.size();
    renderer->setNightSkyAssets(night);
  }

  GpuHandle import(const SkyImage& image) {
    TextureDesc d; d.format = image.format; d.width = image.width; d.height = image.height;
    return gpu->importTexture(image.handle, d);
  }

  void dispatch(SkyPass pass, uint32_t w, uint32_t h, const std::array<Binding, kSlots>& slots) {
    const PassInfo& info = kSkyPasses[pass];
    std::vector<Binding> bindings;
    for (uint32_t i = 0; i < info.bindingCount; ++i) {
      Binding b = slots[info.bindings[i].slot];
      b.slot = info.bindings[i].slot; b.kind = info.bindings[i].kind;
      if (b.kind == BindingKind::StorageTexture) {
        b.mipCount = 1;
      }
      bindings.push_back(b);
    }
    DispatchDesc d;
    d.pass = passIndex[pass]; d.bindings = bindings.data(); d.bindingCount = uint32_t(bindings.size());
    d.groupsX = (w + 7) / 8; d.groupsY = (h + 7) / 8;
    gpu->dispatch(d);
  }

  // Everything NUMOS made this frame, by slot.
  std::array<Binding, kSlots> bindings() {
    const FrameOutputs& o = renderer->outputs();
    std::array<Binding, kSlots> s{};
    auto constants = [&](uint32_t slot, const void* data, size_t size) {
      const IGpu::ConstantsRegion r = gpu->uploadConstants(data, size);
      s[slot].resource = r.buffer; s[slot].offset = r.offset; s[slot].size = r.size;
    };
    constants(SKY_ARGS, &args, sizeof(args)); constants(SKY_CAMERA, &camera, sizeof(camera)); constants(SKY_ATMOSPHERE_ARGS, &o.args, sizeof(o.args));
    const std::pair<uint32_t, GpuHandle> resources[] = {
      { SKY_TRANSMITTANCE_LUT, o.transmittanceLut }, { SKY_MULTISCATTERING_LUT, o.multiscatteringLut }, { SKY_VIEW_LUT, o.skyViewLut }, { SKY_VIEW_SAMPLER, o.skyViewSampler },
      { SKY_CLOUD_TRANSMITTANCE, o.cloudSkyTransmittanceLut }, { SKY_CLOUD_SHADOW_MAP, o.cloudShadowMap }, { SKY_CLOUD_NOISE_SAMPLER, o.cloudNoiseSampler },
      { SKY_CLOUD_SECONDARY_LUT, o.cloudSecondaryLut }, { SKY_STAR_CELLS, o.nightSkyStarCells }, { SKY_STARS, o.nightSkyStars }, { SKY_MILKY_WAY, o.nightSkyMilkyWay },
      { SKY_STARLIGHT_LOW, o.nightSkyStarlightLow }, { SKY_MOON, o.nightSkyMoon }, { SKY_NEAR_SCATTER, o.apNearScatter }, { SKY_FAR_SCATTER, o.apFarScatter },
      { SKY_FAR_TRANSMITTANCE, o.apFarTransmittance }, { SKY_FROXEL_AUX, o.apFroxelAux }, { SKY_LIGHTS, o.apLights }, { SKY_LIGHT_CLUSTERS, o.apLightClusters },
      { SKY_TILE_DEPTH, o.apTileDepth }, { SKY_LINEAR_SAMPLER, o.linearClampSampler }, { SKY_CLOUD_RENDER, o.cloudRender }, { SKY_CLOUD_DEPTH, o.cloudDepth },
      { SKY_HAZE_REFERENCE, o.hazeReference }, { SKY_HAZE_FAR_SUN, o.hazeFarSun }, { SKY_HAZE_SHAPING_ATLAS, o.hazeShapingAtlas }, { SKY_HAZE_SHAPING_SAMPLER, o.hazeShapingSampler },
      { SKY_LINEAR_VIEW_Z, depth }, { SKY_OUT_ENVIRONMENT, environment }, { SKY_OUT_SHADOW, shadow }, { SKY_LIGHT_PING, ping }, { SKY_LIGHT_PONG, pong }, { SKY_ALBEDO, albedo }, { SKY_BASE, base },
    };
    for (const auto& [slot, handle] : resources) {
      s[slot].resource = handle;
    }
    return s;
  }
};

struct NumosSky::Worker {
  std::atomic<bool> stop{ false }, finished{ false };
  uint32_t total = 0;
  std::unique_ptr<Instance> made; std::string error;
  std::thread thread;
  Worker(VkPhysicalDevice phys, VkDevice dev, bool traced, std::set<uint32_t> passes) : total(uint32_t(passes.size())) {
    thread = std::thread([this, phys, dev, traced, passes = std::move(passes)] {
      try { made = std::make_unique<Instance>(phys, dev, traced, passes, stop); } catch (const std::exception& e) { error = e.what(); }
      finished = true;
    });
  }
  ~Worker() { stop = true; thread.join(); }
};

NumosSky::NumosSky(VkPhysicalDevice phys, VkDevice dev, bool traced, std::string missing) : m_phys(phys), m_dev(dev), m_traced(traced), m_reason(std::move(missing)) {
  setLogCallback(onLog, nullptr);
  VkPhysicalDeviceProperties props; vkGetPhysicalDeviceProperties(phys, &props);
  for (uint32_t i = 0; i < passCount() && m_reason.empty(); ++i) {
    const PassInfo& p = passInfo(i);
    if (p.localSize[0] * p.localSize[1] * p.localSize[2] > props.limits.maxComputeWorkGroupInvocations) {
      m_reason = "compute groups of " + std::to_string(p.localSize[0] * p.localSize[1] * p.localSize[2]);
    }
  }
}
NumosSky::~NumosSky() = default;

void NumosSky::setCacheFile(const std::string& path) { std::lock_guard<std::mutex> l(g_cacheLock); g_cachePath = path; }

SkyStatus NumosSky::status() const {
  SkyStatus s; s.reason = m_reason;
  if (!m_reason.empty()) { s.state = SkyStatus::Unavailable; }
  else if (m_current) { s.state = SkyStatus::Ready; }
  else if (m_worker && !m_worker->stop) { s.state = SkyStatus::Preparing; s.total = m_worker->total; s.done = std::min(loadedPasses(), s.total); }
  return s;
}

// Takes over what the worker made.
void NumosSky::collect() {
  if (m_worker && m_worker->finished) {
    std::unique_ptr<Instance> made = std::move(m_worker->made);
    if (!m_worker->error.empty()) {
      m_reason = m_worker->error; logf("the Numos sky is unavailable: %s", m_reason.c_str());
    } else if (made && made->renderer) {
      if (m_current) {
        made->renderer->setSimulationState(m_current->renderer->simulationState());
      }
      logf("the Numos sky is ready: %zu shaders", made->passes.size());
      if (std::getenv("REMIX_SKY_PASSES")) for (uint32_t p : made->passes) std::fprintf(stderr, "  PassId::%s,\n", passInfo(p).name);
      m_current = std::move(made);
    }
    m_worker.reset();
  }
}

// Starts the worker when something is missing.
void NumosSky::prepare() {
  std::set<uint32_t> passes = m_current ? m_current->passes : std::set<uint32_t>();
  if (!m_current) {
    for (PassId p : kFirstPasses) {
      passes.insert(uint32_t(p));
    }
  }
  const size_t before = passes.size();
  if (m_current) {
    passes.insert(m_current->gate->missing.begin(), m_current->gate->missing.end());
  }
  if (!m_current || passes.size() != before) {
    m_worker = std::make_unique<Worker>(m_phys, m_dev, m_traced, std::move(passes));
  }
}

bool NumosSky::update(bool wanted, bool wait) {
  if (!m_reason.empty()) {
    return false;
  }
  if (wait && wanted) {
    collect();
    if (!m_worker) {
      prepare();
    }
    if (m_worker) {
      while (!m_worker->finished) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
      }
    }
  }
  collect();
  if (!wanted) {
    m_current.reset();
    if (m_worker) {
      m_worker->stop = true;     // joined once the shader it is on is done
    }
    return false;
  }
  if (!m_worker) {
    prepare();
  }
  return m_current != nullptr;
}

void NumosSky::giveUp(const char* why) { m_reason = why; logf("the Numos sky stopped: %s", why); }

bool NumosSky::begin(VkCommandBuffer cmd, const SkyInput& input, const SkyImages& images, SkyOutput& output) try {
  Instance& i = *m_current;
  ++i.frame; i.cmd = cmd;
  i.gpu->beginFrame(cmd, ++i.recording);
  if (!i.imported || m_imagesChanged) {
    for (GpuHandle h : { i.environment, i.shadow, i.ping, i.pong, i.albedo, i.base, i.normal[0], i.normal[1] }) {
      if (h) {
        i.gpu->destroy(h);
      }
    }
    i.environment = i.import(images.environment); i.shadow = i.import(images.shadow); i.ping = i.import(images.ping); i.pong = i.import(images.pong);
    i.albedo = i.import(images.albedo); i.base = i.import(images.base); i.normal[0] = i.import(images.normal[0]); i.normal[1] = i.import(images.normal[1]);
    i.imported = true; m_imagesChanged = false;
  }
  if (!i.depth || i.width != input.width || i.height != input.height) {
    if (i.depth) {
      i.gpu->destroy(i.depth);
    }
    TextureDesc d; d.format = Format::R32Float; d.width = i.width = input.width; d.height = i.height = input.height;
    i.depth = i.gpu->createTexture(d);
  }

  const bool cut = input.cameraCut || i.frame == 1;
  if (cut) {
    i.lastCut = i.frame;
  }
  const float* prevView = cut ? input.view : i.prevView; const float* prevProjection = cut ? input.projection : i.prevProjection;
  i.camera = makeCamera(input.view, input.projection, prevView, prevProjection, 0, 0, input.width, input.height, 0.1f * input.unitsPerMeter, input.rightHanded);
  std::memcpy(i.prevView, input.view, sizeof(i.prevView)); std::memcpy(i.prevProjection, input.projection, sizeof(i.prevProjection));

  FrameInputs in;
  in.frameIndex = i.frame; in.deltaSeconds = input.deltaSeconds; in.cameraCut = cut; in.lastCameraCutFrame = i.lastCut;
  in.camera = i.camera;
  std::memcpy(in.viewToWorld, &i.camera.viewToWorld, sizeof(in.viewToWorld)); std::memcpy(in.projectionToView, &i.camera.projectionToView, sizeof(in.projectionToView));
  in.cameraPosition = in.cameraPositionGame = Vector3(in.viewToWorld[12], in.viewToWorld[13], in.viewToWorld[14]);
  const float forward = input.rightHanded ? -1.0f : 1.0f;
  in.cameraForward = Vector3(input.view[2] * forward, input.view[6] * forward, input.view[10] * forward);
  in.zUp = input.zUp; in.hostUnitsPerMeter = input.unitsPerMeter;
  in.renderWidth = input.width; in.renderHeight = input.height; in.outputWidth = input.outputWidth; in.outputHeight = input.outputHeight;
  in.opaqueTlas = GpuHandle(input.tlas);
  in.localLights = input.lights.data(); in.localLightCount = uint32_t(input.lights.size());
  in.lightningStrike = input.lightningStrike;

  WeatherPreset preset;
  const bool named = weatherPresetFromName(input.weather.c_str(), preset);
  const WeatherSnapshot target = named ? weatherPreset(preset, input.settings) : weatherFromSettings(input.settings);
  if (i.weather != input.weather) {
    if (!i.useWeather) {
      i.blender = WeatherBlender(weatherFromSettings(input.settings));
    }
    i.blender.setTarget(target, i.frame == 1 ? 0.0f : input.weatherSeconds);
    i.weather = input.weather; i.useWeather = true;
  }
  i.blender.update(input.deltaSeconds);
  if (!named && !i.blender.transitioning()) {
    i.useWeather = false;        // back on the settings, which can be changed freely again
  }
  in.weather = i.useWeather ? &i.blender.current() : nullptr;

  i.renderer->setSettings(input.settings);
  i.renderer->beginFrame(*i.gate, in);

  const FrameOutputs& o = i.renderer->outputs();
  i.hazeV3 = input.settings.hazeMode != 0;
  output.radianceScale = o.radianceScale > 0 ? o.radianceScale : 1.0f;
  output.shadowHalfExtent = std::max(o.args.worldUnitsPerKm * 4.0f, 1.0f);
  i.args = {}; i.args.toSun = vec3(0, 1, 0); i.args.toMoon = vec3(0, 1, 0);
  uint32_t moon = 0; float brightest = 0;
  for (uint32_t m = FrameOutputs::kFirstMoonLight; m < FrameOutputs::kLightningLight; ++m) {
    if (o.lights[m].active && luminance(o.lights[m].radiance) > brightest) {
      brightest = luminance(o.lights[m].radiance); moon = m;
    }
  }
  const float sun = o.lights[FrameOutputs::kSunLight].active ? luminance(o.lights[FrameOutputs::kSunLight].radiance) : 0.0f;
  output.lights.clear();
  for (uint32_t l = 0; l < std::size(o.lights); ++l) {
    const EmittedLight& e = o.lights[l];
    const bool distant = e.type == EmittedLight::Type::Distant;
    // One shadow ray is shared by all distant lights, so one that adds nothing visible only costs the others.
    if (!e.active || luminance(e.radiance) <= 0 || (distant && luminance(e.radiance) < 0.002f * std::max(sun, brightest))) {
      continue;
    }
    SkyLight s{ distant, { e.direction.x, e.direction.y, e.direction.z }, { e.position.x, e.position.y, e.position.z }, e.radius, std::cos(std::max(e.halfAngle, 0.0025f)),
                { e.radiance.x, e.radiance.y, e.radiance.z }, 0 };
    if (l == FrameOutputs::kSunLight || l == moon) {
      const vec3 to(-e.direction.x, -e.direction.y, -e.direction.z);
      (l == moon ? i.args.toMoon : i.args.toSun) = to; std::memcpy(l == moon ? output.toMoon : output.toSun, &to, sizeof(output.toSun));
      s.shadowChannel = !e.cloudShadowed ? 0 : l == moon ? 2 : 1;
    }
    output.lights.push_back(s);
  }
  i.args.missLinearViewZ = kMissLinearViewZ; i.args.shadowHalfExtent = output.shadowHalfExtent;
  i.args.cameraPosition = vec3(in.cameraPosition.x, in.cameraPosition.y, in.cameraPosition.z);
  i.args.zUp = input.zUp; i.args.frameIndex = i.frame; i.args.width = input.width; i.args.height = input.height;

  const std::array<Binding, kSlots> slots = i.bindings();
  i.dispatch(sky_environment, images.environment.width, images.environment.height, slots);
  i.dispatch(sky_cloud_shadow, images.shadow.width, images.shadow.height, slots);
  return true;
} catch (const std::exception& e) {
  giveUp(e.what());
  return false;
}

void NumosSky::finish(VkCommandBuffer cmd, uint32_t normalIndex, bool lightInPong) try {
  Instance& i = *m_current;
  i.args.lightInPong = lightInPong;
  // The backend keeps what it uses per frame, so the second command buffer counts as a frame of its own.
  if (cmd != i.cmd) {
    i.gpu->endFrame();
    i.gpu->beginFrame(cmd, ++i.recording);
  }
  std::array<Binding, kSlots> slots = i.bindings();
  slots[SKY_NORMAL].resource = i.normal[normalIndex];
  i.dispatch(sky_depth, i.width, i.height, slots);
  i.renderer->dispatchPostDepth(*i.gate, i.depth, kMissLinearViewZ);
  // The clouds and the haze exist only now.
  slots = i.bindings();
  i.dispatch(i.hazeV3 ? sky_composite_v3 : sky_composite, i.width, i.height, slots);
  i.gpu->endFrame();
} catch (const std::exception& e) {
  giveUp(e.what());
}

} // namespace rpm
