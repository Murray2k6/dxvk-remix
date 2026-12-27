// The Remix Plus C API (remix_c.h) on top of the mobile renderer.
#define XXH_INLINE_ALL
#include "../../../src/util/xxHash/xxhash.h"
#include "../usd/capture.h"
#include "../usd/mods.h"
#include "profile.h"
#include "remix_mobile.h"
#include "renderer.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <memory>
#include <utility>
#include <mutex>
#include <set>
#include <unordered_set>

using namespace rpm;

// Opacity: the lowest and the highest alpha in each of 32 by 32 parts of the texture.
struct remixapi_TextureHandle_T { uint64_t hash; Texture* gpu; bool srgbData; std::vector<std::array<uint8_t, 2>> opacity = {}; uint32_t version = 0; };
struct remixapi_MaterialHandle_T {
  uint64_t hash = 0, albedoTex = 0, emissiveTex = 0, roughnessTex = 0, metallicTex = 0, normalTex = 0; int mod = -1;   // mod: its number in the mods' list
  float albedo[4] = { 1, 1, 1, 1 }, tint[3] = { 1, 1, 1 }, emissive[3] = { 0, 0, 0 };
  float emissiveIntensity = 0, roughness = 0.7f, metallic = 0;
  uint8_t filterMode = 1, wrapU = 1, wrapV = 1, alphaRef = 0;
  int alphaTestType = 7, blendType = -1;
  bool useDrawCallAlpha = false;
  float uvScale[2] = { 1, 1 }, uvOffset[2] = { 0, 0 }, uvRotation = 0, scrollRate = 0, scrollAngle = 0;
};
// The name comes from the triangles, so it is the same in every run.
// A cutout in two parts: triangles without any hole, and those whose texture each ray has to look at. Triangles that are all hole are left out.
struct CutoutParts { Mesh *solid = nullptr, *rest = nullptr; };
struct remixapi_MeshHandle_T { uint64_t hash; Mesh* gpu; std::vector<remixapi_MaterialHandle> materials; std::vector<std::array<float, 12>> lastTransforms, transforms; uint64_t lastFrame = 0, name = 0, posedName = 0; bool posed = false; std::vector<std::array<float, 6>> spots; std::map<uint64_t, CutoutParts> parts; };   // spots: places on it, with their normals, where particles start
struct remixapi_LightHandle_T { uint64_t hash; GpuLight light; bool distant; };

namespace {

struct Options {
  bool enableRaytracing = true, zUp = false, ignoreBakedVertexColor = false, syncPresent = false, profiler = false, fullDetail = true, premultipliedAlpha = false;
  int pathMaxBounces = 1, fallbackLightMode = 1, samplesPerPixel = 1, denoisePasses = 4, maxHistory = 32, blasTriangles = 250000;
  int upscaler = 0;                                     // 0 automatic, 1 Snapdragon GSR 1, 2 Snapdragon GSR 2
  int autoResolution = 2; float autoResolutionMs = 50;   // 0 never, 1 on GPUs without ray tracing hardware, 2 always
  float resolutionScale = 0, fallbackLightAngle = 5, skyBrightness = 1, emissiveIntensity = 1, exposureBias = 0, exposure = 0.5f, vertexColorStrength = 0.6f;
  float fallbackLightDirection[3] = { -0.2f, -1, 0.4f }, fallbackLightRadiance[3] = { 1.6f, 1.8f, 2 };
  float skyZenith[3] = { 0.20f, 0.35f, 0.65f }, skyHorizon[3] = { 0.55f, 0.62f, 0.70f };
  // The Remix Plus sky. Most phone engines count in meters, which is a scene scale of 0.01.
  int skyMode = 0; float sceneScale = 0.01f, weatherSeconds = 10; std::string weather; numos::Settings sky;
  // Auto exposure, the meter of Remix Plus.
  bool autoExposure = true; float meterTarget = 0.2f, meterSpeed = 2, meterMiddle = 0.75f, meterMinEv = -16, meterMaxEv = 4, meterSkyWeight = 1, meterSkyLow = 0.01f, meterSkyHigh = 0.1f, meterCoverage = 0.05f;
  float nightStops = 0, nightEv = 0, dayEv = 12;
  // The rest of the desktop's rendering menu that a phone can do.
  bool directLight = true, bounces = true, roulette = true, whiteMaterial = false, bloom = false, postFx = false, vignette = true, aberration = true, motionBlur = false;
  int minBounces = 1, bloomSteps = 5, debugView = 0, viewDistanceMode = 0;
  float rouletteMax = 0.9f, fireflies = 20, bloomStrength = 1, bloomThreshold = 0.25f, vignetteStrength = 0.6f, vignetteRadius = 0.8f, vignetteSoftness = 0.2f, aberrationAmount = 0.02f, aberrationMiddle = 0.975f, viewDistance = 500;
  float exposureFraction = 0.4f;                                       // of the time between two frames, for the motion blur
  float hexCell = 0.5f;                                                // of the texture, for rtx.hexTilingTextures
  float particleRate = 100, particleLife = 1, particleSize = 10, particleSpeed = 0, particleGravity = 0;   // for rtx.particleEmitterTextures, in centimeters and seconds
  float effectLight = 1, effectLightRadius = 5, effectLightColor[3] = { 1, 1, 1 };   // for the textures in rtx.lightConverter
  bool replacements = true, replaceMaterials = true, replaceMeshes = true, replaceLights = true; int replacementTextureSize = 1024;   // Remix mods
  float albedoScale = 1, albedoBias = 0, roughnessScale = 1, roughnessBias = 0, metallicScale = 1, metallicBias = 0;
};

struct DrawnInstance { remixapi_MeshHandle mesh; float transform[3][4]; float previous[3][4]; uint32_t category; bool doubleSided; remixapi_MaterialHandle overrideMaterial; bool hasBlend; remixapi_InstanceInfoBlendEXT blend; };

struct State {
  std::mutex lock;
  std::unique_ptr<Renderer> renderer;
  Options opt; bool lightning = false;
  float adapted = 1; bool metered = false; std::chrono::steady_clock::time_point lastFrame{};
  std::map<std::string, std::unordered_set<uint64_t>> textureSets;
  std::map<std::string, std::string> gameValues;                       // survives Shutdown
  std::unordered_map<uint64_t, remixapi_TextureHandle> textures;
  std::unordered_map<uint64_t, remixapi_MaterialHandle> materials;
  std::unordered_map<uint64_t, remixapi_MeshHandle> meshes;
  std::unordered_map<uint64_t, remixapi_LightHandle> lights;
  std::set<const void*> live;                                          // every handle that may be passed in
  std::vector<DrawnInstance> drawn;
  struct Culled { DrawnInstance instance; uint64_t seen; };
  struct GameLight { float place[4], color[3], falloff[3]; };
  std::vector<GameLight> gameLights; std::unordered_map<uint64_t, std::array<float, 12>> screens;   // what the wrapper found in the game's shaders and its other pictures
  std::unordered_map<uint64_t, Culled> culled;                         // with rtx.antiCulling.antiCullingTextures
  struct { int stage = 0; float x = 0, y = 0; uint64_t frame = 0, name = 0; std::vector<uint64_t> names; std::chrono::steady_clock::time_point since; } pick;   // stage: 1 asked for, 2 on the GPU, 3 answered
  uint32_t jitterStep = 0;
  struct Particle { float place[3], speed[3], age, life; };
  struct Emitter { std::vector<Particle> particles; float owed = 0; };
  std::unordered_map<const remixapi_MaterialHandle_T*, Emitter> emitters; remixapi_MeshHandle particleMesh = nullptr; uint32_t random = 1;
  std::map<std::pair<uint32_t, uint32_t>, uint32_t> ignored;
  uint32_t outWidth = 1280, outHeight = 720;
  std::unordered_map<uint64_t, GpuLight> lastLights; float history = 255;
  bool haveCamera = false, cameraCut = false;
  float view[4][4], proj[4][4], prevViewProj[16]; bool havePrev = false;
  uint64_t frame = 1;
  remixapi_UIState ui = REMIXAPI_UI_STATE_NONE;
  PFN_remixapi_BridgeCallback beginScene = nullptr, endScene = nullptr, present = nullptr;
  std::string dataFolders, game; usd::Mods mods; bool modsAsked = false; std::unordered_map<std::string, uint64_t> modTextures; std::unordered_map<uint64_t, std::vector<remixapi_MeshHandle>> modMeshes; std::vector<std::unique_ptr<remixapi_MaterialHandle_T>> modMaterials;
  std::thread capturing; std::mutex captureLock; remixapi_MobileCapture capture{}; bool captureWanted = false;
  remixapi_MobileStats stats{}; float autoScale = 1, slowness = 0; int sinceResize = 0; bool detailWithoutPicture = false; int detailStep = 0, detailMost = 3; uint64_t detailRetry = 0; bool measured = false; uint32_t care = 0; std::string failure;
};
State& g = *new State;                                                // never destroyed: a game that ends does not wait for our threads

using Lock = std::lock_guard<std::mutex>;
constexpr auto OK = REMIXAPI_ERROR_CODE_SUCCESS;
constexpr auto FAIL = REMIXAPI_ERROR_CODE_GENERAL_FAILURE;
constexpr auto BAD_ARGS = REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
constexpr auto NOT_STARTED = REMIXAPI_ERROR_CODE_REMIX_DEVICE_WAS_NOT_REGISTERED;

bool alive(const void* h) { return h && g.live.count(h); }

// ---------------------------------------------------------------- pNext chains

struct Base { remixapi_StructType sType; void* pNext; };
const std::pair<uint32_t, uint32_t> kReads[] = {
  { REMIXAPI_FUNCTION_CREATE_MATERIAL, REMIXAPI_STRUCT_TYPE_MATERIAL_INFO }, { REMIXAPI_FUNCTION_CREATE_MATERIAL, REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_OPAQUE_EXT },
  { REMIXAPI_FUNCTION_CREATE_MATERIAL, REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_OPAQUE_ALBEDO_TINT_EXT }, { REMIXAPI_FUNCTION_CREATE_MATERIAL, REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_TEXTURE_TRANSFORM_EXT },
  { REMIXAPI_FUNCTION_CREATE_MESH, REMIXAPI_STRUCT_TYPE_MESH_INFO },
  { REMIXAPI_FUNCTION_SETUP_CAMERA, REMIXAPI_STRUCT_TYPE_CAMERA_INFO }, { REMIXAPI_FUNCTION_SETUP_CAMERA, REMIXAPI_STRUCT_TYPE_CAMERA_INFO_PARAMETERIZED_EXT },
  { REMIXAPI_FUNCTION_SETUP_CAMERA, REMIXAPI_STRUCT_TYPE_CAMERA_INFO_FRAME_EVENTS_EXT },
  { REMIXAPI_FUNCTION_DRAW_INSTANCE, REMIXAPI_STRUCT_TYPE_INSTANCE_INFO }, { REMIXAPI_FUNCTION_DRAW_INSTANCE, REMIXAPI_STRUCT_TYPE_INSTANCE_INFO_BLEND_EXT },
  { REMIXAPI_FUNCTION_DRAW_INSTANCE, REMIXAPI_STRUCT_TYPE_INSTANCE_INFO_MATERIAL_OVERRIDE_EXT },
  { REMIXAPI_FUNCTION_CREATE_LIGHT, REMIXAPI_STRUCT_TYPE_LIGHT_INFO }, { REMIXAPI_FUNCTION_CREATE_LIGHT, REMIXAPI_STRUCT_TYPE_LIGHT_INFO_SPHERE_EXT },
  { REMIXAPI_FUNCTION_CREATE_LIGHT, REMIXAPI_STRUCT_TYPE_LIGHT_INFO_RECT_EXT }, { REMIXAPI_FUNCTION_CREATE_LIGHT, REMIXAPI_STRUCT_TYPE_LIGHT_INFO_DISK_EXT },
  { REMIXAPI_FUNCTION_CREATE_LIGHT, REMIXAPI_STRUCT_TYPE_LIGHT_INFO_DISTANT_EXT },
  { REMIXAPI_FUNCTION_UPDATE_LIGHT_DEFINITION, REMIXAPI_STRUCT_TYPE_LIGHT_INFO }, { REMIXAPI_FUNCTION_UPDATE_LIGHT_DEFINITION, REMIXAPI_STRUCT_TYPE_LIGHT_INFO_SPHERE_EXT },
  { REMIXAPI_FUNCTION_UPDATE_LIGHT_DEFINITION, REMIXAPI_STRUCT_TYPE_LIGHT_INFO_RECT_EXT }, { REMIXAPI_FUNCTION_UPDATE_LIGHT_DEFINITION, REMIXAPI_STRUCT_TYPE_LIGHT_INFO_DISK_EXT },
  { REMIXAPI_FUNCTION_UPDATE_LIGHT_DEFINITION, REMIXAPI_STRUCT_TYPE_LIGHT_INFO_DISTANT_EXT },
  { REMIXAPI_FUNCTION_CREATE_TEXTURE, REMIXAPI_STRUCT_TYPE_TEXTURE_INFO }, { REMIXAPI_FUNCTION_CREATE_TEXTURE, REMIXAPI_STRUCT_TYPE_TEXTURE_INFO_HOST_IMPORT_EXT },
};
bool reads(uint32_t function, uint32_t sType) { return std::find(std::begin(kReads), std::end(kReads), std::make_pair(function, sType)) != std::end(kReads); }

template <typename T> const T* find(const void* chain, remixapi_StructType type) {
  for (auto* b = static_cast<const Base*>(chain); b; b = static_cast<const Base*>(b->pNext)) if (b->sType == type) return reinterpret_cast<const T*>(b);
  return nullptr;
}
void noteIgnored(uint32_t function, const void* chain) {
  for (auto* b = static_cast<const Base*>(chain); b; b = static_cast<const Base*>(b->pNext)) {
    if (reads(function, b->sType)) continue;
    auto key = std::make_pair(function, uint32_t(b->sType));
    if (g.ignored.count(key) || g.ignored.size() < 64) ++g.ignored[key];
  }
}

// ---------------------------------------------------------------- math. mat4 memory is the D3D9 row-vector layout, the same bytes as GL column-major.

void mul(const float a[16], const float b[16], float out[16]) { // out = a then b, for row vectors
  float r[16];
  for (int i = 0; i < 4; ++i) for (int j = 0; j < 4; ++j) { r[i * 4 + j] = 0; for (int k = 0; k < 4; ++k) r[i * 4 + j] += a[i * 4 + k] * b[k * 4 + j]; }
  std::memcpy(out, r, sizeof(r));
}
bool invertAffine(const float m[16], float out[16]) {
  double a = m[0], b = m[1], c = m[2], d = m[4], e = m[5], f = m[6], p = m[8], q = m[9], r = m[10];
  double det = a * (e * r - f * q) - b * (d * r - f * p) + c * (d * q - e * p);
  if (!(std::fabs(det) > 1e-30)) return false;
  double i[9] = { (e * r - f * q) / det, (c * q - b * r) / det, (b * f - c * e) / det, (f * p - d * r) / det, (a * r - c * p) / det, (c * d - a * f) / det, (d * q - e * p) / det, (b * p - a * q) / det, (a * e - b * d) / det };
  for (int y = 0; y < 3; ++y) { for (int x = 0; x < 3; ++x) out[y * 4 + x] = float(i[y * 3 + x]); out[y * 4 + 3] = 0; }
  for (int x = 0; x < 3; ++x) out[12 + x] = float(-(m[12] * i[x] + m[13] * i[3 + x] + m[14] * i[6 + x]));
  out[15] = 1;
  return true;
}
void normalize(float v[3]) { float l = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]); if (l > 0) for (int i = 0; i < 3; ++i) v[i] /= l; }
uint32_t packNormal(const float n[3]) {
  float v[3] = { n[0], n[1], n[2] }; normalize(v); uint32_t out = 0;
  for (int i = 0; i < 3; ++i) out |= uint32_t(uint8_t(int8_t(std::lround(std::clamp(v[i], -1.0f, 1.0f) * 127)))) << (8 * i);
  return out;
}

// ---------------------------------------------------------------- options

bool parseHash(const char* s, uint64_t& out) { char* end; out = std::strtoull(s, &end, 16); while (*end == ' ' || *end == '\t') ++end; return end != s && !*end && out; }
bool isTextureSet(const std::string& key) { return key == "rtx.lightConverter" || key == "rtx.ignoreLights" || (key.compare(0, 4, "rtx.") == 0 && key.size() > 12 && key.compare(key.size() - 8, 8, "Textures") == 0); }

bool parse(const char* v, float& o) { char* e; float x = std::strtof(v, &e); if (e == v || !std::isfinite(x)) return false; o = x; return true; }
bool parse(const char* v, int& o) { char* e; long x = std::strtol(v, &e, 10); if (e == v) return false; o = int(x); return true; }
bool parse(const char* v, std::string& o) { o = v; return true; }
bool parse(const char* v, bool& o) { std::string s(v); for (char& c : s) c = char(std::tolower(c)); if (s == "true" || s == "1") o = true; else if (s == "false" || s == "0") o = false; else return false; return true; }
bool parse(const char* v, float (&o)[3]) { float t[3]; if (std::sscanf(v, "%f , %f , %f", &t[0], &t[1], &t[2]) != 3) return false; std::memcpy(o, t, sizeof(t)); return true; }

// Calls fn with the option that key names. One list for reading and writing.
template <typename F> bool withOption(const std::string& key, F&& fn) {
  Options& o = g.opt;
#define RPM_OPT(name, field) if (key == name) { fn(o.field); return true; }
  RPM_OPT("rtx.enableRaytracing", enableRaytracing) RPM_OPT("rtx.zUp", zUp) RPM_OPT("rtx.ignoreAllVertexColorBakedLighting", ignoreBakedVertexColor)
  RPM_OPT("rtx.pathMaxBounces", pathMaxBounces) RPM_OPT("rtx.resolutionScale", resolutionScale) RPM_OPT("rtx.vertexColorStrength", vertexColorStrength)
  RPM_OPT("rtx.fallbackLightMode", fallbackLightMode) RPM_OPT("rtx.fallbackLightAngle", fallbackLightAngle) RPM_OPT("rtx.fallbackLightDirection", fallbackLightDirection)
  RPM_OPT("rtx.fallbackLightRadiance", fallbackLightRadiance) RPM_OPT("rtx.skyBrightness", skyBrightness) RPM_OPT("rtx.emissiveIntensity", emissiveIntensity)
  RPM_OPT("rtx.tonemap.exposureBias", exposureBias) RPM_OPT("mobile.samplesPerPixel", samplesPerPixel) RPM_OPT("mobile.denoisePasses", denoisePasses)
  RPM_OPT("mobile.upscaler", upscaler)
  RPM_OPT("mobile.autoResolution", autoResolution) RPM_OPT("mobile.autoResolutionMs", autoResolutionMs)
  RPM_OPT("mobile.maxHistory", maxHistory) RPM_OPT("mobile.blasTrianglesPerFrame", blasTriangles) RPM_OPT("mobile.syncPresent", syncPresent)
  RPM_OPT("mobile.profiler", profiler) RPM_OPT("mobile.fullDetail", fullDetail) RPM_OPT("mobile.premultipliedAlpha", premultipliedAlpha)
  RPM_OPT("rtx.skyMode", skyMode) RPM_OPT("rtx.sceneScale", sceneScale) RPM_OPT("rtx.weather.preset", weather) RPM_OPT("rtx.weather.transitionSeconds", weatherSeconds)
  RPM_OPT("rtx.autoExposure.enabled", autoExposure) RPM_OPT("rtx.autoExposure.halo.target", meterTarget) RPM_OPT("rtx.autoExposure.halo.speed", meterSpeed)
  RPM_OPT("rtx.autoExposure.halo.centreWeight", meterMiddle) RPM_OPT("rtx.autoExposure.halo.minEv", meterMinEv) RPM_OPT("rtx.autoExposure.halo.maxEv", meterMaxEv)
  RPM_OPT("rtx.autoExposure.halo.skyWeightMax", meterSkyWeight) RPM_OPT("rtx.autoExposure.halo.skyLumLow", meterSkyLow) RPM_OPT("rtx.autoExposure.halo.skyLumHigh", meterSkyHigh)
  RPM_OPT("rtx.autoExposure.halo.minCoverage", meterCoverage) RPM_OPT("rtx.autoExposure.halo.compensationNightStops", nightStops)
  RPM_OPT("rtx.autoExposure.halo.compensationNightEv", nightEv) RPM_OPT("rtx.autoExposure.halo.compensationDayEv", dayEv)
  RPM_OPT("rtx.enableDirectLighting", directLight) RPM_OPT("rtx.enableSecondaryBounces", bounces) RPM_OPT("rtx.enableRussianRoulette", roulette) RPM_OPT("rtx.pathMinBounces", minBounces)
  RPM_OPT("rtx.russianRouletteMaxContinueProbability", rouletteMax) RPM_OPT("rtx.fireflyFilteringLuminanceThreshold", fireflies) RPM_OPT("rtx.useWhiteMaterialMode", whiteMaterial)
  RPM_OPT("rtx.bloom.enable", bloom) RPM_OPT("rtx.bloom.burnIntensity", bloomStrength) RPM_OPT("rtx.bloom.luminanceThreshold", bloomThreshold) RPM_OPT("rtx.bloom.steps", bloomSteps)
  RPM_OPT("rtx.postfx.enable", postFx) RPM_OPT("rtx.postfx.enableVignette", vignette) RPM_OPT("rtx.postfx.vignetteIntensity", vignetteStrength) RPM_OPT("rtx.postfx.vignetteRadius", vignetteRadius)
  RPM_OPT("rtx.postfx.vignetteSoftness", vignetteSoftness) RPM_OPT("rtx.postfx.enableChromaticAberration", aberration) RPM_OPT("rtx.postfx.chromaticAberrationAmount", aberrationAmount)
  RPM_OPT("rtx.postfx.chromaticCenterAttenuationAmount", aberrationMiddle) RPM_OPT("rtx.viewDistance.distanceMode", viewDistanceMode) RPM_OPT("rtx.viewDistance.distanceThreshold", viewDistance)
  RPM_OPT("rtx.enableReplacementAssets", replacements) RPM_OPT("rtx.enableReplacementMaterials", replaceMaterials) RPM_OPT("rtx.enableReplacementMeshes", replaceMeshes) RPM_OPT("rtx.enableReplacementLights", replaceLights) RPM_OPT("mobile.replacementTextureSize", replacementTextureSize)
  RPM_OPT("rtx.postfx.enableMotionBlur", motionBlur) RPM_OPT("rtx.postfx.exposureFraction", exposureFraction)
  RPM_OPT("rtx.hexTiling.cellSize", hexCell) RPM_OPT("rtx.particles.globalPreset.spawnRatePerSecond", particleRate) RPM_OPT("rtx.particles.globalPreset.maxParticleLife", particleLife) RPM_OPT("rtx.particles.globalPreset.maxSpawnSize", particleSize)
  RPM_OPT("rtx.particles.globalPreset.initialVelocityFromNormal", particleSpeed) RPM_OPT("rtx.particles.globalPreset.gravityForce", particleGravity)
  RPM_OPT("rtx.effectLightIntensity", effectLight) RPM_OPT("rtx.effectLightRadius", effectLightRadius) RPM_OPT("rtx.effectLightColor", effectLightColor)
  RPM_OPT("rtx.debugView.debugViewIdx", debugView) RPM_OPT("rtx.opaqueMaterial.albedoScale", albedoScale) RPM_OPT("rtx.opaqueMaterial.albedoBias", albedoBias)
  RPM_OPT("rtx.opaqueMaterial.roughnessScale", roughnessScale) RPM_OPT("rtx.opaqueMaterial.roughnessBias", roughnessBias) RPM_OPT("rtx.opaqueMaterial.metallicScale", metallicScale) RPM_OPT("rtx.opaqueMaterial.metallicBias", metallicBias)
  RPM_OPT("mobile.exposure", exposure) RPM_OPT("mobile.skyZenith", skyZenith) RPM_OPT("mobile.skyHorizon", skyHorizon)
#undef RPM_OPT
  return false;
}
std::string text(const std::string& v) { return v; }
std::string text(bool v) { return v ? "True" : "False"; }
std::string text(int v) { return std::to_string(v); }
std::string text(float v) { char b[32]; std::snprintf(b, sizeof(b), "%.6g", double(v)); return b; }
std::string text(const float (&v)[3]) { return text(v[0]) + ", " + text(v[1]) + ", " + text(v[2]); }

remixapi_ErrorCode setOption(const std::string& key, const char* v) {
  remixapi_ErrorCode result = OK;
  if (withOption(key, [&](auto& field) { if (!parse(v, field)) result = BAD_ARGS; })) { if (key == "mobile.profiler") profile::enable(g.opt.profiler); return result; }
  // NUMOS owns the list of the sky's own settings.
  if (const numos::SettingInfo* i = numos::findSetting(key); i && !numos::isDeprecated(*i)) return numos::setSetting(g.opt.sky, key, v) ? OK : BAD_ARGS;
  if (key == "mobile.cacheFolder") { NumosSky::setCacheFile(*v ? std::string(v) + "remix_sky.cache" : std::string()); Renderer::setCacheFile(*v ? std::string(v) + "remix_rays.cache" : std::string()); return OK; }
  if (key == "mobile.dataFolders") { g.dataFolders = v; g.modsAsked = false; return OK; }   // where rtx-remix is, "a;b". Captures go to the first one.
  if (key == "mobile.gameName") { g.game = v; return OK; }
  if (key == "mobile.reloadReplacements") { g.modsAsked = false; return OK; }
  if (key == "mobile.lightningStrike") { g.lightning = true; return OK; }
  if (isTextureSet(key)) {
    std::unordered_set<uint64_t> set; std::string s(v); size_t at = 0;
    while (at <= s.size()) {
      size_t comma = std::min(s.find(',', at), s.size()); std::string item = s.substr(at, comma - at); at = comma + 1;
      if (item.find_first_not_of(" \t") == std::string::npos) continue;
      uint64_t h; if (!parseHash(item.c_str(), h)) return BAD_ARGS;
      set.insert(h);
    }
    g.textureSets[key] = std::move(set);
    return OK;
  }
  return FAIL;
}
bool tagged(const char* set, uint64_t hash) { auto it = g.textureSets.find(set); return it != g.textureSets.end() && it->second.count(hash); }

// ---------------------------------------------------------------- lifecycle

void destroyAll() {
  g.mods.stop(); if (g.capturing.joinable()) g.capturing.join();
  for (auto& [n, list] : g.modMeshes) for (remixapi_MeshHandle m : list) { if (g.renderer) g.renderer->destroyMesh(m->gpu); delete m; }
  g.modMeshes.clear(); g.modMaterials.clear(); g.modTextures.clear(); g.modsAsked = false;
  for (auto& [h, m] : g.meshes) { if (g.renderer) g.renderer->destroyMesh(m->gpu); delete m; }
  for (auto& [h, t] : g.textures) { if (g.renderer) g.renderer->destroyTexture(t->gpu); delete t; }
  for (auto& [h, m] : g.materials) delete m;
  for (auto& [h, l] : g.lights) delete l;
  g.meshes.clear(); g.textures.clear(); g.materials.clear(); g.lights.clear(); g.live.clear(); g.drawn.clear(); g.culled.clear(); g.emitters.clear(); g.particleMesh = nullptr;
  g.haveCamera = g.havePrev = false;
}

remixapi_ErrorCode REMIXAPI_CALL Startup(const remixapi_StartupInfo* info) {
  if (!info || info->sType != REMIXAPI_STRUCT_TYPE_STARTUP_INFO) return BAD_ARGS;
  Lock l(g.lock);
  if (g.renderer) return REMIXAPI_ERROR_CODE_ALREADY_EXISTS;
  auto r = std::make_unique<Renderer>(); std::string error;
  if (!r->init(error)) { logf("Startup failed: %s", error.c_str()); return REMIXAPI_ERROR_CODE_HRESULT_NO_REQUIRED_GPU_FEATURES; }
  if (g.care) r->buildGently();
  g.renderer = std::move(r);
  return OK;
}
remixapi_ErrorCode REMIXAPI_CALL Shutdown() {
  Lock l(g.lock);
  if (!g.renderer) return OK;
  if (g.renderer->stuck()) {
    // Everything that cleans up would wait for the GPU, so it stays as it is until the game ends.
    destroyAll();
    g.renderer.release();
  } else {
    g.renderer->waitIdle();
    destroyAll();
    g.renderer->shutdown();
    g.renderer.reset();
  }
  g.stats = {}; g.autoScale = 1; g.measured = false; g.sinceResize = 0; g.slowness = 0;
  return OK;
}

// ---------------------------------------------------------------- textures and materials

constexpr uint32_t kOpacityParts = 32;
// Empty when the texture has no holes, or its format is not read. A part counts the texels beside it too, because rays see a mix of neighbors.
std::vector<std::array<uint8_t, 2>> opacityOf(const remixapi_TextureInfo& info, VkFormat format) {
  std::vector<std::array<uint8_t, 2>> out; const uint32_t w = info.width, h = info.height;
  if ((format != VK_FORMAT_R8G8B8A8_UNORM && format != VK_FORMAT_R8G8B8A8_SRGB && format != VK_FORMAT_B8G8R8A8_UNORM && format != VK_FORMAT_B8G8R8A8_SRGB) || info.dataSize < uint64_t(w) * h * 4) return out;
  const auto* texels = static_cast<const uint8_t*>(info.data); bool holes = false; for (uint64_t i = 0; i < uint64_t(w) * h && !holes; ++i) holes = texels[i * 4 + 3] < 250; if (!holes) return out;
  out.assign(kOpacityParts * kOpacityParts, { 255, 0 });
  for (uint32_t py = 0; py < kOpacityParts; ++py) for (uint32_t px = 0; px < kOpacityParts; ++px) {
    auto& part = out[py * kOpacityParts + px]; const int x0 = int(px * w / kOpacityParts) - 1, x1 = int(((px + 1) * w + kOpacityParts - 1) / kOpacityParts), y0 = int(py * h / kOpacityParts) - 1, y1 = int(((py + 1) * h + kOpacityParts - 1) / kOpacityParts);
    for (int y = y0; y <= y1; ++y) for (int x = x0; x <= x1; ++x) { const uint8_t a = texels[(uint64_t((y + int(h)) % int(h)) * w + uint64_t((x + int(w)) % int(w))) * 4 + 3]; part[0] = std::min(part[0], a); part[1] = std::max(part[1], a); }
  }
  return out;
}

remixapi_ErrorCode REMIXAPI_CALL CreateTexture(const remixapi_TextureInfo* info, remixapi_TextureHandle* out) {
  if (!info || !out || info->sType != REMIXAPI_STRUCT_TYPE_TEXTURE_INFO || !info->data || !info->hash || !info->width || !info->height || info->depth > 1) return BAD_ARGS;
  Lock l(g.lock);
  if (!g.renderer) return NOT_STARTED;
  noteIgnored(REMIXAPI_FUNCTION_CREATE_TEXTURE, info->pNext);
  auto* import = find<remixapi_TextureInfoHostImportEXT>(info->pNext, REMIXAPI_STRUCT_TYPE_TEXTURE_INFO_HOST_IMPORT_EXT);
  VkFormat format = VkFormat(info->format);
  switch (info->format) { case REMIXAPI_FORMAT_BC3_UNORM: format = VK_FORMAT_BC3_UNORM_BLOCK; break; case REMIXAPI_FORMAT_BC3_SRGB: format = VK_FORMAT_BC3_SRGB_BLOCK; break; case REMIXAPI_FORMAT_BC5_UNORM: format = VK_FORMAT_BC5_UNORM_BLOCK; break; default: break; }
  if (import && import->vkFormat) format = VkFormat(import->vkFormat);
  if (!g.renderer->formatSupported(format)) return BAD_ARGS;
  auto existing = g.textures.find(info->hash);
  bool replace = import && (import->flags & REMIXAPI_TEXTURE_HOST_IMPORT_FLAG_REPLACE);
  if (existing != g.textures.end() && !replace) { *out = existing->second; return OK; }
  Texture* t = g.renderer->createTexture(info->width, info->height, std::max(1u, info->mipLevels), format, info->data, size_t(info->dataSize));
  if (!t) return FAIL;
  t->linear = format == VK_FORMAT_R8G8B8A8_SRGB || format == VK_FORMAT_B8G8R8A8_SRGB || format == VK_FORMAT_R16G16B16A16_SFLOAT || format == VK_FORMAT_BC1_RGB_SRGB_BLOCK
           || format == VK_FORMAT_BC1_RGBA_SRGB_BLOCK || format == VK_FORMAT_BC2_SRGB_BLOCK || format == VK_FORMAT_BC3_SRGB_BLOCK || format == VK_FORMAT_BC7_SRGB_BLOCK
           || format == VK_FORMAT_ETC2_R8G8B8_SRGB_BLOCK || format == VK_FORMAT_ETC2_R8G8B8A1_SRGB_BLOCK || format == VK_FORMAT_ETC2_R8G8B8A8_SRGB_BLOCK
           || (format >= VK_FORMAT_ASTC_4x4_UNORM_BLOCK && format <= VK_FORMAT_ASTC_12x12_SRGB_BLOCK && ((format - VK_FORMAT_ASTC_4x4_UNORM_BLOCK) & 1));
  std::vector<std::array<uint8_t, 2>> opacity = opacityOf(*info, format);
  if (existing != g.textures.end()) { g.renderer->destroyTexture(existing->second->gpu); existing->second->gpu = t; existing->second->opacity = std::move(opacity); ++existing->second->version; *out = existing->second; return OK; }
  auto* h = new remixapi_TextureHandle_T{ info->hash, t, t->linear, std::move(opacity) };
  g.textures[info->hash] = h; g.live.insert(h); *out = h;
  return OK;
}
remixapi_ErrorCode REMIXAPI_CALL DestroyTexture(remixapi_TextureHandle h) {
  Lock l(g.lock);
  if (!g.renderer) return NOT_STARTED;
  if (!alive(h)) return BAD_ARGS;
  g.renderer->destroyTexture(h->gpu); g.textures.erase(h->hash); g.live.erase(h); delete h;
  return OK;
}

uint64_t pathHash(remixapi_Path p) { // API textures are named "0x<hash>"
  if (!p || p[0] != L'0' || (p[1] != L'x' && p[1] != L'X')) return 0;
  uint64_t v = 0;
  for (p += 2; *p; ++p) { int d = *p >= L'0' && *p <= L'9' ? *p - L'0' : *p >= L'a' && *p <= L'f' ? *p - L'a' + 10 : *p >= L'A' && *p <= L'F' ? *p - L'A' + 10 : -1; if (d < 0) return 0; v = v << 4 | uint64_t(d); }
  return v;
}

remixapi_ErrorCode REMIXAPI_CALL CreateMaterial(const remixapi_MaterialInfo* info, remixapi_MaterialHandle* out) {
  if (!info || !out || info->sType != REMIXAPI_STRUCT_TYPE_MATERIAL_INFO || !info->hash) return BAD_ARGS;
  Lock l(g.lock);
  if (!g.renderer) return NOT_STARTED;
  noteIgnored(REMIXAPI_FUNCTION_CREATE_MATERIAL, info->pNext);
  remixapi_MaterialHandle_T m;
  m.hash = info->hash; m.albedoTex = pathHash(info->albedoTexture); m.emissiveTex = pathHash(info->emissiveTexture);
  m.emissive[0] = info->emissiveColorConstant.x; m.emissive[1] = info->emissiveColorConstant.y; m.emissive[2] = info->emissiveColorConstant.z;
  m.emissiveIntensity = info->emissiveIntensity; m.filterMode = info->filterMode; m.wrapU = info->wrapModeU; m.wrapV = info->wrapModeV;
  if (auto* o = find<remixapi_MaterialInfoOpaqueEXT>(info->pNext, REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_OPAQUE_EXT)) {
    m.albedo[0] = o->albedoConstant.x; m.albedo[1] = o->albedoConstant.y; m.albedo[2] = o->albedoConstant.z; m.albedo[3] = o->opacityConstant;
    m.roughness = o->roughnessConstant; m.metallic = o->metallicConstant; m.roughnessTex = pathHash(o->roughnessTexture); m.metallicTex = pathHash(o->metallicTexture);
    m.useDrawCallAlpha = o->useDrawCallAlphaState; m.alphaTestType = o->alphaTestType; m.alphaRef = o->alphaReferenceValue; m.blendType = o->blendType_hasvalue ? o->blendType_value : -1;
  }
  if (auto* t = find<remixapi_MaterialInfoOpaqueAlbedoTintEXT>(info->pNext, REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_OPAQUE_ALBEDO_TINT_EXT)) { m.tint[0] = t->albedoTint.x; m.tint[1] = t->albedoTint.y; m.tint[2] = t->albedoTint.z; }
  if (auto* t = find<remixapi_MaterialInfoTextureTransformEXT>(info->pNext, REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_TEXTURE_TRANSFORM_EXT)) {
    if (t->textureScale_hasvalue) { m.uvScale[0] = t->textureScale_value.x; m.uvScale[1] = t->textureScale_value.y; }
    m.uvOffset[0] = t->textureOffset.x; m.uvOffset[1] = t->textureOffset.y; m.uvRotation = t->textureRotation; m.scrollRate = t->textureScrollRate; m.scrollAngle = t->textureScrollAngle;
  }
  auto& slot = g.materials[info->hash];
  if (slot) *slot = m; else { slot = new remixapi_MaterialHandle_T(m); g.live.insert(slot); }
  *out = slot;
  return OK;
}
remixapi_ErrorCode REMIXAPI_CALL DestroyMaterial(remixapi_MaterialHandle h) {
  Lock l(g.lock);
  if (!alive(h)) return BAD_ARGS;
  g.materials.erase(h->hash); g.live.erase(h); delete h;
  return OK;
}

// ---------------------------------------------------------------- meshes

// Ray tracing hardware can hang on numbers that are none, and on matrices that cannot be inverted. Games draw both, and nothing shows on the screen.
bool isUsable(const float* p) { for (int i = 0; i < 3; ++i) if (!(std::fabs(p[i]) < 1e15f)) return false; return true; }

// Gives an object that is squeezed flat a trace of thickness. Returns false when nothing but a line or a point is left of it.
bool makeInvertible(float (&m)[3][4]) {
  double axis[3][3], size[3], most = 0; for (int c = 0; c < 3; ++c) { size[c] = 0; for (int r = 0; r < 3; ++r) { axis[c][r] = double(m[r][c]); size[c] += axis[c][r] * axis[c][r]; } size[c] = std::sqrt(size[c]); most = std::max(most, size[c]); }
  if (!(most > 1e-15) || !(most < 1e15)) return false;
  auto cross = [](const double* a, const double* b, double* o) { o[0] = a[1] * b[2] - a[2] * b[1]; o[1] = a[2] * b[0] - a[0] * b[2]; o[2] = a[0] * b[1] - a[1] * b[0]; };
  double n[3][3], area[3]; int widest = 0; for (int c = 0; c < 3; ++c) { cross(axis[(c + 1) % 3], axis[(c + 2) % 3], n[c]); area[c] = std::sqrt(n[c][0] * n[c][0] + n[c][1] * n[c][1] + n[c][2] * n[c][2]); if (area[c] > area[widest]) widest = c; }
  if (!(area[widest] > 1e-8 * most * most)) return false;
  const double volume = std::fabs(n[widest][0] * axis[widest][0] + n[widest][1] * axis[widest][1] + n[widest][2] * axis[widest][2]);
  if (volume > 1e-5 * most * area[widest]) return true;
  for (int r = 0; r < 3; ++r) m[r][widest] += float(n[widest][r] / area[widest] * most * 1e-4);
  return true;
}

uint64_t meshName(const std::vector<Vertex>& vertices, const std::vector<uint32_t>& indices) {
  std::vector<float> p; p.reserve(vertices.size() * 3); for (const Vertex& v : vertices) p.insert(p.end(), v.pos, v.pos + 3);
  return XXH3_64bits_withSeed(p.data(), p.size() * 4, XXH3_64bits(indices.data(), indices.size() * 4));
}

// The lock is held.
remixapi_ErrorCode createMesh(const remixapi_MeshInfo* info, remixapi_MeshHandle* out) {
  auto it = g.meshes.find(info->hash);
  if (it != g.meshes.end()) { *out = it->second; return OK; }
  std::vector<Vertex> vertices; std::vector<uint32_t> indices; std::vector<SurfaceRange> ranges; std::vector<remixapi_MaterialHandle> materials;
  for (uint32_t s = 0; s < info->surfaces_count; ++s) {
    const auto& in = info->surfaces_values[s];
    uint64_t count = in.indices_values ? in.indices_count : in.vertices_count;
    if (!in.vertices_values || !in.vertices_count || in.vertices_count > 0xffffffffull || count < 3 || count % 3) return BAD_ARGS;
    ranges.push_back({ uint32_t(vertices.size()), uint32_t(in.vertices_count), uint32_t(indices.size()), uint32_t(count) });
    std::vector<bool> broken;
    for (uint64_t i = 0; i < in.vertices_count; ++i) {
      auto v = in.vertices_values[i]; if (!isUsable(v.position)) { if (broken.empty()) broken.resize(size_t(in.vertices_count)); broken[size_t(i)] = true; for (float& x : v.position) x = 0; }
      for (float& x : v.texcoord) if (!(std::fabs(x) < 1e15f)) x = 0;
      for (float& x : v.normal) if (!(std::fabs(x) < 1e15f)) x = 0;
      vertices.push_back({ { v.position[0], v.position[1], v.position[2] }, packNormal(v.normal), { v.texcoord[0], v.texcoord[1] }, v.color, 0 });
    }
    for (uint64_t i = 0; i < count; ++i) { uint32_t x = in.indices_values ? in.indices_values[i] : uint32_t(i); if (x >= in.vertices_count) return BAD_ARGS; indices.push_back(x); }
    if (!broken.empty()) {                                            // leave out the triangles with such a corner
      auto& range = ranges.back(); size_t to = range.firstIndex; for (size_t i = range.firstIndex; i + 2 < indices.size(); i += 3) if (!broken[indices[i]] && !broken[indices[i + 1]] && !broken[indices[i + 2]]) for (size_t k = 0; k < 3; ++k) indices[to++] = indices[i + k];
      if (to == range.firstIndex) { for (int k = 0; k < 3; ++k) indices[to++] = 0; }   // one that has no size
      indices.resize(to); range.indexCount = uint32_t(to - range.firstIndex);
    }
    materials.push_back(in.material);
  }
  Mesh* gpu = g.renderer->createMesh(vertices, indices, std::move(ranges));
  if (!gpu) return FAIL;
  auto* h = new remixapi_MeshHandle_T{ info->hash, gpu, std::move(materials), {}, {}, 0, meshName(vertices, indices) };
  std::vector<float> uv; uv.reserve(vertices.size() * 2); for (const Vertex& v : vertices) uv.insert(uv.end(), v.uv, v.uv + 2); h->posedName = XXH3_64bits_withSeed(uv.data(), uv.size() * 4, XXH3_64bits(indices.data(), indices.size() * 4));
  for (size_t k = 0, triangles = indices.size() / 3; k < std::min<size_t>(triangles, 16); ++k) {
    const size_t t = triangles * k / std::min<size_t>(triangles, 16) * 3; const float *a = vertices[indices[t]].pos, *b = vertices[indices[t + 1]].pos, *c = vertices[indices[t + 2]].pos; std::array<float, 6> spot; float e[3], f[3];
    for (int i = 0; i < 3; ++i) { spot[size_t(i)] = (a[i] + b[i] + c[i]) / 3; e[i] = b[i] - a[i]; f[i] = c[i] - a[i]; }
    float n[3] = { e[1] * f[2] - e[2] * f[1], e[2] * f[0] - e[0] * f[2], e[0] * f[1] - e[1] * f[0] }; normalize(n); for (int i = 0; i < 3; ++i) spot[size_t(3 + i)] = n[i]; h->spots.push_back(spot);
  }
  g.meshes[info->hash] = h; g.live.insert(h); *out = h;
  return OK;
}
remixapi_ErrorCode REMIXAPI_CALL CreateMesh(const remixapi_MeshInfo* info, remixapi_MeshHandle* out) {
  if (!info || !out || info->sType != REMIXAPI_STRUCT_TYPE_MESH_INFO || !info->hash || !info->surfaces_values || !info->surfaces_count) return BAD_ARGS;
  Lock l(g.lock);
  if (!g.renderer) return NOT_STARTED;
  noteIgnored(REMIXAPI_FUNCTION_CREATE_MESH, info->pNext);
  return createMesh(info, out);
}
// A character that the game's shader has posed. Its triangles move, so it is named without their places. A mod's mesh cannot follow the pose.
void markPosed(remixapi_MeshHandle h) { Lock l(g.lock); if (alive(h)) { h->posed = true; h->name = h->posedName; } }

remixapi_ErrorCode REMIXAPI_CALL DestroyMesh(remixapi_MeshHandle h) {
  Lock l(g.lock);
  if (!g.renderer) return NOT_STARTED;
  if (!alive(h)) return BAD_ARGS;
  g.drawn.erase(std::remove_if(g.drawn.begin(), g.drawn.end(), [&](const DrawnInstance& d) { return d.mesh == h; }), g.drawn.end());
  for (auto it = g.culled.begin(); it != g.culled.end();) if (it->second.instance.mesh == h) it = g.culled.erase(it); else ++it;
  for (auto& [key, part] : h->parts) for (Mesh* m : { part.solid, part.rest }) if (m) g.renderer->destroyMesh(m);
  g.renderer->destroyMesh(h->gpu); g.meshes.erase(h->hash); g.live.erase(h); delete h;
  return OK;
}

// ---------------------------------------------------------------- camera and instances

remixapi_ErrorCode REMIXAPI_CALL SetupCamera(const remixapi_CameraInfo* info) {
  if (!info || info->sType != REMIXAPI_STRUCT_TYPE_CAMERA_INFO) return BAD_ARGS;
  Lock l(g.lock);
  noteIgnored(REMIXAPI_FUNCTION_SETUP_CAMERA, info->pNext);
  if (info->type != REMIXAPI_CAMERA_TYPE_WORLD) return OK;
  if (auto* p = find<remixapi_CameraInfoParameterizedEXT>(info->pNext, REMIXAPI_STRUCT_TYPE_CAMERA_INFO_PARAMETERIZED_EXT)) {
    const remixapi_Float3D* axes[3] = { &p->right, &p->up, &p->forward };
    if (!(p->fovYInDegrees > 0 && p->fovYInDegrees < 180) || !(p->aspect > 0)) return BAD_ARGS;
    std::memset(g.view, 0, sizeof(g.view)); std::memset(g.proj, 0, sizeof(g.proj));
    for (int c = 0; c < 3; ++c) { const auto& a = *axes[c]; g.view[0][c] = a.x; g.view[1][c] = a.y; g.view[2][c] = a.z; g.view[3][c] = -(a.x * p->position.x + a.y * p->position.y + a.z * p->position.z); }
    g.view[3][3] = 1;
    float f = 1 / std::tan(p->fovYInDegrees * 0.00872664626f), zn = p->nearPlane, zf = p->farPlane;
    g.proj[0][0] = f / p->aspect; g.proj[1][1] = f; g.proj[2][2] = zf / (zf - zn); g.proj[2][3] = 1; g.proj[3][2] = -zn * zf / (zf - zn);
  } else {
    if (std::fabs(info->projection[2][3]) < 1e-6f || info->projection[0][0] == 0 || info->projection[1][1] == 0) return BAD_ARGS; // perspective only
    std::memcpy(g.view, info->view, sizeof(g.view)); std::memcpy(g.proj, info->projection, sizeof(g.proj));
  }
  if (auto* e = find<remixapi_CameraInfoFrameEventsEXT>(info->pNext, REMIXAPI_STRUCT_TYPE_CAMERA_INFO_FRAME_EVENTS_EXT))
    g.cameraCut |= (e->flags & (REMIXAPI_CAMERA_FRAME_EVENT_CAMERA_CUT | REMIXAPI_CAMERA_FRAME_EVENT_HISTORY_INVALID)) != 0;
  g.haveCamera = true;
  return OK;
}

remixapi_ErrorCode REMIXAPI_CALL DrawInstance(const remixapi_InstanceInfo* info) {
  if (!info || info->sType != REMIXAPI_STRUCT_TYPE_INSTANCE_INFO) return BAD_ARGS;
  Lock l(g.lock);
  if (!g.renderer) return NOT_STARTED;
  if (!alive(info->mesh)) return BAD_ARGS;
  noteIgnored(REMIXAPI_FUNCTION_DRAW_INSTANCE, info->pNext);
  for (auto& row : info->transform.matrix) for (float v : row) if (!std::isfinite(v)) return BAD_ARGS;
  DrawnInstance d{}; d.mesh = info->mesh; d.category = info->categoryFlags; d.doubleSided = info->doubleSided;
  std::memcpy(d.transform, info->transform.matrix, sizeof(d.transform)); if (!makeInvertible(d.transform)) return OK;
  if (auto* o = find<remixapi_InstanceInfoMaterialOverrideEXT>(info->pNext, REMIXAPI_STRUCT_TYPE_INSTANCE_INFO_MATERIAL_OVERRIDE_EXT)) d.overrideMaterial = alive(o->material) ? o->material : nullptr;
  if (auto* b = find<remixapi_InstanceInfoBlendEXT>(info->pNext, REMIXAPI_STRUCT_TYPE_INSTANCE_INFO_BLEND_EXT)) { d.hasBlend = true; d.blend = *b; }
  // The nth draw of a mesh continues the nth draw of the frame before, which gives motion vectors.
  auto* m = d.mesh;
  if (m->lastFrame != g.frame) { if (m->lastFrame + 1 == g.frame) m->lastTransforms.swap(m->transforms); else m->lastTransforms.clear(); m->transforms.clear(); m->lastFrame = g.frame; }
  size_t n = m->transforms.size();
  std::memcpy(d.previous, n < m->lastTransforms.size() ? static_cast<const void*>(m->lastTransforms[n].data()) : d.transform, sizeof(d.previous));
  m->transforms.emplace_back(); std::memcpy(m->transforms.back().data(), d.transform, sizeof(d.transform));
  g.drawn.push_back(d);
  return OK;
}

// ---------------------------------------------------------------- lights

template <typename T> void shaping(GpuLight& l, const T& e) {
  l.shapeDir[3] = -2; // no cone
  if (!e.shaping_hasvalue) return;
  l.shapeDir[0] = e.shaping_value.direction.x; l.shapeDir[1] = e.shaping_value.direction.y; l.shapeDir[2] = e.shaping_value.direction.z; normalize(l.shapeDir);
  l.shapeDir[3] = std::cos(std::min(e.shaping_value.coneAngleDegrees, 180.0f) * 0.0174532925f); l.dir[3] = std::max(e.shaping_value.coneSoftness, 0.0f);
}
remixapi_ErrorCode convertLight(const remixapi_LightInfo* info, GpuLight& l, bool& distant) {
  l = {}; distant = false;
  auto set = [](float* d, const remixapi_Float3D& s, float w) { d[0] = s.x; d[1] = s.y; d[2] = s.z; d[3] = w; };
  if (auto* s = find<remixapi_LightInfoSphereEXT>(info->pNext, REMIXAPI_STRUCT_TYPE_LIGHT_INFO_SPHERE_EXT)) {
    if (!(s->radius > 0)) return BAD_ARGS;
    set(l.posRadius, s->position, s->radius); set(l.radianceType, info->radiance, 0); shaping(l, *s);
  } else if (auto* r = find<remixapi_LightInfoRectEXT>(info->pNext, REMIXAPI_STRUCT_TYPE_LIGHT_INFO_RECT_EXT)) {
    set(l.posRadius, r->position, 0); set(l.radianceType, info->radiance, 1); set(l.dir, r->direction, 0); set(l.xAxis, r->xAxis, r->xSize * 0.5f); set(l.yAxis, r->yAxis, r->ySize * 0.5f); shaping(l, *r);
  } else if (auto* k = find<remixapi_LightInfoDiskEXT>(info->pNext, REMIXAPI_STRUCT_TYPE_LIGHT_INFO_DISK_EXT)) {
    set(l.posRadius, k->position, 0); set(l.radianceType, info->radiance, 2); set(l.dir, k->direction, 0); set(l.xAxis, k->xAxis, k->xRadius); set(l.yAxis, k->yAxis, k->yRadius); shaping(l, *k);
  } else if (auto* d = find<remixapi_LightInfoDistantEXT>(info->pNext, REMIXAPI_STRUCT_TYPE_LIGHT_INFO_DISTANT_EXT)) {
    distant = true; set(l.radianceType, info->radiance, 3); set(l.dir, d->direction, 0); normalize(l.dir);
    l.dir[3] = std::cos(std::clamp(d->angularDiameterDegrees, 0.0f, 180.0f) * 0.00872664626f);
  } else return BAD_ARGS; // cylinder, dome and USD lights are not available on mobile
  return OK;
}
remixapi_ErrorCode REMIXAPI_CALL CreateLight(const remixapi_LightInfo* info, remixapi_LightHandle* out) {
  if (!info || !out || info->sType != REMIXAPI_STRUCT_TYPE_LIGHT_INFO || !info->hash) return BAD_ARGS;
  Lock l(g.lock);
  if (!g.renderer) return NOT_STARTED;
  noteIgnored(REMIXAPI_FUNCTION_CREATE_LIGHT, info->pNext);
  GpuLight gl; bool distant;
  if (auto e = convertLight(info, gl, distant); e != OK) return e;
  auto& slot = g.lights[info->hash];
  if (!slot) { slot = new remixapi_LightHandle_T{ info->hash, {}, false }; g.live.insert(slot); }
  slot->light = gl; slot->distant = distant; *out = slot;
  return OK;
}
remixapi_ErrorCode REMIXAPI_CALL DestroyLight(remixapi_LightHandle h) {
  Lock l(g.lock);
  if (!alive(h)) return BAD_ARGS;
  g.lights.erase(h->hash); g.live.erase(h); delete h;
  return OK;
}
remixapi_ErrorCode REMIXAPI_CALL UpdateLightDefinition(remixapi_LightHandle h, const remixapi_LightInfo* info) {
  if (!info || info->sType != REMIXAPI_STRUCT_TYPE_LIGHT_INFO) return BAD_ARGS;
  Lock l(g.lock);
  if (!alive(h)) return BAD_ARGS;
  noteIgnored(REMIXAPI_FUNCTION_UPDATE_LIGHT_DEFINITION, info->pNext);
  GpuLight gl; bool distant;
  if (auto e = convertLight(info, gl, distant); e != OK) return e;
  h->light = gl; h->distant = distant;
  return OK;
}
remixapi_ErrorCode REMIXAPI_CALL DrawLightInstance(remixapi_LightHandle h) { Lock l(g.lock); return alive(h) ? OK : BAD_ARGS; } // lights are persistent
remixapi_ErrorCode REMIXAPI_CALL AutoInstancePersistentLights() { return OK; }

// ---------------------------------------------------------------- present

uint32_t slotOf(uint64_t hash, bool* linear = nullptr) {
  auto it = hash ? g.textures.find(hash) : g.textures.end();
  if (it == g.textures.end()) return kNoTexture;
  if (linear) *linear = it->second->gpu->linear;
  return it->second->gpu->slot;
}

// Accumulated light goes stale when lights change: a scene that lost its only light starts over, a flicker among many hardly counts.
float historyLength(int longest) {
  auto lum = [](const GpuLight& l) { return 0.2126f * l.radianceType[0] + 0.7152f * l.radianceType[1] + 0.0722f * l.radianceType[2]; };
  float change = 0; size_t gone = g.lastLights.size();
  for (auto& [hash, l] : g.lights) {
    auto it = g.lastLights.find(hash);
    if (it == g.lastLights.end()) { change += 1; continue; }
    --gone; const float a = lum(l->light), b = lum(it->second);
    change += std::fabs(a - b) / std::max({ a, b, 1e-6f });
    if (std::memcmp(l->light.posRadius, it->second.posRadius, 16) || std::memcmp(l->light.dir, it->second.dir, 16)) change += 0.1f;
  }
  change = (change + float(gone)) / float(std::max<size_t>({ g.lights.size(), g.lastLights.size(), 1 }));
  g.lastLights.clear(); for (auto& [hash, l] : g.lights) g.lastLights[hash] = l->light;
  g.history = std::min(g.history + 1, float(longest));
  if (change > 0) g.history = std::min(g.history, std::max(1.0f, 0.8f / change));
  return g.history;
}

// The exposure that brings the metered light to the target. It moves there at the same speed at any frame rate.
float adaptExposure(float seconds) {
  const Options& o = g.opt; const Meter& m = g.renderer->meter();
  if (!o.autoExposure) { g.metered = false; return o.exposure; }
  if (m.valid && m.coverage >= o.meterCoverage) {
    // The scene's EV100 with the Numos sky's calibration, where a meter value of 1 is about EV 16.
    const float ev = std::log2(std::max(m.mean, 1e-6f)) + 16, night = o.dayEv > o.nightEv ? std::clamp((o.dayEv - ev) / (o.dayEv - o.nightEv), 0.0f, 1.0f) : 0.0f;
    const float wanted = std::clamp(o.meterTarget / std::max(m.mean, 1e-6f) * std::exp2(o.nightStops * night), std::exp2(o.meterMinEv), std::exp2(o.meterMaxEv));
    g.adapted = g.metered ? g.adapted + (wanted - g.adapted) * (1 - std::exp(-std::min(seconds, 0.25f) * std::max(o.meterSpeed, 0.0f))) : wanted; g.metered = true;
  }
  return g.metered ? g.adapted : o.exposure;
}

// ---------------------------------------------------------------- Remix mods and captures

std::vector<std::string> dataFolders() { std::vector<std::string> out; size_t at = 0; const std::string& s = g.dataFolders; while (at < s.size()) { const size_t end = std::min(s.find(';', at), s.size()); if (end > at) out.push_back(s.substr(at, end - at)); at = end + 1; } return out; }

// Throws away what the last mods brought, and reads the mods again.
void loadMods() {
  ScopedCpuProfileZoneN("Load mods");
  g.modsAsked = true;
  for (auto& [n, list] : g.modMeshes) for (remixapi_MeshHandle m : list) { g.renderer->destroyMesh(m->gpu); delete m; }
  for (auto& [file, hash] : g.modTextures) if (auto t = g.textures.find(hash); t != g.textures.end()) { g.renderer->destroyTexture(t->second->gpu); g.live.erase(t->second); delete t->second; g.textures.erase(t); }
  g.modMeshes.clear(); g.modMaterials.clear(); g.modTextures.clear(); g.havePrev = false;
  std::vector<std::string> folders; for (const std::string& f : dataFolders()) folders.push_back(f + "/rtx-remix/mods");
  g.mods.load(folders, uint32_t(std::clamp(g.opt.replacementTextureSize, 16, 4096)));
}

// The texture of a mod's file, or 0 while it is not there yet.
uint64_t modTexture(const std::string& file, int& budget) {
  if (file.empty()) return 0;
  if (auto t = g.modTextures.find(file); t != g.modTextures.end()) return t->second;
  if (budget <= 0) return 0;
  bool failed; const auto picture = g.mods.picture(file, failed); if (failed) { logf("replacement texture missing or not readable: %s", file.c_str()); return g.modTextures[file] = 0; } if (!picture) return 0;
  --budget; Texture* t = g.renderer->createTexture(picture->width, picture->height, 1, VK_FORMAT_R8G8B8A8_UNORM, picture->rgba.data(), picture->rgba.size()); if (!t) return g.modTextures[file] = 0;
  const uint64_t hash = XXH3_64bits_withSeed(file.data(), file.size(), 0x6d6f64ull) | 1; auto* h = new remixapi_TextureHandle_T{ hash, t, false }; g.textures[hash] = h; g.live.insert(h); g.mods.forget(file); return g.modTextures[file] = hash;
}

// Lays a mod's material over the game's. Until its textures have been loaded, the game's stay.
void applyMod(remixapi_MaterialHandle_T& m, const usd::Material& mod, int& budget) {
  if (const uint64_t t = modTexture(mod.color, budget)) { m.albedoTex = t; } else if (mod.color.empty() && mod.hasColor) { m.albedoTex = 0; std::memcpy(m.albedo, mod.albedo, 16); std::fill(m.tint, m.tint + 3, 1.0f); }
  m.normalTex = modTexture(mod.normal, budget); m.roughnessTex = modTexture(mod.roughness, budget); m.metallicTex = modTexture(mod.metal, budget); m.roughness = mod.roughnessValue; m.metallic = mod.metalValue;
  if (mod.emits) { m.emissiveTex = modTexture(mod.glow, budget); std::memcpy(m.emissive, mod.glowColor, 12); m.emissiveIntensity = mod.glow.empty() || m.emissiveTex ? mod.glowStrength : 0; }
}

// Puts the mods' meshes in the place of the game's.
void replaceMeshes(const usd::Found& found, std::vector<GpuLight>& lights) {
  std::vector<DrawnInstance> out; out.reserve(g.drawn.size());
  while (g.modMaterials.size() < found.all.size()) { g.modMaterials.push_back(std::make_unique<remixapi_MaterialHandle_T>()); auto& m = *g.modMaterials.back(); m.mod = int(g.modMaterials.size()) - 1; m.hash = 0x6d6f640000000000ull | uint64_t(m.mod); }
  for (const DrawnInstance& d : g.drawn) {
    auto it = found.meshes.find(d.mesh->name); if (it == found.meshes.end() || d.mesh->posed) { out.push_back(d); continue; } const usd::Replacement& r = it->second;
    if (r.keepOriginal || !g.opt.replaceMeshes) out.push_back(d);
    if (g.opt.replaceMeshes && !r.meshes.empty()) {
      auto [made, fresh] = g.modMeshes.try_emplace(it->first);
      if (fresh) for (const usd::Mesh& m : r.meshes) {
        std::vector<Vertex> vertices; vertices.reserve(m.vertices.size()); for (const usd::Vertex& v : m.vertices) vertices.push_back({ { v.position[0], v.position[1], v.position[2] }, v.normal[0] || v.normal[1] || v.normal[2] ? packNormal(v.normal) : 0, { v.uv[0], v.uv[1] }, v.color, 0 });
        const uint32_t vertexCount = uint32_t(vertices.size()), indexCount = uint32_t(m.indices.size()); Mesh* gpu = g.renderer->createMesh(vertices, m.indices, { { 0, vertexCount, 0, indexCount } });
        if (gpu) { auto* h = new remixapi_MeshHandle_T{ 0, gpu, { nullptr }, {}, {}, 0, 0 }; h->hash = uint64_t(m.material + 1) | (m.doubleSided ? 1ull << 32 : 0); made->second.push_back(h); }
      }
      for (remixapi_MeshHandle h : made->second) { DrawnInstance n = d; n.mesh = h; const int material = int(h->hash & 0xffffffffu) - 1; n.doubleSided = h->hash >> 32; if (material >= 0) { n.overrideMaterial = g.modMaterials[size_t(material)].get(); n.hasBlend = false; } else if (!n.overrideMaterial) n.overrideMaterial = d.mesh->materials.empty() ? nullptr : d.mesh->materials[0]; out.push_back(n); }
    }
    if (g.opt.replaceLights) for (const usd::Light& l : r.lights) {
      if (lights.size() >= 256) break;
      const auto& t = d.transform; auto turn = [&](const float* v, float* to) { for (int k = 0; k < 3; ++k) to[k] = t[k][0] * v[0] + t[k][1] * v[1] + t[k][2] * v[2]; return std::sqrt(to[0] * to[0] + to[1] * to[1] + to[2] * to[2]); };
      GpuLight o{}; turn(l.position, o.posRadius); for (int k = 0; k < 3; ++k) o.posRadius[k] += t[k][3];
      const float sx = turn(l.xAxis, o.xAxis), sy = turn(l.yAxis, o.yAxis); turn(l.direction, o.dir); normalize(o.xAxis); normalize(o.yAxis); normalize(o.dir); std::memcpy(o.shapeDir, o.dir, 12); o.shapeDir[3] = l.coneCosine; o.dir[3] = l.coneSoftness;
      std::memcpy(o.radianceType, l.radiance, 12); o.radianceType[3] = l.shape == usd::Light::Sphere ? 0.0f : l.shape == usd::Light::Rect ? 1.0f : 2.0f;
      if (l.shape == usd::Light::Sphere) o.posRadius[3] = std::max(l.size[0] * sx, 1e-5f); else { const float half = l.shape == usd::Light::Rect ? 0.5f : 1.0f; o.xAxis[3] = l.size[0] * sx * half; o.yAxis[3] = l.size[1] * sy * half; }
      lights.push_back(o);
    }
  }
  g.drawn.swap(out);
}

void captureState(uint32_t state, const std::string& text) { std::lock_guard<std::mutex> l(g.captureLock); g.capture.state = state; std::snprintf(g.capture.text, sizeof(g.capture.text), "%s", text.c_str()); }

// Copies what the game drew this frame, and writes it on another thread.
void takeCapture() {
  ScopedCpuProfileZoneN("Export the scene");
  g.captureWanted = false; if (g.capturing.joinable()) g.capturing.join();
  const auto folders = dataFolders(); if (folders.empty()) { captureState(3, "No folder is set to save to."); return; }
  auto c = std::make_shared<usd::Capture>(); c->zUp = g.opt.zUp; c->metersPerUnit = std::strtod(std::to_string(0.01 / double(std::max(g.opt.sceneScale, 1e-6f))).c_str(), nullptr); c->game = g.game; invertAffine(&g.view[0][0], c->cameraToWorld);
  if (g.proj[2][3] > 0) for (int k = 8; k < 11; ++k) c->cameraToWorld[k] = -c->cameraToWorld[k]; // USD's cameras look along -Z
  c->fieldOfView = 2 * std::atan(std::fabs(1 / g.proj[1][1])); c->aspect = std::fabs(g.proj[1][1] / g.proj[0][0]); static const remixapi_MaterialHandle_T kPlain;
  for (const DrawnInstance& d : g.drawn) {
    if (!d.mesh->gpu->ready) continue;
    const remixapi_MaterialHandle_T* m = d.overrideMaterial ? d.overrideMaterial : !d.mesh->materials.empty() && alive(d.mesh->materials[0]) ? d.mesh->materials[0] : &kPlain; const uint64_t look = m->albedoTex ? m->albedoTex : m->hash;
    if (tagged("rtx.ignoreTextures", m->albedoTex) || tagged("rtx.uiTextures", m->albedoTex)) continue;
    if (auto [l, fresh] = c->looks.try_emplace(look); fresh) {
      std::memcpy(l->second.color, m->albedo, 16); for (int k = 0; k < 3; ++k) l->second.color[k] *= std::pow(std::max(m->tint[k], 0.0f), 2.2f); l->second.roughness = m->roughness; l->second.metal = m->metallic; l->second.smooth = m->filterMode != 0; l->second.repeatU = m->wrapU == 1; l->second.repeatV = m->wrapV == 1; l->second.holes = d.hasBlend && (d.blend.alphaTestEnabled || d.blend.alphaBlendEnabled);
      if (auto t = g.textures.find(m->albedoTex); t != g.textures.end()) { usd::Image i; if (g.renderer->readTexture(*t->second->gpu, i.width, i.height, i.rgba)) { c->textures[look] = std::move(i); l->second.texture = look; } }
    }
    auto [s, fresh] = c->meshes.try_emplace(d.mesh->name);
    if (fresh) {
      s->second.look = look; s->second.doubleSided = d.doubleSided; std::vector<Vertex> vertices; std::vector<uint32_t> indices; if (!g.renderer->readMesh(*d.mesh->gpu, vertices, indices)) { c->meshes.erase(s); continue; }
      for (const SurfaceRange& r : d.mesh->gpu->surfaces) {
        usd::Mesh part; for (uint32_t v = r.firstVertex; v < r.firstVertex + r.vertexCount; ++v) { const Vertex& x = vertices[v]; usd::Vertex o{}; std::memcpy(o.position, x.pos, 12); for (int k = 0; k < 3; ++k) o.normal[k] = float(int8_t(x.normal >> (8 * k))) / 127; o.uv[0] = x.uv[0]; o.uv[1] = x.uv[1]; o.color = x.color; part.vertices.push_back(o); }
        part.indices.assign(indices.begin() + r.firstIndex, indices.begin() + r.firstIndex + r.indexCount); s->second.parts.push_back(std::move(part));
      }
    }
    usd::Capture::Item i; i.mesh = d.mesh->name; i.look = look; std::memcpy(i.transform, d.transform, sizeof(i.transform)); i.sky = (d.category & REMIXAPI_INSTANCE_CATEGORY_BIT_SKY) || tagged("rtx.skyBoxTextures", m->albedoTex); c->items.push_back(i);
  }
  for (auto& [h, l] : g.lights) {
    const GpuLight& x = l->light; usd::Capture::Lamp o; o.distant = l->distant; std::memcpy(o.light.radiance, x.radianceType, 12); std::memcpy(o.light.position, x.posRadius, 12); std::memcpy(o.light.direction, x.dir, 12); std::memcpy(o.light.xAxis, x.xAxis, 12); std::memcpy(o.light.yAxis, x.yAxis, 12);
    o.light.shape = x.radianceType[3] == 1 ? usd::Light::Rect : x.radianceType[3] == 2 ? usd::Light::Disk : usd::Light::Sphere; o.light.size[0] = x.radianceType[3] == 0 ? x.posRadius[3] : x.radianceType[3] == 1 ? x.xAxis[3] * 2 : x.xAxis[3]; o.light.size[1] = x.radianceType[3] == 1 ? x.yAxis[3] * 2 : x.yAxis[3]; c->lights.push_back(o);
  }
  { std::lock_guard<std::mutex> l(g.captureLock); g.capture.state = 1; g.capture.meshes = uint32_t(c->meshes.size()); g.capture.materials = uint32_t(c->looks.size()); g.capture.textures = uint32_t(c->textures.size()); g.capture.instances = uint32_t(c->items.size()); std::snprintf(g.capture.folder, sizeof(g.capture.folder), "%s/rtx-remix/captures", folders[0].c_str()); }
  if (c->items.empty()) { captureState(3, "The game drew no 3D scene in this frame."); return; }
  const std::string to = folders[0] + "/rtx-remix/captures";
  g.capturing = std::thread([c, to] { std::string error; const std::string path = usd::writeCapture(to, *c, error); captureState(path.empty() ? 3 : 2, path.empty() ? error : path.substr(path.find_last_of('/') + 1)); logf("capture: %s", path.empty() ? error.c_str() : path.c_str()); });
}

float chosenResolution() {
  const float set = g.opt.resolutionScale;
  // Without a value of the player's: full detail makes up for a low one, and that needs ray tracing hardware.
  return std::clamp(set > 0 ? set : g.renderer && g.renderer->hardware() ? 0.35f : 0.5f, 0.1f, 1.0f);
}

// A share of a small picture, such as that of an old console, leaves too few rays for the light. So it is traced with at least this many lines,
// unless the load control finds that to be too slow.
float resolutionScale() {
  constexpr float kFewestLines = 240;
  const Options& o = g.opt;
  const float chosen = chosenResolution();
  const uint32_t lines = std::min(g.outWidth, g.outHeight);
  if (o.syncPresent || o.autoResolution <= 0 || (o.autoResolution == 1 && g.renderer && g.renderer->hardware()) || !lines) {
    return chosen;
  }
  return std::max(chosen, std::min(kFewestLines / float(lines), 1.0f));
}

// How long the GPU may trace a frame, in milliseconds. A GPU with ray tracing hardware has to do it in half of the time.
float longestTrace() { return std::max(g.opt.autoResolutionMs * (g.renderer->hardware() ? 0.5f : 1.0f), 1.0f); }

// Lowers the traced resolution until a frame takes no longer than asked for. A change of size starts the light over, so changes are rare.
float adaptResolution(float wanted) {
  const Options& o = g.opt; const float ms = g.renderer->gpuMs();
  wanted = std::max(wanted * std::pow(0.6f, float(g.care)), std::min(wanted, 0.1f));   // this GPU gave up before
  if (o.syncPresent || o.autoResolution <= 0 || (o.autoResolution == 1 && g.renderer->hardware())) { g.autoScale = 1; return wanted; }
  // Nobody knows yet how fast this GPU is, and a first frame that takes seconds could make its driver give up. So it starts small.
  constexpr float kStart = 0.2f;
  if (!g.measured) {
    g.autoScale = kStart;
    if (ms <= 0 || ++g.sinceResize < 4) return std::min(wanted, kStart);
    g.measured = true; g.sinceResize = 0; g.slowness = 0; g.autoScale = std::clamp(kStart * std::sqrt(0.8f * longestTrace() / ms), 0.05f, 1.0f);
    return std::min(g.autoScale, wanted);
  }
  float now = std::min(g.autoScale, wanted); if (ms <= 0) return now;
  g.slowness = g.sinceResize ? g.slowness + (ms - g.slowness) * 0.2f : ms;
  if (++g.sinceResize < 12) return now;
  const float target = longestTrace();
  if (g.slowness > target * 1.2f && g.detailStep) return now;         // the detail goes first
  if (g.slowness > target * 1.2f && now > 0.05f) now *= std::max(std::sqrt(target / g.slowness), 0.4f);
  else if (g.slowness < target * 0.5f && now < wanted && g.sinceResize > 120) now *= 1.25f;
  else return now;
  g.sinceResize = 0; g.autoScale = std::clamp(now, 0.05f, 1.0f); return std::min(g.autoScale, wanted);
}

// The size, as a share of the screen's, in which rays draw the surfaces once more. This costs more than all of the light when the screen
// is large, so it grows only while the GPU has time left, and shrinks before the light does. Where it is off, the wrapper sharpens the picture
// with the game's own. For a Vulkan game that is out of reach.
float detailSize(float scale) {
  const Options& o = g.opt; const bool hardware = g.renderer->hardware();
  if (!hardware && !g.detailWithoutPicture) return 0;
  if (o.syncPresent || o.autoResolution <= 0 || (o.autoResolution == 1 && hardware)) return 1;
  constexpr float kSizes[] = { 0, 0.5f, 0.7f, 1 }; const float target = longestTrace();
  if (g.care) g.detailMost = 0;                                        // this GPU gave up before
  else if (g.detailMost < 3 && g.frame > g.detailRetry) g.detailMost = 3;
  g.detailStep = std::min(g.detailStep, g.detailMost);
  if (g.detailStep && g.sinceResize > 12 && g.slowness > target) { g.detailMost = --g.detailStep; g.detailRetry = g.frame + 1800; g.sinceResize = 0; }
  else if (g.detailStep < g.detailMost && g.measured && g.sinceResize > 30 && scale >= resolutionScale() - 0.001f && g.slowness < target * 0.4f) { ++g.detailStep; g.sinceResize = 0; }
  return kSizes[g.detailStep];
}

// Divides a cutout for the texture that it shows. Returns null when that is not worth it, or not done yet.
const CutoutParts* partsOf(remixapi_MeshHandle_T& mesh, const remixapi_MaterialHandle_T& m, uint32_t ref, int& budget) {
  const auto t = g.textures.find(m.albedoTex); if (t == g.textures.end() || t->second->opacity.empty() || mesh.posed || mesh.materials.size() != 1 || mesh.gpu->triangles < 16 || mesh.gpu->triangles > 60000 || m.uvRotation != 0 || m.scrollRate != 0 || m.albedo[3] < 1) return nullptr;
  const float what[5] = { m.uvScale[0], m.uvScale[1], m.uvOffset[0], m.uvOffset[1], float(ref) }; const uint64_t key = XXH3_64bits_withSeed(what, sizeof(what), m.albedoTex + t->second->version * 0x9e3779b97f4a7c15ull);
  if (auto it = mesh.parts.find(key); it != mesh.parts.end()) return it->second.solid && it->second.solid->ready && (!it->second.rest || it->second.rest->ready) ? &it->second : nullptr;
  if (budget <= 0 || mesh.parts.size() >= 4) return nullptr;
  std::vector<Vertex> v; std::vector<uint32_t> order, solid, rest; if (!g.renderer->readMesh(*mesh.gpu, v, order)) return nullptr;
  budget -= int(order.size() / 3); const auto& opacity = t->second->opacity;
  for (size_t i = 0; i + 2 < order.size(); i += 3) {
    float lo[2] = { 1e30f, 1e30f }, hi[2] = { -1e30f, -1e30f }; bool faint = false;
    for (size_t k = 0; k < 3; ++k) { const Vertex& c = v[order[i + k]]; faint |= c.color >> 24 != 255; for (int a = 0; a < 2; ++a) { const float x = c.uv[a] * m.uvScale[a] + m.uvOffset[a]; lo[a] = std::min(lo[a], x); hi[a] = std::max(hi[a], x); } }
    uint8_t least = 255, most = 0; bool inside = !faint; int from[2], to[2];
    for (int a = 0; a < 2 && inside; ++a) { inside = std::fabs(lo[a]) < 1e5f && std::fabs(hi[a]) < 1e5f; if (!inside) break; from[a] = int(std::floor(lo[a] * kOpacityParts)); to[a] = std::min(int(std::floor(hi[a] * kOpacityParts)), from[a] + int(kOpacityParts) - 1); inside = (a ? m.wrapV : m.wrapU) == 1 || (lo[a] >= 0 && hi[a] <= 1); }
    if (inside) for (int y = from[1]; y <= to[1]; ++y) for (int x = from[0]; x <= to[0]; ++x) { const int n = int(kOpacityParts); const auto& part = opacity[size_t(((y % n + n) % n) * n + (x % n + n) % n)]; least = std::min(least, part[0]); most = std::max(most, part[1]); }
    if (inside && most < ref) continue;
    auto& to_ = inside && least > ref ? solid : rest; to_.insert(to_.end(), &order[i], &order[i] + 3);
  }
  CutoutParts& out = mesh.parts[key]; if (solid.size() * 4 < order.size()) return nullptr;   // most of it needs the look anyway
  auto make = [&](std::vector<uint32_t>& part) -> Mesh* { if (part.empty()) return nullptr; std::vector<uint32_t> place(v.size(), ~0u); std::vector<Vertex> own; for (uint32_t& i : part) { if (place[i] == ~0u) { place[i] = uint32_t(own.size()); own.push_back(v[i]); } i = place[i]; } return g.renderer->createMesh(own, part, { { 0, uint32_t(own.size()), 0, uint32_t(part.size()) } }); };
  out.solid = make(solid); out.rest = make(rest); return nullptr;
}

const remixapi_MaterialHandle_T* firstMaterial(const DrawnInstance& d) { return d.overrideMaterial ? d.overrideMaterial : !d.mesh->materials.empty() && alive(d.mesh->materials[0]) ? d.mesh->materials[0] : nullptr; }

// Whether the camera sees some of the box around an object. The box is taken a little smaller, because games are not exact either.
bool isInView(const DrawnInstance& d, const float* viewProj) {
  const Box& b = d.mesh->gpu->bounds; int beyond[5] = {};
  for (int corner = 0; corner < 8; ++corner) {
    float p[3], w[3], c[4]; for (int k = 0; k < 3; ++k) { const float middle = (b.lo[k] + b.hi[k]) / 2, half = (b.hi[k] - b.lo[k]) * 0.4f; p[k] = middle + (corner >> k & 1 ? half : -half); }
    for (int r = 0; r < 3; ++r) w[r] = d.transform[r][0] * p[0] + d.transform[r][1] * p[1] + d.transform[r][2] * p[2] + d.transform[r][3];
    for (int k = 0; k < 4; ++k) c[k] = w[0] * viewProj[k] + w[1] * viewProj[4 + k] + w[2] * viewProj[8 + k] + viewProj[12 + k];
    beyond[0] += c[0] > c[3]; beyond[1] += c[0] < -c[3]; beyond[2] += c[1] > c[3]; beyond[3] += c[1] < -c[3]; beyond[4] += c[3] <= 0;
  }
  return std::none_of(std::begin(beyond), std::end(beyond), [](int n) { return n == 8; });
}

// Objects with a marked texture stay when the game leaves them out because they are not in view. They still cast shadows and show in mirrors.
// One that is in view and not drawn is really gone.
void keepCulled(const float* viewProj) {
  const auto it = g.textureSets.find("rtx.antiCulling.antiCullingTextures"); if (it == g.textureSets.end() || it->second.empty()) { g.culled.clear(); return; }
  if (g.cameraCut) g.culled.clear();
  for (const DrawnInstance& d : g.drawn) {
    const auto* m = firstMaterial(d); if (!m || !it->second.count(m->albedoTex) || d.mesh->posed) continue;
    int32_t place[12]; for (int i = 0; i < 12; ++i) place[i] = int32_t(std::lround(std::clamp(double(d.transform[i / 4][i % 4]) * 64, -2e9, 2e9)));
    const uint64_t name = XXH3_64bits_withSeed(place, sizeof(place), d.mesh->hash); if (g.culled.size() < 10000 || g.culled.count(name)) g.culled[name] = { d, g.frame };
  }
  for (auto kept = g.culled.begin(); kept != g.culled.end();) {
    DrawnInstance& d = kept->second.instance; if (kept->second.seen == g.frame) { ++kept; continue; }
    if (g.frame - kept->second.seen > 3600 || (d.overrideMaterial && !alive(d.overrideMaterial)) || isInView(d, viewProj)) { kept = g.culled.erase(kept); continue; }
    std::memcpy(d.previous, d.transform, sizeof(d.previous)); g.drawn.push_back(d); ++kept;
  }
}

// Particles that rise from the objects with a marked texture. They start at their full size and shrink to nothing, as in Remix's own preset.
void emitParticles(const float* camToWorld, float seconds) {
  const auto it = g.textureSets.find("rtx.particleEmitterTextures"); if (it == g.textureSets.end() || it->second.empty()) { g.emitters.clear(); return; }
  constexpr size_t kMost = 400; const Options& o = g.opt; const float unit = o.sceneScale, life = std::clamp(o.particleLife, 0.05f, 30.0f); seconds = std::min(seconds, 0.1f);
  auto random = [] { g.random = g.random * 1664525u + 1013904223u; return float(g.random >> 8) / 16777216.0f; };
  if (!alive(g.particleMesh)) {
    remixapi_HardcodedVertex v[4]{}; static const uint32_t quad[6] = { 0, 1, 2, 0, 2, 3 }; for (int i = 0; i < 4; ++i) { const float x = i == 1 || i == 2 ? 1.0f : 0.0f, y = i >= 2 ? 1.0f : 0.0f; v[i].position[0] = x - 0.5f; v[i].position[1] = y - 0.5f; v[i].texcoord[0] = x; v[i].texcoord[1] = 1 - y; v[i].color = 0xffffffff; }
    remixapi_MeshInfoSurfaceTriangles part{}; part.vertices_values = v; part.vertices_count = 4; part.indices_values = quad; part.indices_count = 6; remixapi_MeshInfo info{}; info.sType = REMIXAPI_STRUCT_TYPE_MESH_INFO; info.hash = 0x7061727469636c65ull; info.surfaces_values = &part; info.surfaces_count = 1;
    if (createMesh(&info, &g.particleMesh) != OK) { g.particleMesh = nullptr; return; }
  }
  std::unordered_map<const remixapi_MaterialHandle_T*, std::vector<const DrawnInstance*>> from;
  for (const DrawnInstance& d : g.drawn) if (const auto* m = firstMaterial(d); m && it->second.count(m->albedoTex) && !d.mesh->spots.empty()) from[m].push_back(&d);
  std::vector<DrawnInstance> all; const float down = -o.particleGravity * unit;
  for (auto e = g.emitters.begin(); e != g.emitters.end();) if (!alive(e->first)) e = g.emitters.erase(e); else ++e;
  for (auto& [m, objects] : from) {
    auto& e = g.emitters[m]; e.owed = std::min(e.owed + std::max(o.particleRate, 0.0f) * seconds, float(kMost));
    for (; e.owed >= 1 && e.particles.size() < kMost; e.owed -= 1) {
      const DrawnInstance& d = *objects[size_t(random() * float(objects.size())) % objects.size()]; const auto& s = d.mesh->spots[size_t(random() * float(d.mesh->spots.size())) % d.mesh->spots.size()];
      State::Particle p{}; float n[3]; for (int r = 0; r < 3; ++r) { p.place[r] = d.transform[r][0] * s[0] + d.transform[r][1] * s[1] + d.transform[r][2] * s[2] + d.transform[r][3]; n[r] = d.transform[r][0] * s[3] + d.transform[r][1] * s[4] + d.transform[r][2] * s[5]; }
      normalize(n); for (int r = 0; r < 3; ++r) p.speed[r] = n[r] * o.particleSpeed * unit; p.life = life; e.particles.push_back(p);
    }
  }
  for (auto& [m, e] : g.emitters) {
    for (auto& p : e.particles) { p.age += seconds; p.speed[o.zUp ? 2 : 1] += down * seconds; for (int k = 0; k < 3; ++k) p.place[k] += p.speed[k] * seconds; }
    e.particles.erase(std::remove_if(e.particles.begin(), e.particles.end(), [](const auto& p) { return p.age >= p.life; }), e.particles.end());
    for (const auto& p : e.particles) {
      DrawnInstance d{}; d.mesh = g.particleMesh; d.category = REMIXAPI_INSTANCE_CATEGORY_BIT_PARTICLE; d.doubleSided = true; d.overrideMaterial = const_cast<remixapi_MaterialHandle>(m); const float size = std::max(o.particleSize * unit * (1 - p.age / p.life), 1e-6f);
      for (int r = 0; r < 3; ++r) { for (int k = 0; k < 3; ++k) d.transform[r][k] = camToWorld[k * 4 + r] * size; d.transform[r][3] = p.place[r]; }
      std::memcpy(d.previous, d.transform, sizeof(d.previous)); all.push_back(d);
    }
  }
  g.drawn.insert(g.drawn.end(), all.begin(), all.end());
}

remixapi_ErrorCode renderFrame() {
  ScopedCpuProfileZoneN("Trace the frame");
  const Options& o = g.opt;
  if (!g.renderer->ready(o.syncPresent)) return OK;   // nothing to show until the shaders are built
  g.renderer->waitIdle();
  g.renderer->buildMeshes(uint32_t(std::max(o.blasTriangles, 1)));
  if (!g.haveCamera || !o.enableRaytracing) return OK;

  const auto now = std::chrono::steady_clock::now(); const float elapsed = g.lastFrame.time_since_epoch().count() ? std::chrono::duration<float>(now - g.lastFrame).count() : 0.0f; g.lastFrame = now;
  if (g.captureWanted) takeCapture();
  if (o.replacements && !g.modsAsked && !g.dataFolders.empty()) loadMods();
  const auto found = o.replacements ? g.mods.found() : nullptr; std::vector<GpuLight> modLights; int textureBudget = 4;
  if (found && (o.replaceMeshes || o.replaceLights) && !found->meshes.empty()) replaceMeshes(*found, modLights);
  FrameInput in{}; GpuFrame& f = in.frame;
  const float scale = adaptResolution(resolutionScale()); g.stats.tracedWidth = uint32_t(std::lround(g.outWidth * scale)); g.stats.tracedHeight = uint32_t(std::lround(g.outHeight * scale));
  in.width = std::max(16u, uint32_t(std::lround(g.outWidth * scale))); in.height = std::max(16u, uint32_t(std::lround(g.outHeight * scale)));
  // The game's surfaces in the size of the screen. A picture larger than 1080 lines gains little from more rays, and has to be copied.
  const float largest = std::min(1.0f, 1080.0f / float(std::max(std::min(g.outWidth, g.outHeight), 1u)));
  f.jitter[2] = 1;
  if (o.upscaler == 2 && !o.debugView && g.renderer->upscalerReady(o.syncPresent)) {
    in.upscale = true;
    in.detailWidth = std::max(uint32_t(std::lround(g.outWidth * largest)), in.width);
    in.detailHeight = std::max(uint32_t(std::lround(g.outHeight * largest)), in.height);
    // Halton's sequence, longer the more pixels of the screen one traced pixel has to fill.
    const float larger = float(in.detailWidth) / float(in.width);
    const uint32_t steps = std::clamp(uint32_t(std::lround(8 * larger * larger)), 8u, 64u);
    const uint32_t step = g.jitterStep++ % steps + 1;
    for (uint32_t k = 0; k < 2; ++k) {
      float part = 1, sum = 0;
      for (uint32_t i = step, base = k + 2; i; i /= base) {
        part /= float(base);
        sum += part * float(i % base);
      }
      f.jitter[k] = sum - 0.5f;
    }
    f.jitter[2] = 1 / larger;
    f.jitter[3] = 0.05f;
  } else if (const float share = o.upscaler == 0 && o.fullDetail && scale < 0.99f && !o.debugView ? detailSize(scale) : 0.0f; share > 0) {
    const float most = share * std::min(1.0f, 1080.0f / float(std::max(std::min(g.outWidth, g.outHeight), 1u))); const uint32_t w = uint32_t(std::lround(g.outWidth * most)), h = uint32_t(std::lround(g.outHeight * most));
    if (w > in.width && h > in.height) { in.detailWidth = w; in.detailHeight = h; }
  }
  in.denoisePasses = uint32_t(std::clamp(o.denoisePasses, 0, 5)); in.sync = o.syncPresent;
  if (!invertAffine(&g.view[0][0], f.camToWorld)) return BAD_ARGS;
  float viewProj[16]; mul(&g.view[0][0], &g.proj[0][0], viewProj);
  std::memcpy(f.prevViewProj, g.havePrev ? g.prevViewProj : viewProj, sizeof(viewProj));
  in.still = g.havePrev && !std::memcmp(g.prevViewProj, viewProj, sizeof(viewProj));
  std::memcpy(g.prevViewProj, viewProj, sizeof(viewProj));
  f.projXY[0] = g.proj[0][0]; f.projXY[1] = g.proj[1][1]; f.projXY[2] = g.proj[2][0]; f.projXY[3] = g.proj[2][1];
  f.camera[0] = g.proj[2][3] > 0 ? 1.0f : -1.0f; f.camera[1] = std::fabs(1.0f / g.proj[1][1]) / float(in.height);
  if (std::fabs(std::fabs(g.proj[2][3]) - 1) > 1e-4f) for (float& p : f.projXY) p /= std::fabs(g.proj[2][3]);
  for (int i = 0; i < 3; ++i) { f.skyZenith[i] = o.skyZenith[i] * o.skyBrightness; f.skyHorizon[i] = o.skyHorizon[i] * o.skyBrightness; }
  in.exposure = adaptExposure(elapsed) * std::exp2(o.exposureBias); f.params[1] = o.skyBrightness; f.params[2] = historyLength(std::clamp(o.maxHistory, 1, 255)); f.params[3] = o.emissiveIntensity;
  f.size[2] = uint32_t(std::clamp(o.pathMaxBounces, 0, 15)); f.size[3] = uint32_t(std::clamp(o.samplesPerPixel, 1, 64));
  f.worldUp[o.zUp ? 2 : 1] = 1;
  f.meter[0] = std::clamp(o.meterMiddle, 0.0f, 1.0f); f.meter[1] = o.meterSkyLow; f.meter[2] = o.meterSkyHigh; f.meter[3] = std::max(o.meterSkyWeight, 0.0f);
  auto four = [](float (&to)[4], float a, float b, float c, float d) { to[0] = a; to[1] = b; to[2] = c; to[3] = d; };
  four(f.lens, o.postFx && o.aberration ? std::max(o.aberrationAmount, 0.0f) : 0.0f, o.aberrationMiddle, o.postFx && o.vignette ? std::max(o.vignetteStrength, 0.0f) : 0.0f, o.vignetteRadius);
  four(f.glow, o.vignetteSoftness, o.bloom ? std::max(o.bloomStrength, 0.0f) : 0.0f, o.bloomThreshold, std::max(o.fireflies, 0.0f));
  f.detail[3] = o.postFx && o.motionBlur ? uint32_t(std::clamp(o.exposureFraction, 0.0f, 1.0f) * 1e6f) : 0;
  four(f.surface, o.roughnessScale, o.roughnessBias, o.metallicScale, o.metallicBias); four(f.surface2, o.albedoScale, o.albedoBias, o.viewDistanceMode ? std::max(o.viewDistance, 1e-3f) : 0.0f, std::clamp(o.rouletteMax, 0.0f, 1.0f));
  f.modes[0] = (o.directLight ? kModeDirect : 0u) | (o.bounces ? kModeIndirect : 0u) | (o.roulette ? kModeRoulette : 0u) | (o.whiteMaterial ? kModeWhite : 0u);
  f.modes[1] = uint32_t(std::max(o.debugView, 0)); f.modes[2] = uint32_t(std::clamp(o.minBounces, 0, 15)); f.modes[3] = in.height / 4 * uint32_t(1u << std::clamp(o.bloomSteps, 1, 8)) / 64 / 4 + 2;
  in.numos = o.skyMode == 1 && g.care < 2; in.care = g.care;
  if (in.numos) {
    SkyInput& s = in.sky; s.rightHanded = f.camera[0] < 0; s.zUp = o.zUp; s.unitsPerMeter = 100 * std::max(o.sceneScale, 1e-6f); s.deltaSeconds = std::min(elapsed, 0.25f);
    s.outputWidth = g.outWidth; s.outputHeight = g.outHeight; s.settings = o.sky; s.weather = o.weather; s.weatherSeconds = o.weatherSeconds; s.lightningStrike = std::exchange(g.lightning, false);
    std::memcpy(s.view, g.view, sizeof(s.view));
    // The game's own near and far plane say nothing about the sky.
    const float zn = 0.1f * s.unitsPerMeter, zf = 1e5f * s.unitsPerMeter, side = f.camera[0]; std::memset(s.projection, 0, sizeof(s.projection));
    s.projection[0] = f.projXY[0]; s.projection[5] = f.projXY[1]; s.projection[8] = f.projXY[2]; s.projection[9] = f.projXY[3]; s.projection[10] = side * zf / (zf - zn); s.projection[11] = side; s.projection[14] = -zn * zf / (zf - zn);
    for (auto& [h, l] : g.lights) if (!l->distant && l->light.radianceType[3] < 0.5f) {
      const GpuLight& a = l->light; numos::LocalLight b; b.position = { a.posRadius[0], a.posRadius[1], a.posRadius[2] }; b.radiance = { a.radianceType[0], a.radianceType[1], a.radianceType[2] }; b.radius = a.posRadius[3];
      if (a.shapeDir[3] > -1) { b.shaped = true; b.shapingDirection = { a.shapeDir[0], a.shapeDir[1], a.shapeDir[2] }; b.cosConeAngle = a.shapeDir[3]; b.coneSoftness = a.dir[3]; }
      s.lights.push_back(b);
    }
  }
  keepCulled(viewProj); emitParticles(f.camToWorld, elapsed);
  if (!g.havePrev || g.cameraCut) f.counts[3] |= kFlagReset;
  g.havePrev = true; g.cameraCut = false;

  const auto& unwanted = g.textureSets["rtx.ignoreLights"];
  for (auto& [h, l] : g.lights) if (!l->distant && !unwanted.count(h)) in.lights.push_back(l->light);
  // A light of the game with a falloff shines from its place. At the distance where the game halves it, it is as bright as the same light from far away.
  for (const State::GameLight& a : g.gameLights) if (a.place[3] != 0) {
    GpuLight l{}; l.shapeDir[3] = -2; std::memcpy(l.posRadius, a.place, 12); const float c0 = std::max(a.falloff[0], 0.0f), c1 = std::max(a.falloff[1], 0.0f), c2 = std::max(a.falloff[2], 0.0f), room = std::max(2 - c0, 0.1f);
    float d = 0; for (int k = 0; k < 3; ++k) d += (a.place[k] - f.camToWorld[12 + k]) * (a.place[k] - f.camToWorld[12 + k]); d = std::sqrt(d);
    const float reach = c2 > 1e-12f ? (-c1 + std::sqrt(c1 * c1 + 4 * c2 * room)) / (2 * c2) : c1 > 1e-12f ? room / c1 : std::max(d, 1e-3f), size = std::max(reach * 0.02f, 1e-5f); l.posRadius[3] = size;
    for (int k = 0; k < 3; ++k) l.radianceType[k] = std::max(a.color[k], 0.0f) * o.fallbackLightRadiance[k] * 0.5f * (reach / size) * (reach / size);
    in.lights.push_back(l);
  }
  size_t added = modLights.size(); in.lights.insert(in.lights.end(), modLights.begin(), modLights.end());
  if (const auto& marked = g.textureSets["rtx.lightConverter"]; !marked.empty() && o.effectLight > 0) { // the desktop's "Add Light to Textures": a small ball of light in the middle of the object
    for (const DrawnInstance& d : g.drawn) {
      const remixapi_MaterialHandle_T* m = d.overrideMaterial ? d.overrideMaterial : !d.mesh->materials.empty() && alive(d.mesh->materials[0]) ? d.mesh->materials[0] : nullptr;
      if (!m || !marked.count(m->albedoTex) || added >= 64) continue;
      GpuLight l{}; l.shapeDir[3] = -2; const Box& b = d.mesh->gpu->bounds; const float middle[3] = { (b.lo[0] + b.hi[0]) / 2, (b.lo[1] + b.hi[1]) / 2, (b.lo[2] + b.hi[2]) / 2 };
      for (int k = 0; k < 3; ++k) { l.posRadius[k] = d.transform[k][0] * middle[0] + d.transform[k][1] * middle[1] + d.transform[k][2] * middle[2] + d.transform[k][3]; l.radianceType[k] = o.effectLightColor[k] * o.effectLight * 200; }
      l.posRadius[3] = std::max(o.effectLightRadius * o.sceneScale, 1e-4f); in.lights.push_back(l); ++added;
    }
  }
  f.counts[0] = uint32_t(in.lights.size());
  for (auto& [h, l] : g.lights) if (l->distant && !unwanted.count(h)) in.lights.push_back(l->light);
  for (const State::GameLight& a : g.gameLights) if (a.place[3] == 0) {
    GpuLight l{}; for (int k = 0; k < 3; ++k) { l.dir[k] = -a.place[k]; l.radianceType[k] = std::max(a.color[k], 0.0f) * o.fallbackLightRadiance[k]; } normalize(l.dir); l.dir[3] = std::cos(o.fallbackLightAngle * 0.00872664626f); l.radianceType[3] = 3; in.lights.push_back(l);
  }
  if (o.fallbackLightMode == 2 || (o.fallbackLightMode == 1 && in.lights.size() == added)) {
    GpuLight l{}; std::memcpy(l.dir, o.fallbackLightDirection, 12); normalize(l.dir); l.dir[3] = std::cos(o.fallbackLightAngle * 0.00872664626f);
    std::memcpy(l.radianceType, o.fallbackLightRadiance, 12); l.radianceType[3] = 3; if (o.fallbackLightMode == 1) in.fallbackLight = int(in.lights.size()); in.lights.push_back(l);
  }
  f.counts[1] = uint32_t(in.lights.size()) - f.counts[0];

  static const remixapi_MaterialHandle_T kDefault;
  static const auto epoch = std::chrono::steady_clock::now();
  const float seconds = std::chrono::duration<float>(std::chrono::steady_clock::now() - epoch).count();
  std::map<std::tuple<const void*, uint32_t, uint32_t, bool>, uint32_t> materialIds;
  const uint64_t flashing = g.pick.stage == 3 && std::chrono::steady_clock::now() - g.pick.since < std::chrono::milliseconds(600) ? g.pick.name : 0;
  if (g.pick.stage == 1) {
    g.pick.names.clear();
  }
  const uint32_t skip = REMIXAPI_INSTANCE_CATEGORY_BIT_IGNORE | REMIXAPI_INSTANCE_CATEGORY_BIT_HIDDEN;
  int cutoutBudget = 20000;                                            // triangles that may be divided in one frame
  uint32_t paint = 0;                                                  // layers of a terrain, in the order that the game drew them
  for (const DrawnInstance& d : g.drawn) {
    if ((d.category & skip) || !d.mesh->gpu->ready) continue;
    const uint32_t first = uint32_t(in.surfaces.size()); bool opaque = true, additive = false, sky = d.category & REMIXAPI_INSTANCE_CATEGORY_BIT_SKY, drop = false; const CutoutParts* parts = nullptr; bool hair = d.category & REMIXAPI_INSTANCE_CATEGORY_BIT_HAIR_CARDS, terrain = false;
    // Particles, beams and decals cast no shadow. The player's own model shows in reflections and shadows, and not to the eye.
    bool eyeOnly = d.category & (REMIXAPI_INSTANCE_CATEGORY_BIT_PARTICLE | REMIXAPI_INSTANCE_CATEGORY_BIT_BEAM), player = d.category & (REMIXAPI_INSTANCE_CATEGORY_BIT_THIRD_PERSON_PLAYER_MODEL | REMIXAPI_INSTANCE_CATEGORY_BIT_THIRD_PERSON_PLAYER_BODY);
    bool decal = d.category & (REMIXAPI_INSTANCE_CATEGORY_BIT_DECAL_STATIC | REMIXAPI_INSTANCE_CATEGORY_BIT_DECAL_DYNAMIC | REMIXAPI_INSTANCE_CATEGORY_BIT_DECAL_SINGLE_OFFSET);
    for (size_t s = 0; s < d.mesh->materials.size() && !drop; ++s) {
      const remixapi_MaterialHandle_T* m = d.overrideMaterial ? d.overrideMaterial : alive(d.mesh->materials[s]) ? d.mesh->materials[s] : &kDefault;
      // A mesh with several surfaces keeps the others.
      const bool hidden = tagged("rtx.ignoreTextures", m->albedoTex) || tagged("rtx.hideInstanceTextures", m->albedoTex) || (tagged("rtx.uiTextures", m->albedoTex) && !(d.category & REMIXAPI_INSTANCE_CATEGORY_BIT_WORLD_UI));
      if (hidden && d.mesh->materials.size() == 1) { drop = true; break; }
      const uint64_t tex = m->albedoTex; sky |= tagged("rtx.skyBoxTextures", tex); decal |= tagged("rtx.decalTextures", tex);
      eyeOnly |= tagged("rtx.particleTextures", tex) || tagged("rtx.beamTextures", tex) || tagged("rtx.lightConverter", tex); player |= tagged("rtx.playerModelTextures", tex) || tagged("rtx.playerModelBodyTextures", tex);
      const bool unlit = (d.category & REMIXAPI_INSTANCE_CATEGORY_BIT_WORLD_UI) || tagged("rtx.worldSpaceUiTextures", tex) || tagged("rtx.worldSpaceUiBackgroundTextures", tex);
      int mod = m->mod; if (mod < 0 && found && o.replaceMaterials) if (auto r = found->materials.find(tex ? tex : m->hash); r != found->materials.end()) mod = r->second;
      const usd::Material* replaced = mod >= 0 && found && size_t(mod) < found->all.size() ? &found->all[size_t(mod)] : nullptr; if (replaced && replaced->ignore) { drop = true; break; }
      // VkCompareOp: 0 never, 4 greater, 6 greater or equal, 7 always.
      int test = m->alphaTestType, blend = m->blendType; uint32_t ref = m->alphaRef;
      if (m->useDrawCallAlpha && d.hasBlend) {
        test = d.blend.alphaTestEnabled ? int(d.blend.alphaTestCompareOp) : 7; ref = d.blend.alphaTestReferenceValue; blend = -1;
        if (d.blend.alphaBlendEnabled) blend = d.blend.dstColorBlendFactor == VK_BLEND_FACTOR_ONE ? 6 : d.blend.dstColorBlendFactor == VK_BLEND_FACTOR_ZERO ? -1 : 0;
      }
      if (replaced && replaced->ownAlpha) { test = replaced->alphaTest; ref = uint32_t(replaced->alphaReference); blend = replaced->blend ? 0 : -1; }
      if (test == 0) { drop = true; break; }
      uint32_t mode = blend == 6 || blend == 1 ? kAlphaAdditive : blend >= 0 ? kAlphaBlend : (test == 4 || test == 6) ? kAlphaTest : kAlphaOpaque;
      if (mode == kAlphaBlend && (d.category & REMIXAPI_INSTANCE_CATEGORY_BIT_ALPHA_BLEND_TO_CUTOUT)) { mode = kAlphaTest; ref = 128; }
      hair |= tagged("rtx.hairCardTextures", tex); if (hair && mode == kAlphaBlend) { mode = kAlphaTest; ref = 128; }   // strands with an edge, seen from both sides
      if ((d.category & REMIXAPI_INSTANCE_CATEGORY_BIT_IGNORE_ALPHA_CHANNEL) || tagged("rtx.ignoreAlphaOnTextures", m->albedoTex)) mode = kAlphaOpaque;
      if (hidden) { mode = kAlphaTest; ref = 1000; }
      const bool painted = mode == kAlphaBlend && ((d.category & REMIXAPI_INSTANCE_CATEGORY_BIT_TERRAIN) || tagged("rtx.terrainTextures", tex)); terrain |= painted;
      const uint32_t look = (painted ? uint32_t(kMatGround) : 0u) | ((d.category & REMIXAPI_INSTANCE_CATEGORY_BIT_HEX_TILING) || tagged("rtx.hexTilingTextures", tex) ? uint32_t(kMatHexTiling) : 0u)
        | ((d.category & REMIXAPI_INSTANCE_CATEGORY_BIT_ANIMATED_WATER) || tagged("rtx.animatedWaterTextures", tex) ? uint32_t(kMatWater) : 0u);
      const auto screen = tagged("rtx.raytracedRenderTargetTextures", tex) ? g.screens.find(tex) : g.screens.end(); const bool isScreen = screen != g.screens.end();
      in.tagged |= look != 0 || isScreen;
      if (isScreen) mode = kAlphaOpaque;
      opaque &= mode == kAlphaOpaque; additive |= mode == kAlphaAdditive;
      bool baked = o.ignoreBakedVertexColor || tagged("rtx.ignoreBakedLightingTextures", m->albedoTex) || (d.category & REMIXAPI_INSTANCE_CATEGORY_BIT_IGNORE_BAKED_LIGHTING) || (d.hasBlend && d.blend.isVertexColorBakedLighting);
      const bool premultiplied = o.premultipliedAlpha && mode == kAlphaBlend && !replaced && d.hasBlend && d.blend.srcColorBlendFactor == VK_BLEND_FACTOR_ONE;
      auto [it, fresh] = materialIds.try_emplace({ m, mode | look | (isScreen ? uint32_t(kMatScreen) : 0u) | ((d.category & REMIXAPI_INSTANCE_CATEGORY_BIT_IGNORE_MOTION_BLUR) || tagged("rtx.postfx.motionBlurMaskOutTextures", tex) ? uint32_t(kMatSharp) : 0u) | (premultiplied ? uint32_t(kMatPremultiplied) : 0u) | (unlit ? uint32_t(kMatUnlit) : 0u) | (tagged("rtx.glowTextures", tex) ? uint32_t(kMatGlow) : 0u), ref, baked }, uint32_t(in.materials.size()));
      if (fresh) {
        remixapi_MaterialHandle_T changed; if (replaced) { changed = *m; applyMod(changed, *replaced, textureBudget); m = &changed; }
        GpuMaterial gm{}; std::memcpy(gm.albedo, m->albedo, 16); std::memcpy(gm.tint, m->tint, 12); std::memcpy(gm.emissive, m->emissive, 12); gm.emissive[3] = m->emissiveIntensity;
        gm.roughness = m->roughness; gm.metallic = m->metallic; gm.alphaRef = (float(ref) + (test == 4 ? 0.5f : 0.0f)) / 255.0f; gm.vertexColor = baked ? 0 : std::clamp(o.vertexColorStrength, 0.0f, 1.0f);
        bool linear = false; gm.texAlbedo = slotOf(m->albedoTex, &linear); gm.texEmissive = slotOf(m->emissiveTex); gm.texRoughness = slotOf(m->roughnessTex); gm.texMetallic = slotOf(m->metallicTex); gm.texNormal = slotOf(m->normalTex);
        gm.flags = std::get<1>(it->first) | (m->wrapU == 1 ? 0u : uint32_t(kMatClampU)) | (m->wrapV == 1 ? 0u : uint32_t(kMatClampV)) | (linear ? uint32_t(kMatAlbedoLinear) : 0u) | (m->filterMode == 0 ? uint32_t(kMatNearest) : 0u);
        const float deg = 0.0174532925f, c = std::cos(m->uvRotation * deg), sn = std::sin(m->uvRotation * deg), scroll = m->scrollRate * seconds;
        const float r0[4] = { c * m->uvScale[0], -sn * m->uvScale[1], std::fmod(m->uvOffset[0] + scroll * std::cos(m->scrollAngle * deg), 1024.0f), 0 };
        const float r1[4] = { sn * m->uvScale[0], c * m->uvScale[1], std::fmod(m->uvOffset[1] + scroll * std::sin(m->scrollAngle * deg), 1024.0f), 0 };
        std::memcpy(gm.uvRow0, r0, 16); std::memcpy(gm.uvRow1, r1, 16);
        if (isScreen) { std::memcpy(gm.albedo, &screen->second[0], 16); std::memcpy(gm.tint, &screen->second[4], 16); std::memcpy(gm.emissive, &screen->second[8], 16); gm.texAlbedo = gm.texEmissive = kNoTexture; }
        gm.seconds = std::fmod(seconds, 3600.0f); gm.hexCells = 1 / std::clamp(o.hexCell, 0.02f, 50.0f);
        if (g.pick.stage == 1) g.pick.names.push_back(tex);
        if (flashing && tex == flashing) {                     // what was picked lights up for a moment
          const float orange[4] = { 1, 0.45f, 0.05f, 1 };
          if (mode == kAlphaOpaque) { std::memcpy(gm.albedo, orange, 16); gm.texAlbedo = kNoTexture; }
          std::memcpy(gm.tint, orange, 12);
        }
        in.materials.push_back(gm);
      }
      const SurfaceRange& r = d.mesh->gpu->surfaces[s]; const Mesh& b = *d.mesh->gpu;
      uint64_t va = b.vertexBase + uint64_t(r.firstVertex) * b.vertexStep, ia = b.indexBase + uint64_t(r.firstIndex) * b.indexStep;
      if (mode == kAlphaTest && !hidden && s == 0 && !(d.category & REMIXAPI_INSTANCE_CATEGORY_BIT_IGNORE_OPACITY_MICROMAP) && !tagged("rtx.opacityMicromapIgnoreTextures", tex)) parts = partsOf(*d.mesh, *m, ref, cutoutBudget);
      GpuSurface gs{}; gs.vertices[0] = uint32_t(va); gs.vertices[1] = uint32_t(va >> 32); gs.indices[0] = uint32_t(ia); gs.indices[1] = uint32_t(ia >> 32); gs.material = it->second;
      std::memcpy(gs.prev, d.previous, sizeof(gs.prev)); in.surfaces.push_back(gs);
    }
    if (drop) { in.surfaces.resize(first); continue; }
    const size_t before = in.instances.size();
    InstanceInput i{}; i.mesh = d.mesh->gpu; i.firstSurface = first; std::memcpy(i.transform, d.transform, sizeof(i.transform));
    i.mask = sky ? kMaskSky : additive ? kMaskAdditive : opaque ? kMaskWorld | kMaskNumos | kMaskEye : kMaskWorld | kMaskEye; i.opaque = opaque; i.doubleSided = d.doubleSided || sky || additive || hair;
    if (!sky && !additive) {
      if (eyeOnly || decal || terrain) i.mask = kMaskEye; else if (player) i.mask &= ~uint32_t(kMaskEye);
      if (decal || terrain) { const float nearer = 0.001f + (terrain ? 2e-5f * float(paint++ % 64) : 0.0f); for (int row = 0; row < 3; ++row) { for (int k = 0; k < 4; ++k) i.transform[row][k] *= 1 - nearer; i.transform[row][3] += nearer * f.camToWorld[12 + row]; } } // a little closer to the eye, so that it wins over the wall it lies on
    }
    if (sky) f.counts[3] |= kFlagHasSky; else if (additive) f.counts[3] |= kFlagHasAdditive;
    in.instances.push_back(i);
    if (parts && !sky && !additive) {                                  // the solid part needs no look at the texture
      in.instances.resize(before); const GpuSurface own = in.surfaces[first]; in.surfaces.resize(first);
      for (Mesh* part : { parts->solid, parts->rest }) if (part) {
        GpuSurface gs = own; const uint64_t va = part->vertexBase, ia = part->indexBase; gs.vertices[0] = uint32_t(va); gs.vertices[1] = uint32_t(va >> 32); gs.indices[0] = uint32_t(ia); gs.indices[1] = uint32_t(ia >> 32);
        InstanceInput n = i; n.mesh = part; n.firstSurface = uint32_t(in.surfaces.size()); if (part == parts->solid) { n.opaque = true; if (n.mask & kMaskWorld) n.mask |= kMaskNumos; } in.surfaces.push_back(gs); in.instances.push_back(n);
      }
    }
  }
  g.stats.instances = uint32_t(in.instances.size()); g.stats.surfaces = uint32_t(in.surfaces.size());
  if (g.pick.stage == 1) {
    in.pick = true;
    in.pickX = std::min(uint32_t(g.pick.x * float(in.width)), in.width - 1);
    in.pickY = std::min(uint32_t(g.pick.y * float(in.height)), in.height - 1);
  }
  if (g.renderer->render(in)) {
    if (in.pick) { g.pick.stage = 2; g.pick.frame = g.renderer->submittedFrame(); }
    return OK;
  }
  g.failure = g.renderer->error(); return FAIL;
}

remixapi_ErrorCode REMIXAPI_CALL Present(const remixapi_PresentInfo*) {
  PFN_remixapi_BridgeCallback end, present, begin; remixapi_ErrorCode result;
  { Lock l(g.lock); if (!g.renderer) return NOT_STARTED; end = g.endScene; present = g.present; begin = g.beginScene; }
  if (end) end();
  {
    Lock l(g.lock);
    if (!g.renderer) return NOT_STARTED;
    auto t0 = std::chrono::steady_clock::now();
    result = renderFrame();
    g.drawn.clear(); ++g.frame;
    g.stats.cpuMilliseconds = std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - t0).count();
  }
  if (present) present();
  if (begin) begin();
  return result;
}

// ---------------------------------------------------------------- everything else

remixapi_ErrorCode REMIXAPI_CALL SetConfigVariable(const char* key, const char* value) { if (!key || !*key || !value) return BAD_ARGS; Lock l(g.lock); return setOption(key, value); }
remixapi_ErrorCode changeHash(const char* set, const char* hash, bool add) {
  uint64_t h; if (!set || !hash || !parseHash(hash, h)) return BAD_ARGS;
  if (!isTextureSet(set)) return FAIL;
  Lock l(g.lock); if (add) g.textureSets[set].insert(h); else g.textureSets[set].erase(h);
  return OK;
}
remixapi_ErrorCode REMIXAPI_CALL AddTextureHash(const char* c, const char* h) { return changeHash(c, h, true); }
remixapi_ErrorCode REMIXAPI_CALL RemoveTextureHash(const char* c, const char* h) { return changeHash(c, h, false); }
remixapi_UIState REMIXAPI_CALL GetUIState() { Lock l(g.lock); return g.ui; }
remixapi_ErrorCode REMIXAPI_CALL SetUIState(remixapi_UIState s) { Lock l(g.lock); g.ui = s; return OK; }

// Slots of the 1.0 table that need D3D9, a GUI or picking. Table callers of 1.0 expect every slot to be set.
template <typename... A> remixapi_ErrorCode REMIXAPI_CALL Unavailable(A...) { return FAIL; }
template <typename... A> void unavailable(remixapi_ErrorCode (REMIXAPI_PTR*& slot)(A...)) { slot = &Unavailable<A...>; }

} // namespace

extern "C" {

remixapi_ErrorCode REMIXAPI_CALL remixapi_SetGameValue(const char* key, const char* value) {
  if (!key || !*key) return BAD_ARGS;
  Lock l(g.lock); g.gameValues[key] = value ? value : ""; return OK;
}
remixapi_ErrorCode REMIXAPI_CALL remixapi_GetGameValue(const char* key, char* buffer, uint32_t size, uint32_t* actual) {
  if (!key || !*key || !actual || (size && !buffer)) return BAD_ARGS;
  Lock l(g.lock); auto it = g.gameValues.find(key); *actual = 0;
  if (it == g.gameValues.end()) return OK;
  *actual = uint32_t(it->second.size() + 1);
  if (size >= *actual) std::memcpy(buffer, it->second.c_str(), *actual);
  return OK;
}
remixapi_ErrorCode REMIXAPI_CALL remixapi_RegisterCallbacks(PFN_remixapi_BridgeCallback b, PFN_remixapi_BridgeCallback e, PFN_remixapi_BridgeCallback p) { Lock l(g.lock); g.beginScene = b; g.endScene = e; g.present = p; return OK; }

remixapi_ErrorCode REMIXAPI_CALL remixapi_QueryStructSupport(uint32_t function, remixapi_StructType sType, uint32_t* out) {
  if (!out || function < REMIXAPI_FUNCTION_CREATE_MATERIAL || function > REMIXAPI_FUNCTION_DESCRIBE_INSTANCES) return BAD_ARGS;
  *out = reads(function, sType); return OK;
}
remixapi_ErrorCode REMIXAPI_CALL remixapi_TakeIgnoredStructs(remixapi_IgnoredStruct* out, uint32_t capacity, uint32_t* count) {
  if (!count) return BAD_ARGS;
  Lock l(g.lock);
  if (!out) { *count = uint32_t(g.ignored.size()); return OK; }
  uint32_t n = 0;
  while (n < capacity && !g.ignored.empty()) { auto it = g.ignored.begin(); out[n++] = { it->first.first, remixapi_StructType(it->first.second), it->second, 0 }; g.ignored.erase(it); }
  *count = n; return OK;
}
remixapi_ErrorCode REMIXAPI_CALL remixapi_QueryFormatSupport(uint32_t use, uint32_t format, uint32_t* out) {
  if (!out || use != REMIXAPI_FORMAT_USE_TEXTURE) return BAD_ARGS;
  Lock l(g.lock); if (!g.renderer) return NOT_STARTED;
  *out = g.renderer->formatSupported(VkFormat(format)); return OK;
}
remixapi_ErrorCode REMIXAPI_CALL remixapi_GetConfigValue(const char* key, char* value, uint32_t* size) {
  if (!key || !*key || !size) return BAD_ARGS;
  Lock l(g.lock); std::string out;
  if (const numos::SettingInfo* i = numos::findSetting(key); i && !numos::isDeprecated(*i)) out = numos::formatSetting(g.opt.sky, *i);
  else if (std::string_view(key) == "rtx.resolutionScale") out = text(chosenResolution());   // what is in use, also when nobody chose it
  else if (!withOption(key, [&](auto& field) { out = text(field); })) {
    if (!isTextureSet(key)) return FAIL;
    if (auto it = g.textureSets.find(key); it != g.textureSets.end()) { std::set<uint64_t> sorted(it->second.begin(), it->second.end()); for (uint64_t h : sorted) { char b[24]; std::snprintf(b, sizeof(b), "%s0x%016llX", out.empty() ? "" : ", ", static_cast<unsigned long long>(h)); out += b; } }
  }
  const uint32_t room = *size; *size = uint32_t(out.size() + 1);
  if (!value) return OK;
  if (room < *size) return REMIXAPI_ERROR_CODE_BUFFER_TOO_SMALL;
  std::memcpy(value, out.c_str(), *size); return OK;
}
uint32_t REMIXAPI_CALL remixapi_GetMaterialAlbedoTintVersion() { return 1; }

REMIX_MOBILE_API remixapi_ErrorCode REMIXAPI_CALL remixapi_InitializeLibrary(const remixapi_InitializeLibraryInfo* info, remixapi_Interface* out) {
  if (!info || !out || info->sType != REMIXAPI_STRUCT_TYPE_INITIALIZE_LIBRARY_INFO) return BAD_ARGS;
  const uint64_t major = REMIXAPI_VERSION_GET_MAJOR(info->version), minor = REMIXAPI_VERSION_GET_MINOR(info->version);
  if (!(major == REMIXAPI_VERSION_MAJOR && minor <= REMIXAPI_VERSION_MINOR) && !(major == 0 && minor == 1000)) return REMIXAPI_ERROR_CODE_INCOMPATIBLE_VERSION;
  remixapi_Interface i{};
  i.Shutdown = Shutdown; i.CreateMaterial = CreateMaterial; i.DestroyMaterial = DestroyMaterial; i.CreateMesh = CreateMesh; i.CreateMeshBatched = CreateMesh; i.DestroyMesh = DestroyMesh;
  i.SetupCamera = SetupCamera; i.DrawInstance = DrawInstance; i.CreateLight = CreateLight; i.CreateLightBatched = CreateLight; i.DestroyLight = DestroyLight; i.DrawLightInstance = DrawLightInstance;
  i.SetConfigVariable = SetConfigVariable; i.AddTextureHash = AddTextureHash; i.RemoveTextureHash = RemoveTextureHash; i.CreateTexture = CreateTexture; i.DestroyTexture = DestroyTexture;
  i.Startup = Startup; i.Present = Present; i.GetUIState = GetUIState; i.SetUIState = SetUIState; i.RegisterCallbacks = remixapi_RegisterCallbacks;
  i.AutoInstancePersistentLights = AutoInstancePersistentLights; i.UpdateLightDefinition = UpdateLightDefinition; i.SetGameValue = remixapi_SetGameValue; i.GetGameValue = remixapi_GetGameValue;
  unavailable(i.dxvk_CreateD3D9); unavailable(i.dxvk_RegisterD3D9Device); unavailable(i.dxvk_GetExternalSwapchain); unavailable(i.dxvk_GetVkImage); unavailable(i.dxvk_CopyRenderingOutput);
  unavailable(i.dxvk_SetDefaultOutput); unavailable(i.dxvk_GetTextureHash); unavailable(i.dxvk_GetSharedD3D11TextureHandle); unavailable(i.pick_RequestObjectPicking); unavailable(i.pick_HighlightObjects);
  unavailable(i.SetCameraMediumMaterial); unavailable(i.DrawScreenOverlay); unavailable(i.RequestVramCompaction); unavailable(i.GetVramStats); unavailable(i.RequestTextureVramFree);
  i.QueryStructSupport = remixapi_QueryStructSupport; i.TakeIgnoredStructs = remixapi_TakeIgnoredStructs; i.QueryFormatSupport = remixapi_QueryFormatSupport;
  // Later slots stay null, which remix_c.h tells hosts to check for. Older callers have a shorter table.
  size_t size = sizeof(i);
  if (major == 0 || minor < 1) size = offsetof(remixapi_Interface, QueryStructSupport);
  else if (minor < 2) size = offsetof(remixapi_Interface, QueryFormatSupport);
  else if (minor < 3) size = offsetof(remixapi_Interface, CreateHostBuffer);
  else if (minor < 4) size = offsetof(remixapi_Interface, SetSceneConventions);
  else if (minor < 5) size = offsetof(remixapi_Interface, ImportD3D9Buffer);
  else if (minor < 9) size = offsetof(remixapi_Interface, SetDistortionVolumes);
  std::memcpy(out, &i, size);
  return OK;
}

remixapi_ErrorCode REMIXAPI_CALL remixapi_mobile_GetCaps(remixapi_MobileCaps* c) {
  const uint32_t size = c ? c->structSize : 0; if (size != sizeof(*c) && size != offsetof(remixapi_MobileCaps, rayTracingHardware)) return BAD_ARGS;
  DeviceInfo i = Renderer::probe(); remixapi_MobileCaps all{};
  all = { size, REMIXAPI_MOBILE_VERSION, i.apiVersion, i.vendorId, i.deviceId, i.supported, i.maxTextures, {}, {}, i.hardware };
  std::snprintf(all.deviceName, sizeof(all.deviceName), "%s", i.name.c_str()); std::snprintf(all.missing, sizeof(all.missing), "%s", i.missing.c_str());
  std::memcpy(c, &all, size);
  return OK;
}
remixapi_ErrorCode REMIXAPI_CALL remixapi_mobile_SetOutputSize(uint32_t w, uint32_t h) { if (!w || !h || w > 8192 || h > 8192) return BAD_ARGS; Lock l(g.lock); g.outWidth = w; g.outHeight = h; return OK; }
remixapi_ErrorCode REMIXAPI_CALL remixapi_mobile_GetFrame(remixapi_MobileFrame* f) {
  if (!f || f->structSize != sizeof(*f)) return BAD_ARGS;
  Lock l(g.lock); if (!g.renderer) return NOT_STARTED;
  *f = { sizeof(*f), g.renderer->frameWidth(), g.renderer->frameHeight(), g.renderer->frameWidth() * 4, g.renderer->frameIndex(), g.renderer->framePixels() };
  return OK;
}
remixapi_ErrorCode REMIXAPI_CALL remixapi_mobile_GetStats(remixapi_MobileStats* out) {
  const uint32_t size = out ? out->structSize : 0; if (size != sizeof(*out) && size != offsetof(remixapi_MobileStats, rayTracingHardware)) return BAD_ARGS;
  Lock l(g.lock); remixapi_MobileStats all = g.stats, *s = &all; s->structSize = size;
  s->meshes = uint32_t(g.meshes.size()); s->materials = uint32_t(g.materials.size()); s->textures = uint32_t(g.textures.size()); s->lights = uint32_t(g.lights.size());
  if (g.renderer) { s->pendingBlasBuilds = g.renderer->pendingBuilds(); s->deviceMemoryBytes = g.renderer->memoryBytes(); s->gpuMilliseconds = g.renderer->gpuMs(); s->rayTracingHardware = g.renderer->hardware();
    const SkyStatus sky = g.renderer->skyStatus(); s->skyState = uint32_t(sky.state); s->skyShadersDone = sky.done; s->skyShaders = sky.total; std::snprintf(s->skyProblem, sizeof(s->skyProblem), "%s", sky.reason.c_str()); }
  std::memcpy(out, s, size);
  return OK;
}

} // extern "C"
namespace rpm {
// Why the last Present() failed.
bool gpuStuck() { Lock l(g.lock); return g.renderer && g.renderer->stuck(); }
std::string presentError() { Lock l(g.lock); return g.failure; }
// The next Startup() asks less of the GPU: a smaller picture in smaller jobs, and the second time also the simple sky.
void askLessOfGpu() { Lock l(g.lock); ++g.care; }
// The next Startup() traces with a compute shader. That is another way through the driver, so what went wrong before counts less.
// The lights that the game's shaders use in this frame. place[3] is 0 for a light from far away, and place then points at it.
void setGameLights(const std::vector<std::array<float, 10>>& lights) { Lock l(g.lock); g.gameLights.clear(); for (const auto& a : lights) { State::GameLight n; std::memcpy(&n, a.data(), sizeof(n)); g.gameLights.push_back(n); } }
// The camera behind a picture that the game draws and then shows on an object: its place, and the steps to the right, up and ahead.
void setScreenCamera(uint64_t picture, const float* camera) { Lock l(g.lock); std::memcpy(g.screens[picture].data(), camera, 48); }
void leaveRayHardware() { Lock l(g.lock); Renderer::leaveRayHardware(); g.care = std::min(g.care, 1u); }
void markPosedMesh(remixapi_MeshHandle h) { markPosed(h); }
// The number of the frame that Present() has just started, if its picture will need the details of the game's own. Otherwise 0.
// A frame whose details the rays draw needs no such picture.
uint64_t frameWithoutDetail() {
  Lock l(g.lock);
  return g.renderer && g.opt.fullDetail && g.opt.upscaler == 0 && !g.opt.debugView && g.renderer->submittedDetail() < g.outWidth * 0.99f * std::min(1.0f, 1080.0f / float(std::max(std::min(g.outWidth, g.outHeight), 1u))) ? g.renderer->submittedFrame() : 0;
}
// Asks what the picture shows at a place, from 0 to 1 and from the top left.
void pickAt(float x, float y) { Lock l(g.lock); g.pick.stage = 1; g.pick.x = std::clamp(x, 0.0f, 1.0f); g.pick.y = std::clamp(y, 0.0f, 1.0f); }
// Returns true once, when the answer is there. The name is that of the texture, or 0 where there is only sky.
bool picked(uint64_t& name) {
  Lock l(g.lock);
  uint32_t material = 0;
  if (g.pick.stage != 2 || !g.renderer || !g.renderer->picked(g.pick.frame, material)) {
    return false;
  }
  name = material && material <= g.pick.names.size() ? g.pick.names[material - 1] : 0;
  g.pick.stage = 3;
  logf("picked 0x%016llX", static_cast<unsigned long long>(name));
  g.pick.name = name;
  g.pick.since = std::chrono::steady_clock::now();
  return true;
}
// Which upscaler the wrapper has to use for the picture itself. Without what GSR 2 needs, GSR 1 stands in for it.
int upscalerOfPicture() {
  Lock l(g.lock);
  return !g.renderer || g.opt.debugView ? 0 : g.opt.upscaler == 1 || (g.opt.upscaler == 2 && !g.renderer->submittedDetail()) ? 1 : 0;
}
// Whether the shaders for marked surfaces are being built, so that a mark does not show yet.
bool buildingTagged() { Lock l(g.lock); return g.renderer && g.renderer->buildingTagged(); }
// The game's own picture cannot be used for the details.
void detailWithoutPicture() { Lock l(g.lock); g.detailWithoutPicture = true; }
// Whether Present() would start a frame without keeping its caller for much longer than this.
bool canPresentWithin(uint32_t milliseconds) {
  Lock l(g.lock); const bool wait = g.opt.syncPresent;
  return !g.renderer || (g.renderer->ready(wait) && (wait || g.renderer->idleWithin(milliseconds)));
}
}
extern "C" {
remixapi_ErrorCode REMIXAPI_CALL remixapi_mobile_Capture() {
  Lock l(g.lock); if (!g.renderer) return NOT_STARTED; { std::lock_guard<std::mutex> c(g.captureLock); if (g.capture.state == 1) return REMIXAPI_ERROR_CODE_ALREADY_EXISTS; g.capture = {}; g.capture.state = 1; } g.captureWanted = true; return OK;
}
remixapi_ErrorCode REMIXAPI_CALL remixapi_mobile_GetCapture(remixapi_MobileCapture* c) { if (!c || c->structSize != sizeof(*c)) return BAD_ARGS; std::lock_guard<std::mutex> l(g.captureLock); *c = g.capture; c->structSize = sizeof(*c); return OK; }
remixapi_ErrorCode REMIXAPI_CALL remixapi_mobile_GetMods(remixapi_MobileMods* m) {
  if (!m || m->structSize != sizeof(*m)) return BAD_ARGS;
  Lock l(g.lock); *m = {}; m->structSize = sizeof(*m); m->loading = g.mods.loading(); const auto f = g.mods.found(); if (!f) return OK;
  m->mods = uint32_t(f->mods); m->materials = uint32_t(f->materials.size()); m->meshes = uint32_t(f->meshes.size()); m->textures = uint32_t(g.modTextures.size()); m->problems = uint32_t(f->problems.size());
  std::string names; for (const std::string& n : f->names) names += (names.empty() ? "" : ", ") + n; std::snprintf(m->names, sizeof(m->names), "%s", names.c_str()); std::snprintf(m->firstProblem, sizeof(m->firstProblem), "%s", f->problems.empty() ? "" : f->problems[0].c_str());
  return OK;
}

} // extern "C"
