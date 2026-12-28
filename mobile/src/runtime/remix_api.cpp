// The Remix Plus C API (remix_c.h) on top of the mobile renderer.
#define XXH_INLINE_ALL
#include "../../../src/util/xxHash/xxhash.h"
#include "../usd/capture.h"
#include "../usd/mods.h"
#include "profile.h"
#include "remix_mobile.h"
#include "free_camera.h"
#include "shader_build.h"
#include "shader_wait.h"
#include "pacing.h"
#include "particles.h"
#include "picture.h"
#include "scene_export.h"
#include "../../../src/lssusd/remix_category_names.h"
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
struct remixapi_MeshHandle_T { uint64_t hash; Mesh* gpu; std::vector<remixapi_MaterialHandle> materials; std::vector<std::array<float, 12>> lastTransforms, transforms; uint64_t lastFrame = 0, name = 0, posedName = 0; bool posed = false; std::map<uint64_t, CutoutParts> parts; std::shared_ptr<const ParticlePreset> particles; };
struct remixapi_LightHandle_T { uint64_t hash; GpuLight light; bool distant; };

namespace {

// The desktop's rtx.lights.debug*, which draws every light over the picture.
struct LightView {
  bool on = false, spheres = true, spots = true, rects = true, disks = true, cones = true, distant = true, range = false;
  int most = 1024;
  float farthest = 0, rangeThreshold = 0.01f;
};

// How the debug view shows its values, as the desktop's rtx.debugView.* does.
struct DebugDisplay {
  int composite = 0, display = 0, pseudo = 0, frames = 1024, blend = 0, evLow = -4, evHigh = 4;
  bool gamma = false, quantize = false, overlay = false, collect = false, resetOnMove = true;
  float low = 0, high = 1, steps = 255, opacity = 1;
};

struct Options {
  // The shader compiler, with the desktop's settings.
  bool prewarmShaders = true, finishPrewarmLater = true, blockUntilPrewarmed = true, asyncCompilation = true, compilationNotice = true, prewarmAll = false;
  int compilationThrottle = 33;
  shader_build::CacheOptions shaderCache;
  FreeCameraOptions camera;
  LensOptions lens;
  Pacing pacing;
  // The names in a grade's folder are those of rtx.tonemap.gradePreset.
  std::string grade = "None", gradeFolder = "rtx-remix/colorgrade";
  float gradeBlendSeconds = 0;
  bool underwater = false;
  float waterHeight = 0, unitsPerMeter = 0, causticStrength = 1.3f, causticScale = 1.5f, causticSpeed = 1.3f, waterSun = 0.6f, murk[3] = { 0.15f, 0.06f, 0.03f };
  bool waves = true;
  float waveStrength = 1, waveScale = 1, waveMotion[2] = { 0.05f, 0.05f };
  float normalIntensity = 1, specularLevel = 1, fresnelGrazing = 1, hexSharpness = 16;
  bool hexTiling = true;
  // For the materials of the game itself.
  float legacyRoughness = 0.7f, legacyMetallic = 0, legacyOpacity = 1, legacyEmissive = 0, legacyColor[3] = { 1, 1, 1 }, legacyEmissiveColor[3] = {};
  bool legacyEmits = false, legacyNoAlpha = false, legacyTextures = true;
  float irisRadius = 0.165f, irisDepth = 0.06f, eyeWhite = 0.5f, eyeReflects = 0.04f;
  bool viewModel = false;
  float viewModelScale = 1;
  bool playerInPicture = false, playerShadows = true;
  bool noGameSuns = false, noGameLamps = false;
  float gameLights = 1;
  LightView lightView;
  DebugDisplay debug;
  bool lightCache = false;
  float cacheGrid = 50;
  int cacheFrames = 8, cacheForgets = 32, cacheFewest = 2;
  bool cullWithFreeCamera = true, hideViewModel = true;
  bool keepObjects = false;
  float keepFov = 1;
  int keepMost = 10000;
  bool guideThirds = false, guideCenter = false, guideSafeArea = false;   // the menu draws these
  int guideFrameShape = 0;
  bool enableRaytracing = true, zUp = false, ignoreBakedVertexColor = false, syncPresent = false, profiler = false, fullDetail = true, premultipliedAlpha = false;
  int pathMaxBounces = 1, fallbackLightMode = 1, samplesPerPixel = 1, denoisePasses = 4, maxHistory = 32, blasTriangles = 250000;
  int replacementMemoryMb = 512;
  int upscaler = 0;                                     // 0 automatic, 1 Snapdragon GSR 1, 2 Snapdragon GSR 2, 3 Remix Plus SR
  int upscalerQuality = 4;                              // of the last two, with the numbers of rtx.qualityDLSS
  int superResolutionLines = 0;                         // of its picture. 0: those of the screen, up to 1080
  float superResolutionSharpness = 0.7f;
  int autoResolution = 2; float autoResolutionMs = 50;   // 0 never, 1 on GPUs without ray tracing hardware, 2 always
  float resolutionScale = 0, fallbackLightAngle = 5, skyBrightness = 1, emissiveIntensity = 1, exposureBias = 0, exposure = 0.5f, vertexColorStrength = 0.6f;
  float fallbackLightDirection[3] = { -0.62f, -0.62f, 0.48f }, fallbackLightRadiance[3] = { 4.6f, 3.7f, 2.5f };   // a warm sun, low enough for long shadows
  float skyZenith[3] = { 0.13f, 0.26f, 0.55f }, skyHorizon[3] = { 0.42f, 0.50f, 0.62f };
  float materialsFromTextures = 0;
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
  float terrainRoughness = 0.7f, terrainMetallic = 0.1f;               // for rtx.terrainTextures
  float hexCell = 0.5f;                                                // of the texture, for rtx.hexTilingTextures
  // rtx.particles, as on the desktop. Lengths are in centimeters.
  bool particles = true, particleSpawning = true, particleJumpGuard = false;
  float particleTimeScale = 1, particleFewestPixels = 2, particleJumpFactor = 3, particleJumpFloor = 1;
  int particlesMost = 10000, particleRate = 100;
  float particleBurst = 0, particleFromMotion = 0, particleSpeed = 0, particleCone = 0, particleRotation = 0, particleMinLife = 1, particleMaxLife = 1;
  float particleMinSize[2] = { 10, 10 }, particleMaxSize[2] = { 10, 10 }, particleEndMinSize[2] = { 0, 0 }, particleEndMaxSize[2] = { 0, 0 };
  float particleMinSpin = 0, particleMaxSpin = 0, particleEndMinSpin = 0, particleEndMaxSpin = 0;
  float particleMinColor[4] = { 1, 1, 1, 1 }, particleMaxColor[4] = { 1, 1, 1, 1 }, particleEndMinColor[4] = { 1, 1, 1, 0 }, particleEndMaxColor[4] = { 1, 1, 1, 0 };
  float particleMaxVelocity[3] = { -1, -1, -1 }, particleEndMaxVelocity[3] = { -1, -1, -1 };
  float particleGravity = 0, particleDrag = 0, particleAttractor[3] = { 0, 0, 0 }, particleAttractorRadius = 0, particleAttractorForce = 0;
  bool particleNoX = false, particleNoY = false, particleNoZ = false, particleCollides = false, particleTurbulence = false, particleAligned = false, particleTrail = false, particleTexcoords = false;
  float particleRestitution = 0.5f, particleThickness = 5, particleTurbulenceForce = 5, particleTurbulenceFrequency = 0.05f, particleTrailLength = 1;
  int particleCollision = 0, particleBillboard = 0, particleSheetMode = 0, particleFlip = 0;
  bool dust = false, dustTurbulence = true;
  int dustMost = 1000000;
  float dustTimeScale = 1, dustNearest = 20, dustFarthest = 400, dustMinLife = 3, dustMaxLife = 6, dustMinSize = 1, dustMaxSize = 3, dustOpacity = 0.5f, dustGravity = -0.5f, dustTopSpeed = 3, dustTurbulenceForce = 5, dustTurbulenceFrequency = 0.05f, dustRotation = 5;
  float particleSoftness = 0.05f;
  float glowThreshold = 0.6f, glowSoftness = 0.15f, glowIntensity = 1, glowExponent = 0, glowWarmth = 0;   // for rtx.glowTextures
  // The fallback light: 0 from far away, 1 a sphere next to the camera.
  int fallbackLightType = 0;
  float fallbackLightRadius = 5, fallbackLightOffset[3] = { 0, 0, 0 }, fallbackLightAxis[3] = { 0, 0, -1 }, fallbackLightCone = 25, fallbackLightConeSoftness = 0.1f, fallbackLightFocus = 2, fallbackLightInFog = 1;
  bool fallbackLightShaping = false, fallbackLightAhead = false;
  // rtx.volumetrics. Off on mobile until the player turns it on.
  bool fog = false, fogAtmosphere = false, fogInverted = false, fogUneven = false;
  float fogColor[3] = { 0.995f, 0.995f, 0.995f }, fogDistance = 500, fogAlbedo[3] = { 0.999f, 0.999f, 0.999f }, fogAnisotropy = 0.05f, fogReach = 20, fogSliceExponent = 2, fogHeight = 30, fogSun = 1;
  float fogFrequency = 8, fogLacunarity = 2, fogGain = 0.5f, fogDensity = 1, fogDensityExponent = 2, fogTimeScale = 0.5f;
  int fogOctaves = 2, fogFrames = 128;
  bool effectLightPlasma = false;
  float effectLight = 1, effectLightRadius = 5, effectLightColor[3] = { 1, 1, 1 };   // for the textures in rtx.lightConverter
  bool replacements = true, replaceMaterials = true, replaceMeshes = true, replaceLights = true; int replacementTextureSize = 1024;   // Remix mods
  float albedoScale = 1, albedoBias = 0, roughnessScale = 1, roughnessBias = 0, metallicScale = 1, metallicBias = 0;
};

struct DrawnInstance { remixapi_MeshHandle mesh; float transform[3][4]; float previous[3][4]; uint32_t category; bool doubleSided; remixapi_MaterialHandle overrideMaterial; bool hasBlend; remixapi_InstanceInfoBlendEXT blend; std::shared_ptr<const ParticlePreset> particles; bool particle; };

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
  std::unordered_map<uint64_t, Culled> culled;                         // with rtx.antiCulling.*
  struct { int stage = 0; float x = 0, y = 0; uint64_t frame = 0; std::vector<uint64_t> names, flashing; std::chrono::steady_clock::time_point since; } pick;   // stage: 1 asked for, 2 on the GPU, 3 answered
  uint32_t jitterStep = 0;
  // One particle system for each material and preset. Its mesh is made anew for every frame.
  struct Emitter { explicit Emitter(uint32_t seed) : system(seed) {} ParticleSystem system; std::unique_ptr<remixapi_MeshHandle_T> mesh; uint64_t seen = 0; };
  std::map<std::pair<const remixapi_MaterialHandle_T*, uint64_t>, std::unique_ptr<Emitter>> emitters;
  struct Pace { float average[3] = {}; uint64_t seen = 0; };
  std::unordered_map<uint64_t, Pace> paces;                            // of the emitters, for rtx.particles.enableDiscontinuityGuard
  Dust dust; std::unique_ptr<remixapi_MeshHandle_T> dustMesh; std::unique_ptr<remixapi_MaterialHandle_T> dustMaterial; uint32_t fogFrame = 0;
  SeenSurfaces seen; bool particlesCollide = false; double particleTime = 0; uint32_t random = 1, particleCount = 0;
  std::map<std::pair<uint32_t, uint32_t>, uint32_t> ignored;
  uint32_t outWidth = 1280, outHeight = 720;
  std::unordered_map<uint64_t, GpuLight> lastLights; float history = 255;
  // The shaders that are compiled ahead of the first frame that needs them.
  // announced: how many frames have shown the wait screen before the first shader is compiled.
  struct { int announced = 0; bool screen = false, begun = false, running = false, compiling = false; uint32_t before = 0; std::chrono::steady_clock::time_point since; } prewarm;
  size_t modBytes = 0; bool modMemoryFull = false;                      // of the textures of mods on the GPU
  FreeCamera camera;
  int shownDebug = 0;                                                  // the debug view of the last frame
  AutoFocus focus; Grades grades; std::vector<GpuLight> shownLights; float shownViewProj[16] = {}, shownEye[3] = {};   // of the last frame, for the light debug view and the export
  bool haveCamera = false, cameraCut = false;
  float view[4][4], proj[4][4], prevViewProj[16]; bool havePrev = false;
  uint64_t frame = 1;
  remixapi_UIState ui = REMIXAPI_UI_STATE_NONE;
  PFN_remixapi_BridgeCallback beginScene = nullptr, endScene = nullptr, present = nullptr;
  std::string dataFolders, game; usd::Mods mods; bool modsAsked = false; std::unordered_map<std::string, uint64_t> modTextures; std::unordered_map<uint64_t, std::vector<remixapi_MeshHandle>> modMeshes; std::vector<std::unique_ptr<remixapi_MaterialHandle_T>> modMaterials;
  std::unique_ptr<SceneExport> saving; std::mutex captureLock; remixapi_MobileCapture capture{}; bool captureWanted = false;
  remixapi_MobileStats stats{}; float autoScale = 1, slowness = 0; int sinceResize = 0; bool detailWithoutPicture = false, gamePicture = false; int detailStep = 0, detailMost = 3; uint64_t detailRetry = 0; bool measured = false; uint32_t care = 0; std::string failure;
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
  { REMIXAPI_FUNCTION_DRAW_INSTANCE, REMIXAPI_STRUCT_TYPE_INSTANCE_INFO_MATERIAL_OVERRIDE_EXT }, { REMIXAPI_FUNCTION_DRAW_INSTANCE, REMIXAPI_STRUCT_TYPE_INSTANCE_INFO_PARTICLE_SYSTEM_EXT },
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
bool parse(const char* v, float (&o)[4]) { float t[4]; if (std::sscanf(v, "%f , %f , %f , %f", &t[0], &t[1], &t[2], &t[3]) != 4) return false; std::memcpy(o, t, sizeof(t)); return true; }
bool parse(const char* v, float (&o)[2]) { float t[2]; const int n = std::sscanf(v, "%f , %f", &t[0], &t[1]); if (n < 1) return false; if (n < 2) t[1] = t[0]; std::memcpy(o, t, sizeof(t)); return true; }   // one number counts for both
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
  RPM_OPT("mobile.upscaler", upscaler) RPM_OPT("rtx.qualityDLSS", upscalerQuality) RPM_OPT("mobile.superResolution.lines", superResolutionLines) RPM_OPT("mobile.superResolution.sharpness", superResolutionSharpness)
  RPM_OPT("mobile.materialsFromTextures", materialsFromTextures)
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
  RPM_OPT("rtx.enableReplacementAssets", replacements) RPM_OPT("rtx.enableReplacementMaterials", replaceMaterials) RPM_OPT("rtx.enableReplacementMeshes", replaceMeshes) RPM_OPT("rtx.enableReplacementLights", replaceLights) RPM_OPT("mobile.replacementTextureSize", replacementTextureSize) RPM_OPT("mobile.replacementMemoryMB", replacementMemoryMb)
  RPM_OPT("rtx.postfx.enableMotionBlur", motionBlur) RPM_OPT("rtx.postfx.exposureFraction", exposureFraction)
  RPM_OPT("rtx.terrainBaker.material.properties.roughnessConstant", terrainRoughness) RPM_OPT("rtx.terrainBaker.material.properties.metallicConstant", terrainMetallic)
  RPM_OPT("rtx.hexTiling.cellSize", hexCell) 
  RPM_OPT("rtx.particles.enable", particles) RPM_OPT("rtx.particles.enableSpawning", particleSpawning) RPM_OPT("rtx.particles.timeScale", particleTimeScale) RPM_OPT("rtx.particles.minScreenSize", particleFewestPixels)
  RPM_OPT("rtx.particles.enableDiscontinuityGuard", particleJumpGuard) RPM_OPT("rtx.particles.discontinuityFactor", particleJumpFactor) RPM_OPT("rtx.particles.discontinuityFloor", particleJumpFloor)
#define RPM_PRESET(name, field) RPM_OPT("rtx.particles.globalPreset." name, field)
  RPM_PRESET("numberOfParticlesPerMaterial", particlesMost) RPM_PRESET("spawnRatePerSecond", particleRate) RPM_PRESET("spawnBurstDuration", particleBurst) RPM_PRESET("useSpawnTexcoords", particleTexcoords)
  RPM_PRESET("initialVelocityFromMotion", particleFromMotion) RPM_PRESET("initialVelocityFromNormal", particleSpeed) RPM_PRESET("initialVelocityConeAngleDegrees", particleCone) RPM_PRESET("initialRotationDeviationDegrees", particleRotation)
  RPM_PRESET("minParticleLife", particleMinLife) RPM_PRESET("maxParticleLife", particleMaxLife) RPM_PRESET("minSpawnSize", particleMinSize) RPM_PRESET("maxSpawnSize", particleMaxSize) RPM_PRESET("minTargetSize", particleEndMinSize) RPM_PRESET("maxTargetSize", particleEndMaxSize)
  RPM_PRESET("minSpawnRotationSpeed", particleMinSpin) RPM_PRESET("maxSpawnRotationSpeed", particleMaxSpin) RPM_PRESET("minTargetRotationSpeed", particleEndMinSpin) RPM_PRESET("maxTargetRotationSpeed", particleEndMaxSpin)
  RPM_PRESET("minSpawnColor", particleMinColor) RPM_PRESET("maxSpawnColor", particleMaxColor) RPM_PRESET("minTargetColor", particleEndMinColor) RPM_PRESET("maxTargetColor", particleEndMaxColor)
  RPM_PRESET("maxSpawnVelocity", particleMaxVelocity) RPM_PRESET("maxTargetVelocity", particleEndMaxVelocity) RPM_PRESET("gravityForce", particleGravity) RPM_PRESET("dragCoefficient", particleDrag)
  RPM_PRESET("attractorPosition", particleAttractor) RPM_PRESET("attractorRadius", particleAttractorRadius) RPM_PRESET("attractorForce", particleAttractorForce)
  RPM_PRESET("restrictVelocityX", particleNoX) RPM_PRESET("restrictVelocityY", particleNoY) RPM_PRESET("restrictVelocityZ", particleNoZ)
  RPM_PRESET("enableCollisionDetection", particleCollides) RPM_PRESET("collisionRestitution", particleRestitution) RPM_PRESET("collisionThickness", particleThickness) RPM_PRESET("collisionMode", particleCollision)
  RPM_PRESET("useTurbulence", particleTurbulence) RPM_PRESET("turbulenceForce", particleTurbulenceForce) RPM_PRESET("turbulenceFrequency", particleTurbulenceFrequency)
  RPM_PRESET("alignParticlesToVelocity", particleAligned) RPM_PRESET("enableMotionTrail", particleTrail) RPM_PRESET("motionTrailMultiplier", particleTrailLength)
  RPM_PRESET("billboardType", particleBillboard) RPM_PRESET("spriteSheetMode", particleSheetMode) RPM_PRESET("randomFlipAxis", particleFlip)
#undef RPM_PRESET
  RPM_OPT("rtx.effectLightIntensity", effectLight) RPM_OPT("rtx.effectLightRadius", effectLightRadius) RPM_OPT("rtx.effectLightColor", effectLightColor) RPM_OPT("rtx.effectLightPlasmaBall", effectLightPlasma)
  RPM_OPT("rtx.frameRateLimit", pacing.frameRateLimit) RPM_OPT("rtx.reflexMode", pacing.lowLatency) RPM_OPT("rtx.frameGenerationType", pacing.frameGeneration)
  RPM_OPT("rtx.sharc.indirectFromCache", lightCache) RPM_OPT("rtx.sharc.gridScale", cacheGrid) RPM_OPT("rtx.sharc.accumulationFrames", cacheFrames) RPM_OPT("rtx.sharc.staleFrames", cacheForgets) RPM_OPT("rtx.sharc.minSampleCount", cacheFewest)
  RPM_OPT("rtx.debugView.composite.compositeViewIdx", debug.composite) RPM_OPT("rtx.debugView.displayType", debug.display) RPM_OPT("rtx.debugView.pseudoColorMode", debug.pseudo) RPM_OPT("rtx.debugView.minValue", debug.low)
  RPM_OPT("rtx.debugView.maxValue", debug.high) RPM_OPT("rtx.debugView.evMinValue", debug.evLow) RPM_OPT("rtx.debugView.evMaxValue", debug.evHigh) RPM_OPT("rtx.debugView.enableGammaCorrection", debug.gamma)
  RPM_OPT("rtx.debugView.enableInputQuantization", debug.quantize) RPM_OPT("rtx.debugView.inverseQuantizationStepSize", debug.steps) RPM_OPT("rtx.debugView.overlayOnTopOfRenderOutput", debug.overlay)
  RPM_OPT("rtx.debugView.overlayOpacity", debug.opacity) RPM_OPT("rtx.debugView.accumulation.enable", debug.collect) RPM_OPT("rtx.debugView.accumulation.numberOfFramesToAccumulate", debug.frames)
  RPM_OPT("rtx.debugView.accumulation.blendMode", debug.blend) RPM_OPT("rtx.debugView.accumulation.resetOnCameraTransformChange", debug.resetOnMove)
  RPM_OPT("rtx.dof.dofEnable", lens.on) RPM_OPT("rtx.dof.autoFocusEnable", lens.autoFocus) RPM_OPT("rtx.dof.excludeViewModel", lens.keepViewModel) RPM_OPT("rtx.dof.focusDistance", lens.focusDistance)
  RPM_OPT("rtx.dof.focalLength", lens.focalLength) RPM_OPT("rtx.dof.fNumber", lens.fNumber) RPM_OPT("rtx.dof.maxBlurRadius", lens.mostBlur) RPM_OPT("rtx.dof.bokehMinIntensity", lens.middle)
  RPM_OPT("rtx.dof.autoFocusPointX", lens.focusX) RPM_OPT("rtx.dof.autoFocusPointY", lens.focusY) RPM_OPT("rtx.dof.autoFocusRegionRadius", lens.focusRadius) RPM_OPT("rtx.dof.autoFocusOffset", lens.focusOffset)
  RPM_OPT("rtx.dof.autoFocusTau", lens.focusSeconds) RPM_OPT("rtx.dof.autoFocusFarTauScale", lens.farSeconds) RPM_OPT("rtx.dof.autoFocusDeadZone", lens.deadZone)
  RPM_OPT("rtx.tonemap.gradePreset", grade) RPM_OPT("rtx.tonemap.gradePresetDirectory", gradeFolder) RPM_OPT("rtx.tonemap.gradeBlendSeconds", gradeBlendSeconds)
  RPM_OPT("rtx.underwater.enable", underwater) RPM_OPT("rtx.underwater.surfaceHeight", waterHeight) RPM_OPT("rtx.underwater.unitsPerMeter", unitsPerMeter) RPM_OPT("rtx.underwater.causticStrength", causticStrength)
  RPM_OPT("rtx.underwater.causticScale", causticScale) RPM_OPT("rtx.underwater.causticSpeed", causticSpeed) RPM_OPT("rtx.underwater.sunScale", waterSun) RPM_OPT("rtx.underwater.murkAbsorption", murk)
  RPM_OPT("rtx.translucentMaterial.animatedWaterEnable", waves) RPM_OPT("rtx.translucentMaterial.normalIntensity", waveStrength) RPM_OPT("rtx.translucentMaterial.animatedWaterSecondaryNormalScale", waveScale)
  RPM_OPT("rtx.translucentMaterial.animatedWaterPrimaryNormalMotion", waveMotion)
  RPM_OPT("rtx.opaqueMaterial.normalIntensity", normalIntensity) RPM_OPT("rtx.legacyMaterial.specularLevel", specularLevel) RPM_OPT("rtx.legacyMaterial.fresnelGrazing", fresnelGrazing)
  RPM_OPT("rtx.legacyMaterial.roughnessConstant", legacyRoughness) RPM_OPT("rtx.legacyMaterial.metallicConstant", legacyMetallic) RPM_OPT("rtx.legacyMaterial.opacityConstant", legacyOpacity)
  RPM_OPT("rtx.legacyMaterial.albedoConstant", legacyColor) RPM_OPT("rtx.legacyMaterial.useAlbedoTextureIfPresent", legacyTextures) RPM_OPT("rtx.legacyMaterial.ignoreAlphaChannel", legacyNoAlpha)
  RPM_OPT("rtx.legacyMaterial.enableEmissive", legacyEmits) RPM_OPT("rtx.legacyMaterial.emissiveIntensity", legacyEmissive) RPM_OPT("rtx.legacyMaterial.emissiveColorConstant", legacyEmissiveColor)
  RPM_OPT("rtx.hexTiling.enable", hexTiling) RPM_OPT("rtx.hexTiling.blendSharpness", hexSharpness)
  RPM_OPT("rtx.eye.irisRadius", irisRadius) RPM_OPT("rtx.eye.irisDepth", irisDepth) RPM_OPT("rtx.eye.eyeWhitesAlbedoScale", eyeWhite) RPM_OPT("rtx.eye.baseReflectivity", eyeReflects)
  RPM_OPT("rtx.viewModel.enable", viewModel) RPM_OPT("rtx.viewModel.scale", viewModelScale) RPM_OPT("rtx.playerModel.enableInPrimarySpace", playerInPicture) RPM_OPT("rtx.playerModel.enablePrimaryShadows", playerShadows)
  RPM_OPT("rtx.ignoreGameDirectionalLights", noGameSuns) RPM_OPT("rtx.ignoreGamePointLights", noGameLamps) RPM_OPT("rtx.lightConversionIntensityFactor", gameLights)
  RPM_OPT("rtx.lights.enableDebugMode", lightView.on) RPM_OPT("rtx.lights.debugShowSphereLights", lightView.spheres) RPM_OPT("rtx.lights.debugShowSpotLights", lightView.spots) RPM_OPT("rtx.lights.debugShowRectLights", lightView.rects)
  RPM_OPT("rtx.lights.debugShowDiskLights", lightView.disks) RPM_OPT("rtx.lights.debugShowCones", lightView.cones) RPM_OPT("rtx.lights.debugShowDistantAndDome", lightView.distant) RPM_OPT("rtx.lights.debugShowRange", lightView.range)
  RPM_OPT("rtx.lights.debugMaxLights", lightView.most) RPM_OPT("rtx.lights.debugMaxDrawDistance", lightView.farthest) RPM_OPT("rtx.lights.debugRangeThreshold", lightView.rangeThreshold)
  RPM_OPT("rtx.glow.threshold", glowThreshold) RPM_OPT("rtx.glow.softness", glowSoftness) RPM_OPT("rtx.glow.intensity", glowIntensity) RPM_OPT("rtx.glow.exponent", glowExponent) RPM_OPT("rtx.glow.warmth", glowWarmth)
  RPM_OPT("rtx.particleSoftnessFactor", particleSoftness) RPM_OPT("rtx.dust.enable", dust) RPM_OPT("rtx.dust.numberOfParticles", dustMost) RPM_OPT("rtx.dust.timeScale", dustTimeScale) RPM_OPT("rtx.dust.minSpawnDistance", dustNearest) RPM_OPT("rtx.dust.maxSpawnDistance", dustFarthest)
  RPM_OPT("rtx.dust.minParticleLife", dustMinLife) RPM_OPT("rtx.dust.maxParticleLife", dustMaxLife) RPM_OPT("rtx.dust.minParticleSize", dustMinSize) RPM_OPT("rtx.dust.maxParticleSize", dustMaxSize) RPM_OPT("rtx.dust.opacity", dustOpacity) RPM_OPT("rtx.dust.gravityForce", dustGravity)
  RPM_OPT("rtx.dust.maxSpeed", dustTopSpeed) RPM_OPT("rtx.dust.useTurbulence", dustTurbulence) RPM_OPT("rtx.dust.turbulenceAmplitude", dustTurbulenceForce) RPM_OPT("rtx.dust.turbulenceFrequency", dustTurbulenceFrequency) RPM_OPT("rtx.dust.rotationSpeed", dustRotation)
  RPM_OPT("rtx.fallbackLightType", fallbackLightType) RPM_OPT("rtx.fallbackLightRadius", fallbackLightRadius) RPM_OPT("rtx.fallbackLightPositionOffset", fallbackLightOffset) RPM_OPT("rtx.enableFallbackLightShaping", fallbackLightShaping) RPM_OPT("rtx.enableFallbackLightViewPrimaryAxis", fallbackLightAhead)
  RPM_OPT("rtx.fallbackLightPrimaryAxis", fallbackLightAxis) RPM_OPT("rtx.fallbackLightConeAngle", fallbackLightCone) RPM_OPT("rtx.fallbackLightConeSoftness", fallbackLightConeSoftness) RPM_OPT("rtx.fallbackLightFocusExponent", fallbackLightFocus) RPM_OPT("rtx.fallbackLightVolumetricRadianceScale", fallbackLightInFog)
  RPM_OPT("rtx.volumetrics.enable", fog) RPM_OPT("rtx.volumetrics.transmittanceColor", fogColor) RPM_OPT("rtx.volumetrics.transmittanceMeasurementDistanceMeters", fogDistance) RPM_OPT("rtx.volumetrics.singleScatteringAlbedo", fogAlbedo) RPM_OPT("rtx.volumetrics.anisotropy", fogAnisotropy)
  RPM_OPT("rtx.volumetrics.froxelMaxDistanceMeters", fogReach) RPM_OPT("rtx.volumetrics.froxelDepthSliceDistributionExponent", fogSliceExponent) RPM_OPT("rtx.volumetrics.maxAccumulationFrames", fogFrames) RPM_OPT("rtx.volumetrics.fogSunVisibilityGain", fogSun)
  RPM_OPT("rtx.volumetrics.enableAtmosphere", fogAtmosphere) RPM_OPT("rtx.volumetrics.atmosphereHeightMeters", fogHeight) RPM_OPT("rtx.volumetrics.atmosphereInverted", fogInverted) RPM_OPT("rtx.volumetrics.enableHeterogeneousFog", fogUneven)
  RPM_OPT("rtx.volumetrics.noiseFieldInitialFrequencyPerMeter", fogFrequency) RPM_OPT("rtx.volumetrics.noiseFieldLacunarity", fogLacunarity) RPM_OPT("rtx.volumetrics.noiseFieldGain", fogGain) RPM_OPT("rtx.volumetrics.noiseFieldOctaves", fogOctaves)
  RPM_OPT("rtx.volumetrics.noiseFieldDensityScale", fogDensity) RPM_OPT("rtx.volumetrics.noiseFieldDensityExponent", fogDensityExponent) RPM_OPT("rtx.volumetrics.noiseFieldTimeScale", fogTimeScale)
  RPM_OPT("rtx.initializer.asyncShaderPrewarming", prewarmShaders) RPM_OPT("rtx.initializer.asyncShaderFinalizing", finishPrewarmLater) RPM_OPT("rtx.shader.blockUntilPrewarmed", blockUntilPrewarmed)
  RPM_OPT("rtx.shader.enableAsyncCompilation", asyncCompilation) RPM_OPT("rtx.shader.enableAsyncCompilationUI", compilationNotice) RPM_OPT("rtx.shader.prewarmAllVariants", prewarmAll)
  RPM_OPT("rtx.shader.asyncCompilationThrottleMilliseconds", compilationThrottle) RPM_OPT("rtx.pipelineCache.persist", shaderCache.persist) RPM_OPT("rtx.pipelineCache.keepAcrossBuilds", shaderCache.keepAcrossBuilds)
  RPM_OPT("rtx.pipelineCache.maxSizeMB", shaderCache.maxSizeMb)
  RPM_OPT("rtx.camera.enableFreeCamera", camera.enable) RPM_OPT("rtx.camera.lockFreeCamera", camera.lock) RPM_OPT("rtx.camera.freeCameraPosition", camera.startOffset)
  RPM_OPT("rtx.camera.freeCameraYaw", camera.startYaw) RPM_OPT("rtx.camera.freeCameraPitch", camera.startPitch) RPM_OPT("rtx.freeCameraSpeed", camera.speed)
  RPM_OPT("rtx.freeCameraTurningSpeed", camera.turningSpeed) RPM_OPT("rtx.freeCameraInvertY", camera.invertY) RPM_OPT("rtx.freeCam.followGameCamera", camera.follow)
  RPM_OPT("rtx.freeCam.keepHorizonLevel", camera.keepLevel) RPM_OPT("rtx.freeCam.moveForwardLevel", camera.levelForward) RPM_OPT("rtx.freeCam.movementSmoothing", camera.moveSmoothing)
  RPM_OPT("rtx.freeCam.turnSmoothing", camera.turnSmoothing) RPM_OPT("rtx.freeCam.mouseSensitivity", camera.sensitivity) RPM_OPT("rtx.freeCam.blendBackSeconds", camera.blendBack)
  RPM_OPT("rtx.freeCam.worldUp", camera.worldUp) RPM_OPT("rtx.freeCam.glideSeconds", camera.glideSeconds) RPM_OPT("rtx.freeCam.secondsBetweenKeys", camera.secondsBetweenKeys)
  RPM_OPT("rtx.freeCam.showPathInWorld", camera.showPath) RPM_OPT("rtx.freeCam.folder", camera.folder) RPM_OPT("rtx.freeCam.hideViewModel", hideViewModel)
  RPM_OPT("rtx.freeCam.guideThirds", guideThirds) RPM_OPT("rtx.freeCam.guideCenter", guideCenter) RPM_OPT("rtx.freeCam.guideSafeArea", guideSafeArea) RPM_OPT("rtx.freeCam.guideFrameShape", guideFrameShape)
  RPM_OPT("rtx.shakeCamera", camera.shake) RPM_OPT("rtx.cameraAnimationMode", camera.shakeMode) RPM_OPT("rtx.cameraAnimationAmplitude", camera.shakeAmplitude) RPM_OPT("rtx.cameraShakePeriod", camera.shakePeriod)
  RPM_OPT("rtx.antiCulling.enableWithFreeCamera", cullWithFreeCamera) RPM_OPT("rtx.antiCulling.object.enable", keepObjects)
  RPM_OPT("rtx.antiCulling.object.fovScale", keepFov) RPM_OPT("rtx.antiCulling.object.numObjectsToKeep", keepMost)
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
std::string text(const float (&v)[2]) { return text(v[0]) + ", " + text(v[1]); }
std::string text(const float (&v)[4]) { return text(v[0]) + ", " + text(v[1]) + ", " + text(v[2]) + ", " + text(v[3]); }
std::string text(const float (&v)[3]) { return text(v[0]) + ", " + text(v[1]) + ", " + text(v[2]); }

remixapi_ErrorCode setOption(const std::string& key, const char* v) {
  remixapi_ErrorCode result = OK;
  if (withOption(key, [&](auto& field) { if (!parse(v, field)) result = BAD_ARGS; })) { if (key == "mobile.profiler") profile::enable(g.opt.profiler); return result; }
  // NUMOS owns the list of the sky's own settings.
  if (const numos::SettingInfo* i = numos::findSetting(key); i && !numos::isDeprecated(*i)) return numos::setSetting(g.opt.sky, key, v) ? OK : BAD_ARGS;
  if (key == "mobile.cacheFolder") { NumosSky::setCacheFile(*v ? std::string(v) + "remix_sky.cache" : std::string()); shader_build::setCacheFile(*v ? std::string(v) + "remix_rays.cache" : std::string()); return OK; }
  if (key == "mobile.dataFolders") { g.dataFolders = v; g.modsAsked = false; return OK; }   // where rtx-remix is, "a;b". Captures go to the first one.
  if (key.compare(0, 14, "mobile.camera.") == 0) {
    return g.camera.command(key.substr(14), v) ? OK : BAD_ARGS;
  }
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

void captureState(uint32_t state, const std::string& text);

void destroyAll() {
  g.mods.stop(); if (g.saving) { g.saving.reset(); captureState(3, "Ray tracing ended before the scene was saved."); }
  for (auto& [n, list] : g.modMeshes) for (remixapi_MeshHandle m : list) if (m) { if (g.renderer) g.renderer->destroyMesh(m->gpu); delete m; }
  g.modMeshes.clear(); g.modMaterials.clear(); g.modTextures.clear(); g.modsAsked = false;
  for (auto& [h, e] : g.emitters) if (e->mesh && g.renderer) g.renderer->destroyMesh(e->mesh->gpu);
  if (g.dustMesh && g.renderer) g.renderer->destroyMesh(g.dustMesh->gpu);
  g.dustMesh.reset(); g.dust.clear();
  for (auto& [h, m] : g.meshes) { if (g.renderer) g.renderer->destroyMesh(m->gpu); delete m; }
  for (auto& [h, t] : g.textures) { if (g.renderer) g.renderer->destroyTexture(t->gpu); delete t; }
  for (auto& [h, m] : g.materials) delete m;
  for (auto& [h, l] : g.lights) delete l;
  g.meshes.clear(); g.textures.clear(); g.materials.clear(); g.lights.clear(); g.live.clear(); g.drawn.clear(); g.culled.clear(); g.emitters.clear(); g.paces.clear(); g.particlesCollide = false;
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

uint64_t hashOf(uint32_t number, uint64_t seed) { return XXH3_64bits_withSeed(&number, sizeof(number), seed); }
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

std::shared_ptr<const ParticlePreset> particlesOf(const remixapi_InstanceInfoParticleSystemEXT& s) {
  auto out = std::make_shared<ParticlePreset>();
  ParticlePreset& p = *out;
  auto list = [](const auto& from, auto& to) {
    static_assert(sizeof(to[0]) == sizeof(from.pData[0]), "plain numbers");
    for (uint32_t i = 0; from.pData && i < std::min(from.numberElements, 4096u); ++i) {
      std::memcpy(&to.emplace_back(), &from.pData[i], sizeof(to[0]));
    }
  };
  list(s.minColor, p.minColor); list(s.maxColor, p.maxColor); list(s.minSize, p.minSize); list(s.maxSize, p.maxSize);
  list(s.minRotationSpeed, p.minSpin); list(s.maxRotationSpeed, p.maxSpin); list(s.maxVelocity, p.maxVelocity);
  p.most = int(std::min(s.maxNumParticles, 100000u));
  p.perSecond = s.spawnRatePerSecond;
  p.burstSeconds = s.spawnBurstDuration;
  p.fromMotion = s.initialVelocityFromMotion;
  p.fromNormal = s.initialVelocityFromNormal;
  p.coneDegrees = s.initialVelocityConeAngleDegrees;
  p.rotationDegrees = s.initialRotationDeviationDegrees;
  p.minLife = s.minTimeToLive;
  p.maxLife = s.maxTimeToLive;
  p.gravity = s.gravityForce;
  p.drag = s.dragCoefficient;
  p.attractor[0] = s.attractorPosition.x; p.attractor[1] = s.attractorPosition.y; p.attractor[2] = s.attractorPosition.z;
  p.attractorRadius = s.attractorRadius;
  p.attractorForce = s.attractorForce;
  p.restricted[0] = s.restrictVelocityX; p.restricted[1] = s.restrictVelocityY; p.restricted[2] = s.restrictVelocityZ;
  p.collides = s.enableCollisionDetection;
  p.restitution = s.collisionRestitution;
  p.thickness = s.collisionThickness;
  p.collision = s.collisionMode;
  p.turbulent = s.useTurbulence;
  p.turbulenceForce = s.turbulenceForce;
  p.turbulenceFrequency = s.turbulenceFrequency;
  p.aligned = s.alignParticlesToVelocity;
  p.trail = s.enableMotionTrail;
  p.trailLength = s.motionTrailMultiplier;
  p.spawnTexcoords = s.useSpawnTexcoords;
  p.hideEmitter = s.hideEmitter;
  p.billboard = s.billboardType;
  p.sheetMode = s.spriteSheetMode;
  p.flip = s.randomFlipAxis;
  return out;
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
  if (auto* p = find<remixapi_InstanceInfoParticleSystemEXT>(info->pNext, REMIXAPI_STRUCT_TYPE_INSTANCE_INFO_PARTICLE_SYSTEM_EXT)) d.particles = particlesOf(*p);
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
  for (auto& [n, list] : g.modMeshes) for (remixapi_MeshHandle m : list) if (m) { g.renderer->destroyMesh(m->gpu); delete m; }
  for (auto& [file, hash] : g.modTextures) if (auto t = g.textures.find(hash); t != g.textures.end()) { g.renderer->destroyTexture(t->second->gpu); g.live.erase(t->second); delete t->second; g.textures.erase(t); }
  g.modMeshes.clear(); g.modMaterials.clear(); g.modTextures.clear(); g.havePrev = false; g.modBytes = 0; g.modMemoryFull = false;
  std::vector<std::string> folders; for (const std::string& f : dataFolders()) folders.push_back(f + "/rtx-remix/mods");
  g.mods.load(folders, uint32_t(std::clamp(g.opt.replacementTextureSize, 16, 4096)));
}

// The texture of a mod's file, or 0 while it is not there yet.
uint64_t modTexture(const std::string& file, int64_t& budget) {
  if (file.empty()) return 0;
  if (auto t = g.modTextures.find(file); t != g.modTextures.end()) return t->second;
  if (budget <= 0) return 0;
  bool failed; const auto picture = g.mods.picture(file, failed); if (failed) { logf("replacement texture missing or not readable: %s", file.c_str()); return g.modTextures[file] = 0; } if (!picture) return 0;
  // What does not fit into the memory for replacements keeps the game's look.
  if (g.modBytes + picture->rgba.size() > size_t(std::max(g.opt.replacementMemoryMb, 16)) << 20) {
    if (!std::exchange(g.modMemoryFull, true)) logf("the replacements need more memory than mobile.replacementMemoryMB allows. Some keep the look of the game");
    g.mods.forget(file);
    return g.modTextures[file] = 0;
  }
  budget -= int64_t(picture->rgba.size());
  g.modBytes += picture->rgba.size() * 4 / 3;
  Texture* t = g.renderer->createTexture(picture->width, picture->height, 1, VK_FORMAT_R8G8B8A8_UNORM, picture->rgba.data(), picture->rgba.size()); if (!t) return g.modTextures[file] = 0;
  const uint64_t hash = XXH3_64bits_withSeed(file.data(), file.size(), 0x6d6f64ull) | 1; auto* h = new remixapi_TextureHandle_T{ hash, t, false }; g.textures[hash] = h; g.live.insert(h); g.mods.forget(file); return g.modTextures[file] = hash;
}

// Lays a mod's material over the game's. Until its textures have been loaded, the game's stay.
void applyMod(remixapi_MaterialHandle_T& m, const usd::Material& mod, int64_t& budget) {
  if (const uint64_t t = modTexture(mod.color, budget)) { m.albedoTex = t; } else if (mod.color.empty() && mod.hasColor) { m.albedoTex = 0; std::memcpy(m.albedo, mod.albedo, 16); std::fill(m.tint, m.tint + 3, 1.0f); }
  m.normalTex = modTexture(mod.normal, budget); m.roughnessTex = modTexture(mod.roughness, budget); m.metallicTex = modTexture(mod.metal, budget); m.roughness = mod.roughnessValue; m.metallic = mod.metalValue;
  if (mod.emits) { m.emissiveTex = modTexture(mod.glow, budget); std::memcpy(m.emissive, mod.glowColor, 12); m.emissiveIntensity = mod.glow.empty() || m.emissiveTex ? mod.glowStrength : 0; }
}

// Puts the mods' meshes in the place of the game's.
void replaceMeshes(const usd::Found& found, std::vector<GpuLight>& lights) {
  int64_t vertexBudget = 200000;                                       // for the new meshes of one frame
  std::vector<DrawnInstance> out; out.reserve(g.drawn.size());
  while (g.modMaterials.size() < found.all.size()) { g.modMaterials.push_back(std::make_unique<remixapi_MaterialHandle_T>()); auto& m = *g.modMaterials.back(); m.mod = int(g.modMaterials.size()) - 1; m.hash = 0x6d6f640000000000ull | uint64_t(m.mod); }
  for (const DrawnInstance& d : g.drawn) {
    auto it = found.meshes.find(d.mesh->name); if (it == found.meshes.end() || d.mesh->posed) { out.push_back(d); continue; } const usd::Replacement& r = it->second;
    if (r.keepOriginal || !g.opt.replaceMeshes) { out.push_back(d); if (r.particles) out.back().particles = r.particles; }
    if (g.opt.replaceMeshes && !r.meshes.empty()) {
      // The game's own mesh stays until every part is there. Large ones take turns.
      const auto made = g.modMeshes.try_emplace(it->first).first;
      while (made->second.size() < r.meshes.size() && vertexBudget > 0) {
        const usd::Mesh& m = r.meshes[made->second.size()];
        std::vector<Vertex> vertices;
        vertices.reserve(m.vertices.size());
        for (const usd::Vertex& v : m.vertices) vertices.push_back({ { v.position[0], v.position[1], v.position[2] }, v.normal[0] || v.normal[1] || v.normal[2] ? packNormal(v.normal) : 0, { v.uv[0], v.uv[1] }, v.color, 0 });
        const uint32_t vertexCount = uint32_t(vertices.size()), indexCount = uint32_t(m.indices.size());
        vertexBudget -= int64_t(vertexCount) + indexCount / 4 + 1;
        Mesh* gpu = g.renderer->createMesh(vertices, m.indices, { { 0, vertexCount, 0, indexCount } });
        auto* h = gpu ? new remixapi_MeshHandle_T{ 0, gpu, { nullptr }, {}, {}, 0, 0 } : nullptr;
        if (h) {
          h->hash = uint64_t(m.material + 1) | (m.doubleSided ? 1ull << 32 : 0);
          h->particles = m.particles;
        }
        made->second.push_back(h);
      }
      const bool whole = made->second.size() == r.meshes.size() && std::all_of(made->second.begin(), made->second.end(), [](remixapi_MeshHandle h) { return !h || h->gpu->ready; });
      if (!whole) {
        if (!r.keepOriginal) out.push_back(d);
        continue;
      }
      for (remixapi_MeshHandle h : made->second) { if (!h) continue; DrawnInstance n = d; n.mesh = h; const int material = int(h->hash & 0xffffffffu) - 1; n.doubleSided = h->hash >> 32; if (material >= 0) { n.overrideMaterial = g.modMaterials[size_t(material)].get(); n.hasBlend = false; } else if (!n.overrideMaterial) n.overrideMaterial = d.mesh->materials.empty() ? nullptr : d.mesh->materials[0]; if (r.particles && !h->particles) n.particles = r.particles; out.push_back(n); }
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
  g.captureWanted = false;
  const auto folders = dataFolders();
  if (folders.empty()) { captureState(3, "No folder is set to save to."); return; }
  auto c = std::make_shared<usd::Capture>();
  c->zUp = g.opt.zUp;
  c->metersPerUnit = std::strtod(std::to_string(0.01 / double(std::max(g.opt.sceneScale, 1e-6f))).c_str(), nullptr);
  c->game = g.game;
  c->settings = { "rtx.sceneScale = " + text(g.opt.sceneScale), std::string("rtx.zUp = ") + text(g.opt.zUp) };
  invertAffine(&g.view[0][0], c->cameraToWorld);
  if (g.proj[2][3] > 0) {                                              // USD's cameras look along -Z
    for (int k = 8; k < 11; ++k) c->cameraToWorld[k] = -c->cameraToWorld[k];
  }
  c->fieldOfView = 2 * std::atan(std::fabs(1 / g.proj[1][1]));
  c->aspect = std::fabs(g.proj[1][1] / g.proj[0][0]);
  const std::string to = folders[0] + "/rtx-remix/captures";
  auto saving = std::make_unique<SceneExport>(*g.renderer, c, to);

  static const remixapi_MaterialHandle_T kPlain;
  for (const DrawnInstance& d : g.drawn) {
    if (!d.mesh->gpu->ready || d.particle) continue;
    const remixapi_MaterialHandle_T* m = d.overrideMaterial ? d.overrideMaterial : !d.mesh->materials.empty() && alive(d.mesh->materials[0]) ? d.mesh->materials[0] : &kPlain;
    const uint64_t look = m->albedoTex ? m->albedoTex : m->hash;
    if (tagged("rtx.ignoreTextures", m->albedoTex) || tagged("rtx.uiTextures", m->albedoTex)) continue;
    if (auto [l, fresh] = c->looks.try_emplace(look); fresh) {
      usd::Capture::Look& o = l->second;
      std::memcpy(o.color, m->albedo, 16);
      for (int k = 0; k < 3; ++k) o.color[k] *= std::pow(std::max(m->tint[k], 0.0f), 2.2f);
      o.roughness = m->roughness;
      o.metal = m->metallic;
      o.smooth = m->filterMode != 0;
      o.repeatU = m->wrapU == 1;
      o.repeatV = m->wrapV == 1;
      o.holes = d.hasBlend && (d.blend.alphaTestEnabled || d.blend.alphaBlendEnabled);
      if (auto t = g.textures.find(m->albedoTex); t != g.textures.end()) {
        o.texture = look;
        saving->addTexture(look, t->second->gpu);
      }
    }
    if (auto [s, fresh] = c->meshes.try_emplace(d.mesh->name); fresh) {
      s->second.look = look;
      s->second.doubleSided = d.doubleSided;
      for (const dxvk::RemixCategoryEntry& e : dxvk::kRemixCategoryEntries) {
        if (tagged(e.optionName, m->albedoTex)) s->second.categories.push_back(e.attr);
      }
      saving->addMesh(d.mesh->name, d.mesh->gpu);
    }
    usd::Capture::Item i;
    i.mesh = d.mesh->name;
    i.look = look;
    std::memcpy(i.transform, d.transform, sizeof(i.transform));
    i.sky = (d.category & REMIXAPI_INSTANCE_CATEGORY_BIT_SKY) || tagged("rtx.skyBoxTextures", m->albedoTex);
    c->items.push_back(i);
  }
  // Those of the last frame, with the ones that the game gives its shaders. Such a light has no name, so its values make one.
  for (const GpuLight& x : g.shownLights) {
    const bool distant = x.radianceType[3] == 3;
    if (!std::memcmp(x.radianceType, g.opt.fallbackLightRadiance, 12)) continue;
    usd::Capture::Lamp o;
    o.name = XXH3_64bits(&x, sizeof(x));
    for (auto& [h, l] : g.lights) if (!std::memcmp(&l->light, &x, sizeof(x))) o.name = l->hash;
    o.distant = distant;
    o.angle = distant ? std::acos(std::clamp(x.dir[3], -1.0f, 1.0f)) * 114.591559f : 0;
    std::memcpy(o.light.radiance, x.radianceType, 12);
    std::memcpy(o.light.position, x.posRadius, 12);
    std::memcpy(o.light.direction, x.dir, 12);
    std::memcpy(o.light.xAxis, x.xAxis, 12);
    std::memcpy(o.light.yAxis, x.yAxis, 12);
    if (!distant && x.shapeDir[3] > -1) {
      std::memcpy(o.light.direction, x.shapeDir, 12);
      o.light.coneCosine = x.shapeDir[3];
      o.light.coneSoftness = x.dir[3];
    }
    const int kind = int(x.radianceType[3]);
    o.light.shape = kind == 1 ? usd::Light::Rect : kind == 2 ? usd::Light::Disk : usd::Light::Sphere;
    o.light.size[0] = kind == 0 ? x.posRadius[3] : kind == 1 ? x.xAxis[3] * 2 : x.xAxis[3];
    o.light.size[1] = kind == 1 ? x.yAxis[3] * 2 : x.yAxis[3];
    c->lights.push_back(o);
  }
  if (const auto* pixels = static_cast<const uint32_t*>(g.renderer->framePixels())) {   // the last picture, a good deal smaller
    const uint32_t w = g.renderer->frameWidth(), h = g.renderer->frameHeight(), step = std::max(std::max(w, h) / 384, 1u);
    usd::Image& small = c->thumbnail;
    small.width = w / step;
    small.height = h / step;
    small.rgba.resize(size_t(small.width) * small.height * 4);
    for (uint32_t y = 0; y < small.height; ++y) {
      for (uint32_t k = 0; k < small.width; ++k) {
        std::memcpy(&small.rgba[(size_t(y) * small.width + k) * 4], &pixels[size_t(y) * step * w + k * step], 4);
      }
    }
  }
  if (c->items.empty()) { captureState(3, "The game drew no 3D scene in this frame."); return; }
  {
    std::lock_guard<std::mutex> l(g.captureLock);
    g.capture.state = 1;
    g.capture.meshes = uint32_t(c->meshes.size());
    g.capture.materials = uint32_t(c->looks.size());
    g.capture.textures = saving->total() - g.capture.meshes;
    g.capture.instances = uint32_t(c->items.size());
    std::snprintf(g.capture.folder, sizeof(g.capture.folder), "%s", to.c_str());
  }
  g.saving = std::move(saving);
}

// The part of an export that belongs to this frame.
void goOnSaving() {
  if (!g.saving) {
    return;
  }
  if (!g.saving->step()) {
    captureState(1, std::to_string(g.saving->done()) + " of " + std::to_string(g.saving->total()));
    return;
  }
  const std::string path = g.saving->path(), error = g.saving->error();
  g.saving.reset();
  captureState(path.empty() ? 3 : 2, path.empty() ? error : path.substr(path.find_last_of('/') + 1));
  logf("capture: %s", path.empty() ? error.c_str() : path.c_str());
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
// The upscalers of GSR need only a part of the screen's size. They are made for pictures that are enlarged by up to 1.5 in the best quality,
// and a small one has no lines to give away.
float detailSize(float scale) {
  constexpr float kGsrShare = 1 / 1.5f, kGsrLines = 540;
  const Options& o = g.opt; const bool hardware = g.renderer->hardware();
  if (!hardware && !g.detailWithoutPicture && !o.upscaler) return 0;
  const float lines = std::clamp(float(std::min(g.outWidth, g.outHeight)), 1.0f, 1080.0f), qualities[] = { 1 / 3.0f, 0.5f, 0.58f, kGsrShare, std::clamp(kGsrLines / lines, kGsrShare, 1.0f), 1.0f },
    best = o.upscaler >= 2 ? qualities[std::clamp(o.upscalerQuality, 0, 5)] : o.upscaler ? qualities[4] : 1.0f;
  if (o.syncPresent || o.autoResolution <= 0 || (o.autoResolution == 1 && hardware)) return best;
  const float kSizes[] = { 0, std::min(0.5f, best), o.upscaler ? (std::min(0.5f, best) + best) / 2 : 0.7f, best }; const float target = longestTrace();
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

// Objects stay when the game leaves them out because they are not in view: all of them, or those with a marked texture.
// They still cast shadows and show in mirrors. One that is in view and not drawn is really gone.
void keepCulled(const float* gameViewProj) {
  const auto it = g.textureSets.find("rtx.antiCulling.antiCullingTextures");
  const bool marked = it != g.textureSets.end() && !it->second.empty();
  if (!marked && !g.opt.keepObjects) {
    g.culled.clear();
    return;
  }
  float viewProj[16];
  std::memcpy(viewProj, gameViewProj, sizeof(viewProj));
  if (g.opt.keepObjects && g.opt.keepFov > 0) {
    // Half the height of the picture at a distance of one is 1 / proj[1][1], and the angle is what gets the scale.
    const float half = std::atan(1 / std::max(std::fabs(g.proj[1][1]), 1e-3f));
    const float narrower = std::tan(half) / std::tan(std::clamp(half * g.opt.keepFov, 0.01f, 1.55f));
    for (int k = 0; k < 4; ++k) {
      viewProj[k * 4] *= narrower;
      viewProj[k * 4 + 1] *= narrower;
    }
  }
  const size_t most = size_t(std::clamp(g.opt.keepMost, 0, 100000));
  if (g.cameraCut) g.culled.clear();
  for (const DrawnInstance& d : g.drawn) {
    const auto* m = firstMaterial(d); if (!m || d.mesh->posed || d.particle || (d.category & (REMIXAPI_INSTANCE_CATEGORY_BIT_SKY | REMIXAPI_INSTANCE_CATEGORY_BIT_VIEW_MODEL))) continue;
    if (!g.opt.keepObjects && !it->second.count(m->albedoTex)) {
      continue;
    }
    int32_t place[12]; for (int i = 0; i < 12; ++i) place[i] = int32_t(std::lround(std::clamp(double(d.transform[i / 4][i % 4]) * 64, -2e9, 2e9)));
    const uint64_t name = XXH3_64bits_withSeed(place, sizeof(place), d.mesh->hash); if (g.culled.size() < most || g.culled.count(name)) g.culled[name] = { d, g.frame };
  }
  for (auto kept = g.culled.begin(); kept != g.culled.end();) {
    DrawnInstance& d = kept->second.instance; if (kept->second.seen == g.frame) { ++kept; continue; }
    if (g.frame - kept->second.seen > 3600 || (d.overrideMaterial && !alive(d.overrideMaterial)) || isInView(d, viewProj)) { kept = g.culled.erase(kept); continue; }
    std::memcpy(d.previous, d.transform, sizeof(d.previous)); g.drawn.push_back(d); ++kept;
  }
}

// The preset of rtx.particles.globalPreset.*, for what a tag makes an emitter.
ParticlePreset globalParticles() {
  const Options& o = g.opt;
  ParticlePreset p;
  p.most = std::clamp(o.particlesMost, 0, 100000);
  p.perSecond = float(std::max(o.particleRate, 0));
  p.burstSeconds = o.particleBurst;
  p.spawnTexcoords = o.particleTexcoords;
  p.fromMotion = o.particleFromMotion;
  p.fromNormal = o.particleSpeed;
  p.coneDegrees = std::clamp(o.particleCone, 0.0f, 180.0f);
  p.rotationDegrees = o.particleRotation;
  p.minLife = std::min(o.particleMinLife, o.particleMaxLife);
  p.maxLife = o.particleMaxLife;
  auto list = [](const auto& birth, const auto& end) {
    using Element = std::array<float, std::extent_v<std::remove_reference_t<decltype(birth)>>>;
    std::vector<Element> out(2);
    std::copy(std::begin(birth), std::end(birth), out[0].begin());
    std::copy(std::begin(end), std::end(end), out[1].begin());
    return out;
  };
  p.minColor = list(o.particleMinColor, o.particleEndMinColor);
  p.maxColor = list(o.particleMaxColor, o.particleEndMaxColor);
  p.minSize = list(o.particleMinSize, o.particleEndMinSize);
  p.maxSize = list(o.particleMaxSize, o.particleEndMaxSize);
  p.maxVelocity = list(o.particleMaxVelocity, o.particleEndMaxVelocity);
  p.minSpin = { o.particleMinSpin, o.particleEndMinSpin };
  p.maxSpin = { o.particleMaxSpin, o.particleEndMaxSpin };
  p.gravity = o.particleGravity;
  p.drag = std::max(o.particleDrag, 0.0f);
  std::memcpy(p.attractor, o.particleAttractor, sizeof(p.attractor));
  p.attractorRadius = o.particleAttractorRadius;
  p.attractorForce = o.particleAttractorForce;
  p.restricted[0] = o.particleNoX;
  p.restricted[1] = o.particleNoY;
  p.restricted[2] = o.particleNoZ;
  p.collides = o.particleCollides;
  p.restitution = o.particleRestitution;
  p.thickness = o.particleThickness;
  p.collision = o.particleCollision;
  p.turbulent = o.particleTurbulence;
  p.turbulenceForce = o.particleTurbulenceForce;
  p.turbulenceFrequency = o.particleTurbulenceFrequency;
  p.aligned = o.particleAligned;
  p.trail = o.particleTrail;
  p.trailLength = o.particleTrailLength;
  p.billboard = o.particleBillboard;
  p.sheetMode = o.particleSheetMode;
  p.flip = o.particleFlip;
  return p;
}

// The transform to spawn from. An emitter that suddenly is elsewhere, against its own pace, has jumped, and leaves no line of particles behind.
bool hasJumped(uint64_t emitter, const DrawnInstance& d) {
  const Options& o = g.opt;
  State::Pace& pace = g.paces[emitter];
  float gap[3], off = 0, usual = 0, length = 0;
  for (int k = 0; k < 3; ++k) {
    gap[k] = d.transform[k][3] - d.previous[k][3];
    off += (gap[k] - pace.average[k]) * (gap[k] - pace.average[k]);
    usual += pace.average[k] * pace.average[k];
    length += gap[k] * gap[k];
  }
  const bool fresh = !pace.seen || g.frame - pace.seen > 8;
  const float limit = std::max(o.particleJumpFactor, 1.0f) * (std::sqrt(usual) + std::max(o.particleJumpFloor, 0.0f) * o.sceneScale);
  length = std::sqrt(length);
  for (int k = 0; k < 3; ++k) {
    pace.average[k] = fresh ? 0 : pace.average[k] * 0.8f + gap[k] * (length > limit ? limit / length : 1) * 0.2f;
  }
  pace.seen = g.frame;
  return !fresh && std::sqrt(off) > limit;
}

// Draws triangles that exist for one frame, with colors that count in full and an alpha that always blends.
std::unique_ptr<remixapi_MeshHandle_T> drawParticles(const std::vector<ParticleVertex>& corners, const std::vector<uint32_t>& indices, const remixapi_MaterialHandle_T* material) {
  std::vector<Vertex> vertices;
  vertices.reserve(corners.size());
  for (const ParticleVertex& c : corners) {
    vertices.push_back({ { c.place[0], c.place[1], c.place[2] }, 0, { c.uv[0], c.uv[1] }, c.color, 0 });
  }
  Mesh* const gpu = indices.empty() ? nullptr : g.renderer->createMesh(vertices, indices, { { 0, uint32_t(vertices.size()), 0, uint32_t(indices.size()) } });
  if (!gpu) {
    return nullptr;
  }
  g.renderer->buildNow(gpu);
  std::unique_ptr<remixapi_MeshHandle_T> mesh(new remixapi_MeshHandle_T{ 0, gpu, { nullptr }, {}, {}, 0, 0 });
  DrawnInstance d{};
  d.mesh = mesh.get();
  d.category = REMIXAPI_INSTANCE_CATEGORY_BIT_PARTICLE;
  d.doubleSided = d.particle = true;
  d.overrideMaterial = const_cast<remixapi_MaterialHandle>(material);
  for (int k = 0; k < 3; ++k) {
    d.transform[k][k] = d.previous[k][k] = 1;
  }
  d.hasBlend = true;
  d.blend.alphaBlendEnabled = true;
  d.blend.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
  d.blend.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
  g.drawn.push_back(d);
  return mesh;
}

// The dust in the air.
void drawDust(ParticleStep step, const GpuFrame& f) {
  const Options& o = g.opt;
  if (g.dustMesh) {
    g.renderer->destroyMesh(g.dustMesh->gpu);
    g.dustMesh.reset();
  }
  if (!o.dust) {
    g.dust.clear();
    return;
  }
  if (!g.dustMaterial) {
    g.dustMaterial = std::make_unique<remixapi_MaterialHandle_T>();
    g.dustMaterial->useDrawCallAlpha = true;
  }
  DustPreset& p = g.dust.preset;
  p.most = o.dustMost;
  p.nearest = o.dustNearest;
  p.farthest = o.dustFarthest;
  p.reach = o.fogReach * 100;
  p.minLife = o.dustMinLife;
  p.maxLife = o.dustMaxLife;
  p.minSize = o.dustMinSize;
  p.maxSize = o.dustMaxSize;
  p.opacity = std::clamp(o.dustOpacity, 0.0f, 1.0f);
  p.gravity = o.dustGravity;
  p.topSpeed = o.dustTopSpeed;
  p.turbulence = o.dustTurbulence ? o.dustTurbulenceForce : 0;
  p.frequency = o.dustTurbulenceFrequency;
  p.rotation = o.dustRotation;
  const float scale = std::max(o.particleTimeScale, 0.0f);
  step.seconds = scale > 0 ? step.seconds / scale * std::max(o.dustTimeScale, 0.0f) : 0;
  const float tanX = 1 / std::max(std::fabs(f.projXY[0]), 1e-4f), tanY = 1 / std::max(std::fabs(f.projXY[1]), 1e-4f);
  std::vector<ParticleVertex> corners;
  std::vector<uint32_t> indices;
  g.dust.step(step, tanX, tanY);
  g.dust.draw(step, tanY, corners, indices);
  g.dustMesh = drawParticles(corners, indices, g.dustMaterial.get());
}

// Particles rise from what a tag, a category, the Remix API or a mod makes an emitter. All emitters with the same material and preset share one system.
void emitParticles(const usd::Found* found, const GpuFrame& f, const float* viewProj, float seconds) {
  ScopedCpuProfileZoneN("Particles");
  const Options& o = g.opt;
  const auto it = g.textureSets.find("rtx.particleEmitterTextures");
  const bool tags = it != g.textureSets.end() && !it->second.empty();
  std::map<std::pair<const remixapi_MaterialHandle_T*, uint64_t>, std::pair<std::shared_ptr<const ParticlePreset>, std::vector<ParticleSource>>> from;
  std::shared_ptr<const ParticlePreset> global;
  std::vector<bool> hidden(g.drawn.size());
  std::map<uint64_t, uint32_t> times;
  bool anyHidden = false;
  const uint32_t skip = REMIXAPI_INSTANCE_CATEGORY_BIT_IGNORE | REMIXAPI_INSTANCE_CATEGORY_BIT_HIDDEN;
  for (size_t i = 0; o.particles && i < g.drawn.size(); ++i) {
    const DrawnInstance& d = g.drawn[i];
    const uint32_t turn = o.particleJumpGuard ? times[d.mesh->hash]++ : 0;
    if (d.category & skip) {
      continue;
    }
    for (size_t s = 0; s < d.mesh->materials.size() && s < d.mesh->gpu->surfaces.size(); ++s) {
      const remixapi_MaterialHandle_T* m = d.overrideMaterial ? d.overrideMaterial : alive(d.mesh->materials[s]) ? d.mesh->materials[s] : nullptr;
      if (!m) {
        continue;
      }
      std::shared_ptr<const ParticlePreset> preset = d.particles ? d.particles : d.mesh->particles;
      if (!preset && found && o.replaceMaterials) {
        int mod = m->mod;
        if (mod < 0) {
          if (auto r = found->materials.find(m->albedoTex ? m->albedoTex : m->hash); r != found->materials.end()) {
            mod = r->second;
          }
        }
        if (mod >= 0 && size_t(mod) < found->all.size()) {
          preset = found->all[size_t(mod)].particles;
        }
      }
      uint64_t name = preset ? preset->name() : 0;
      if (!preset && ((d.category & REMIXAPI_INSTANCE_CATEGORY_BIT_PARTICLE_EMITTER) || (tags && it->second.count(m->albedoTex)))) {
        if (!global) {
          global = std::make_shared<ParticlePreset>(globalParticles());
        }
        preset = global;
      }
      if (!preset) {
        continue;
      }
      if (preset->hideEmitter) {
        hidden[i] = anyHidden = true;
      }
      auto& to = from[{ m, name }];
      to.first = preset;
      ParticleSource source;
      std::memcpy(source.transform, d.transform, sizeof(source.transform));
      std::memcpy(source.previous, o.particleJumpGuard && hasJumped(hashOf(turn, d.mesh->hash), d) ? d.transform : d.previous, sizeof(source.previous));
      source.triangles = d.mesh->gpu->surfaces[s].indexCount / 3;
      source.triangle = [mesh = d.mesh->gpu, s](uint32_t n, ParticleCorner (&out)[3]) {
        Vertex v[3];
        if (!g.renderer->readTriangle(*mesh, s, n, v)) {
          return false;
        }
        for (int k = 0; k < 3; ++k) {
          std::memcpy(out[k].place, v[k].pos, 12);
          std::memcpy(out[k].uv, v[k].uv, 8);
          out[k].color = v[k].color;
        }
        return true;
      };
      to.second.push_back(std::move(source));
    }
  }
  if (!o.particleJumpGuard) {
    g.paces.clear();
  }

  ParticleStep step;
  step.seconds = std::min(seconds, 0.1f) * std::max(o.particleTimeScale, 0.0f);   // a phone draws too few frames for the desktop's limit of 1/30 s
  g.particleTime += step.seconds;
  step.time = float(std::fmod(g.particleTime, 100000.0));
  step.unit = o.sceneScale;
  std::memcpy(step.up, f.worldUp, sizeof(step.up));
  std::memcpy(step.camToWorld, f.camToWorld, sizeof(step.camToWorld));
  step.forward = f.camera[0];
  std::memcpy(step.viewProj, viewProj, sizeof(step.viewProj));
  step.width = float(g.outWidth);
  step.height = float(g.outHeight);
  step.fewestPixels = o.particleFewestPixels;
  step.seen = g.seen;
  step.seen.data = g.renderer->seenSurfaces(step.seen.width, step.seen.height);
  for (auto& [key, emitters] : from) {
    auto& e = g.emitters[key];
    if (!e) {
      g.random = g.random * 1664525u + 1013904223u;
      e = std::make_unique<State::Emitter>(g.random);
    }
    e->system.preset = *emitters.first;
    e->seen = g.frame;
  }

  // The particles go where the emitters are after the loop above, because hidden ones leave the list here.
  if (anyHidden) {
    size_t to = 0;
    for (size_t i = 0; i < g.drawn.size(); ++i) {
      if (!hidden[i]) {
        if (to != i) {
          g.drawn[to] = std::move(g.drawn[i]);
        }
        ++to;
      }
    }
    g.drawn.resize(to);
  }

  static const std::vector<ParticleSource> none;
  std::vector<ParticleVertex> corners;
  std::vector<uint32_t> indices;
  g.particlesCollide = false;
  g.particleCount = 0;
  for (auto e = g.emitters.begin(); e != g.emitters.end();) {
    State::Emitter& emitter = *e->second;
    if (emitter.mesh) {
      g.renderer->destroyMesh(emitter.mesh->gpu);
      emitter.mesh.reset();
    }
    const auto now = from.find(e->first);
    const auto* const material = e->first.first;
    const bool mods = std::any_of(g.modMaterials.begin(), g.modMaterials.end(), [&](const auto& m) { return m.get() == material; });
    if (o.particles && (mods || alive(material))) {
      emitter.system.step(step, now == from.end() ? none : now->second.second, o.particleSpawning);
    }
    if (!o.particles || !(mods || alive(material)) || (now == from.end() && !emitter.system.count())) {
      e = g.emitters.erase(e);
      continue;
    }
    ++e;
    g.particleCount += uint32_t(emitter.system.count());
    g.particlesCollide |= emitter.system.preset.collides;
    corners.clear();
    indices.clear();
    emitter.system.draw(step, corners, indices);
    emitter.mesh = drawParticles(corners, indices, material);
  }
  drawDust(step, f);
}

// Some drivers let nothing else through while they compile, so the wait screen has to be on the display before that. A few frames may be
// waiting for the display. With the shaders of the last run, there is nothing to wait for.
bool announces() {
  constexpr int kFrames = 4;
  const Options& o = g.opt;
  if (g.prewarm.begun || !g.renderer || !o.enableRaytracing || !o.prewarmShaders || !o.blockUntilPrewarmed || o.syncPresent || !o.asyncCompilation || g.prewarm.announced >= kFrames) {
    return false;
  }
  if (!g.prewarm.announced && (shader_build::setCacheOptions(o.shaderCache), g.renderer->shadersKept())) {
    g.prewarm.announced = kFrames;
    return false;
  }
  return true;
}

// Compiles the shaders that the settings can use before a frame needs them, in the order of rtx_initializer.cpp on the desktop. After a change of a
// setting or a tag, new ones are compiled in the background.
void prewarmShaders() {
  const Options& o = g.opt;
  if (!g.renderer || !o.enableRaytracing || !o.prewarmShaders) {
    return;
  }
  if (announces()) {
    return;
  }
  Renderer::Prewarm wish;
  for (const char* set : { "rtx.animatedWaterTextures", "rtx.hexTilingTextures", "rtx.terrainTextures", "rtx.raytracedRenderTargetTextures", "rtx.eyeTextures" }) {
    const auto it = g.textureSets.find(set);
    wish.tagged |= it != g.textureSets.end() && !it->second.empty();
  }
  wish.fog = o.fog || o.prewarmAll;
  wish.tagged |= wish.fog || o.underwater || o.lightCache || o.prewarmAll || o.materialsFromTextures > 0;
  wish.detail = o.prewarmAll || (o.fullDetail && o.resolutionScale < 0.99f);
  wish.upscaler = o.upscaler == 2 || o.prewarmAll;
  wish.superResolution = o.upscaler == 3 || o.prewarmAll;
  shader_build::setCacheOptions(o.shaderCache);
  const uint32_t cores = std::max(std::thread::hardware_concurrency(), 2u);
  const bool seen = g.renderer->submittedFrame() > 0;                  // a frame was traced already
  shader_build::setThreads(o.blockUntilPrewarmed && !seen ? cores - 1 : std::clamp(cores / 2, 1u, 4u));   // half of them while the game goes on
  const uint32_t before = shader_build::counts().queued;
  const bool wait = o.syncPresent || !o.asyncCompilation || (!g.prewarm.begun && !o.finishPrewarmLater);
  g.renderer->prewarm(wish, wait);
  const uint32_t queued = shader_build::counts().queued - before;
  if (queued && !g.prewarm.running && !seen) {
    g.prewarm.running = true;
    g.prewarm.compiling = false;
    g.prewarm.before = before;
    g.prewarm.since = std::chrono::steady_clock::now();
  } else if (queued && seen) {
    logf("%u shaders are compiled for the new settings", queued);
  }
  g.prewarm.begun = true;
}

// Whether the game has to wait for its shaders behind the wait screen.
bool waitsForShaders() {
  return g.prewarm.running && g.opt.blockUntilPrewarmed && ((g.prewarm.screen && shader_build::counts().pending) || (g.prewarm.compiling && std::chrono::steady_clock::now() - g.prewarm.since >= std::chrono::seconds(1)));
}

std::string gradeFolder() {
  if (!g.opt.gradeFolder.empty() && g.opt.gradeFolder[0] == '/') return g.opt.gradeFolder;
  const auto folders = dataFolders();
  return folders.empty() ? std::string() : folders[0] + "/" + g.opt.gradeFolder;
}

remixapi_ErrorCode renderFrame() {
  ScopedCpuProfileZoneN("Trace the frame");
  const Options& o = g.opt;
  prewarmShaders();
  if (announces() || waitsForShaders() || !g.renderer->ready(o.syncPresent || !o.asyncCompilation)) return OK;   // nothing to show until the shaders are built
  g.renderer->waitIdle();
  g.renderer->buildMeshes(uint32_t(std::max(o.blasTriangles, 1)));
  if (!g.haveCamera || !o.enableRaytracing) return OK;

  const auto now = std::chrono::steady_clock::now(); const float elapsed = g.lastFrame.time_since_epoch().count() ? std::chrono::duration<float>(now - g.lastFrame).count() : 0.0f; g.lastFrame = now;
  if (g.captureWanted && !g.saving) takeCapture();
  goOnSaving();
  if (o.replacements && !g.modsAsked && !g.dataFolders.empty()) loadMods();
  const auto found = o.replacements ? g.mods.found() : nullptr; std::vector<GpuLight> modLights; int64_t textureBudget = 8 << 20;
  if (found && (o.replaceMeshes || o.replaceLights) && !found->meshes.empty()) replaceMeshes(*found, modLights);
  FrameInput in{}; GpuFrame& f = in.frame;
  const bool showsDebug = o.debugView || o.debug.composite;
  const float scale = adaptResolution(resolutionScale()); g.stats.tracedWidth = uint32_t(std::lround(g.outWidth * scale)); g.stats.tracedHeight = uint32_t(std::lround(g.outHeight * scale));
  in.width = std::max(16u, uint32_t(std::lround(g.outWidth * scale))); in.height = std::max(16u, uint32_t(std::lround(g.outHeight * scale)));
  // The game's surfaces in the size of the screen. A picture larger than 1080 lines gains little from more rays, and has to be copied.
  const float largest = std::min(1.0f, 1080.0f / float(std::max(std::min(g.outWidth, g.outHeight), 1u)));
  f.jitter[2] = 1;
  if (const float share = o.fullDetail && scale < 0.99f && !showsDebug ? detailSize(scale) * largest : 0.0f; share > 0) {
    const uint32_t w = uint32_t(std::lround(g.outWidth * share)), h = uint32_t(std::lround(g.outHeight * share));
    if (w > in.width && h > in.height) { in.detailWidth = w; in.detailHeight = h; }
  }
  // Without time for the details, the game's own picture is sharper than what GSR can make of the traced one.
  const bool fromGame = o.fullDetail && !in.detailWidth && scale < 0.99f && g.gamePicture && !g.camera.flying();
  in.superResolution = o.upscaler == 3 && !showsDebug && g.renderer->superResolutionReady(o.syncPresent);
  if ((in.superResolution || (o.upscaler == 2 && !showsDebug && g.renderer->upscalerReady(o.syncPresent))) && !fromGame) {
    const float shortSide = float(std::max(std::min(g.outWidth, g.outHeight), 1u));
    // A picture with more lines than the screen is made smaller when it is shown, which smooths its edges once more.
    const float larger_ = in.superResolution && o.superResolutionLines > 0 ? std::clamp(float(o.superResolutionLines), 480.0f, 2160.0f) / shortSide : largest;
    in.largeWidth = std::max(uint32_t(std::lround(g.outWidth * std::min(larger_, 2.0f))), in.width);
    in.largeHeight = std::max(uint32_t(std::lround(g.outHeight * std::min(larger_, 2.0f))), in.height);
    in.sharpness = std::clamp(o.superResolutionSharpness, 0.0f, 1.0f);
    // Halton's sequence, longer the more pixels of the screen one traced pixel has to fill.
    const float larger = float(in.largeWidth) / float(in.detailWidth ? in.detailWidth : in.width);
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
    if (in.superResolution) {
      // Textures are read as finely as in a picture of 2160 lines. What does not fit into a pixel evens out over the frames.
      const float finer = std::max(2160.0f / float(std::min(in.largeWidth, in.largeHeight)), 1.0f);
      f.large[3] = uint32_t(std::lround(float(in.largeHeight) * finer));
      f.jitter[2] /= finer;
    }
    f.jitter[3] = 0.05f;
  }
  in.denoisePasses = uint32_t(std::clamp(o.denoisePasses, 0, 5)); in.sync = o.syncPresent;
  if (!invertAffine(&g.view[0][0], f.camToWorld)) return BAD_ARGS;
  // The game culls what its own camera does not see, so that camera also decides what is kept.
  float viewProj[16], gameViewProj[16], view[4][4], proj[4][4];
  mul(&g.view[0][0], &g.proj[0][0], gameViewProj);
  std::memcpy(view, g.view, sizeof(view));
  std::memcpy(proj, g.proj, sizeof(proj));
  const FreeCamera::View free = g.camera.update(o.camera, { f.camToWorld, g.proj[2][3] > 0, 2 * std::atan(std::fabs(g.proj[2][3] / g.proj[1][1])), o.zUp, o.sceneScale, g.dataFolders.substr(0, g.dataFolders.find(';')) }, double(elapsed));
  if (free.active) {
    std::memcpy(f.camToWorld, free.camToWorld, sizeof(f.camToWorld));
    if (!invertAffine(f.camToWorld, &view[0][0])) return BAD_ARGS;
    for (int k = 0; k < 4; ++k) {
      proj[k][0] *= free.projectionScale;
      proj[k][1] *= free.projectionScale;
    }
  }
  mul(&view[0][0], &proj[0][0], viewProj);
  std::memcpy(f.prevViewProj, g.havePrev ? g.prevViewProj : viewProj, sizeof(viewProj));
  in.still = g.havePrev && !std::memcmp(g.prevViewProj, viewProj, sizeof(viewProj));
  std::memcpy(g.prevViewProj, viewProj, sizeof(viewProj));
  f.projXY[0] = proj[0][0]; f.projXY[1] = proj[1][1]; f.projXY[2] = proj[2][0]; f.projXY[3] = proj[2][1];
  f.camera[0] = proj[2][3] > 0 ? 1.0f : -1.0f; f.camera[1] = std::fabs(1.0f / proj[1][1]) / float(in.height);
  if (std::fabs(std::fabs(proj[2][3]) - 1) > 1e-4f) for (float& p : f.projXY) p /= std::fabs(proj[2][3]);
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
  f.modes[1] = uint32_t(std::max(o.debugView, 0));
  if (showsDebug) {
    const DebugDisplay& v = o.debug;
    const uint32_t group[4] = { uint32_t(std::clamp(v.composite, 0, 2)), uint32_t(std::clamp(v.display, 0, 3)), uint32_t(std::clamp(v.pseudo, 0, 5)), v.gamma ? 1u : 0u };
    std::memcpy(f.debug, group, sizeof(group));
    four(f.debugRange, v.low, v.high, float(v.evLow), float(v.evHigh));
    // Each of the two outputs collects half of the frames.
    four(f.debugMore, v.overlay ? std::clamp(v.opacity, 0.0f, 1.0f) : 0, v.quantize ? std::max(v.steps, 1.0f) : 0, v.collect ? float(std::max(v.frames / 2, 1)) : 0, float(std::clamp(v.blend, 0, 2)));
    in.debugFresh = o.debugView != g.shownDebug || (v.resetOnMove && !in.still);
  }
  g.shownDebug = o.debugView;
  f.modes[2] = uint32_t(std::clamp(o.minBounces, 0, 15)); f.modes[3] = in.height / 4 * uint32_t(1u << std::clamp(o.bloomSteps, 1, 8)) / 64 / 4 + 2;
  in.numos = o.skyMode == 1 && g.care < 2; in.care = g.care;
  if (in.numos) {
    SkyInput& s = in.sky; s.rightHanded = f.camera[0] < 0; s.zUp = o.zUp; s.unitsPerMeter = 100 * std::max(o.sceneScale, 1e-6f); s.deltaSeconds = std::min(elapsed, 0.25f);
    s.outputWidth = g.outWidth; s.outputHeight = g.outHeight; s.settings = o.sky; s.weather = o.weather; s.weatherSeconds = o.weatherSeconds; s.lightningStrike = std::exchange(g.lightning, false);
    std::memcpy(s.view, view, sizeof(s.view));
    // The game's own near and far plane say nothing about the sky.
    const float zn = 0.1f * s.unitsPerMeter, zf = 1e5f * s.unitsPerMeter, side = f.camera[0]; std::memset(s.projection, 0, sizeof(s.projection));
    s.projection[0] = f.projXY[0]; s.projection[5] = f.projXY[1]; s.projection[8] = f.projXY[2]; s.projection[9] = f.projXY[3]; s.projection[10] = side * zf / (zf - zn); s.projection[11] = side; s.projection[14] = -zn * zf / (zf - zn);
    for (auto& [h, l] : g.lights) if (!l->distant && l->light.radianceType[3] < 0.5f) {
      const GpuLight& a = l->light; numos::LocalLight b; b.position = { a.posRadius[0], a.posRadius[1], a.posRadius[2] }; b.radiance = { a.radianceType[0], a.radianceType[1], a.radianceType[2] }; b.radius = a.posRadius[3];
      if (a.shapeDir[3] > -1) { b.shaped = true; b.shapingDirection = { a.shapeDir[0], a.shapeDir[1], a.shapeDir[2] }; b.cosConeAngle = a.shapeDir[3]; b.coneSoftness = a.dir[3]; }
      s.lights.push_back(b);
    }
  }
  four(f.lamps, std::clamp(o.glowThreshold, 0.0f, 1.0f), o.glowSoftness, std::max(o.glowIntensity, 0.0f), std::max(o.glowExponent, 0.0f));
  four(f.lampsMore, std::clamp(o.glowWarmth, 0.0f, 1.0f), std::clamp(o.particleSoftness, 0.0f, 1.0f), std::clamp(o.materialsFromTextures, 0.0f, 1.0f), 0);
  in.tagged |= o.materialsFromTextures > 0;
  // Depth of field. A free camera with a focus of its own takes the place of the game's lens.
  const CameraStatus flying = g.camera.status();
  LensOptions lens = o.lens;
  if (free.active && flying.ownFocus) {
    lens.on = true;
    lens.autoFocus = false;
    lens.focusDistance = flying.focusMeters * 100 * o.sceneScale;
    lens.focalLength = 12 / std::tan(std::max(free.shownFieldOfView, 0.01f) / 2);
    lens.fNumber = flying.fNumber;
  }
  if (lens.on) {
    SeenSurfaces seen;
    if (lens.autoFocus) {
      seen.data = g.renderer->seenSurfaces(seen.width, seen.height);
      in.seen = true;
    } else {
      g.focus.forget();
    }
    const float focus = std::max(lens.autoFocus ? g.focus.follow(lens, seen, elapsed) : lens.focusDistance, 1e-4f), length = std::clamp(lens.focalLength, 1.0f, 1000.0f);
    // The sensor is 24 mm high.
    const float millimeters = focus * 10 / std::max(o.sceneScale, 1e-6f), disk = length * length / std::max(lens.fNumber, 0.1f) / std::max(millimeters - length, 1.0f);
    four(f.focus, focus, disk / 2 / 24 * float(in.height), std::clamp(lens.mostBlur, 0.0f, 64.0f) * float(in.height) / 1080, std::clamp(lens.middle, 0.0f, 1.0f));
  }
  const float metersPerUnit = 1 / std::max(o.unitsPerMeter > 0 ? o.unitsPerMeter : 100 * o.sceneScale, 1e-6f);
  four(f.matter, std::clamp(o.specularLevel, 0.0f, 1.0f), std::clamp(o.fresnelGrazing, 0.0f, 1.0f), std::max(o.normalIntensity, 0.0f), std::clamp(o.hexSharpness, 1.0f, 64.0f));
  four(f.water, o.waterHeight, o.underwater ? metersPerUnit : 0, std::max(o.causticStrength, 0.0f), std::max(o.waterSun, 0.0f));
  four(f.murk, std::max(o.murk[0], 0.0f), std::max(o.murk[1], 0.0f), std::max(o.murk[2], 0.0f), std::max(o.causticScale, 0.0f));
  const double clock = std::fmod(std::chrono::duration<double>(now.time_since_epoch()).count(), 3600.0);
  four(f.waves, float(clock * o.causticSpeed), o.waves ? std::max(o.waveStrength, 0.0f) : 0, std::hypot(o.waveMotion[0], o.waveMotion[1]) / 0.0707107f, std::max(o.waveScale, 0.01f));
  four(f.eyes, std::clamp(o.irisRadius, 0.01f, 0.5f), std::clamp(o.irisDepth, 0.0f, 0.5f), std::max(o.eyeWhite, 0.0f), std::clamp(o.eyeReflects, 0.0f, 1.0f));
  // A frame gives a cell about eight samples.
  four(f.cache, o.lightCache && o.pathMaxBounces > 0 && g.renderer->hardware() ? std::clamp(o.cacheGrid, 1.0f, 1000.0f) : 0, float(std::clamp(o.cacheFrames, 1, 64) * 8), float(std::clamp(o.cacheForgets, 8, 128)), float(std::clamp(o.cacheFewest, 0, 32) + 1));
  in.tagged |= o.underwater || f.cache[0] > 0;
  const dxvk::color_grade::Gpu grade = dxvk::color_grade::toGpu(g.grades.step(o.grade, gradeFolder(), o.gradeBlendSeconds, elapsed));
  for (int row = 0; row < 3; ++row) four(f.grade[row], grade.rows[row][0], grade.rows[row][1], grade.rows[row][2], row ? 0 : grade.contrast);
  in.fog = o.fog && o.fogReach > 0;
  if (in.fog) {
    const float meter = 100 * std::max(o.sceneScale, 1e-6f);
    for (int k = 0; k < 3; ++k) {
      const float c = std::clamp(o.fogColor[k], 1.0f / 255, 1 - 0.1f / 255), linear = c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
      f.fogMedium[k] = -std::log(linear) / (std::max(o.fogDistance, 1e-3f) * meter);
      f.fogScatter[k] = std::clamp(o.fogAlbedo[k], 0.0f, 1.0f);
    }
    f.fogMedium[3] = std::clamp(o.fogAnisotropy, -0.98f, 0.98f);
    f.fogScatter[3] = std::max(o.fogSun, 0.0f);
    // The more frames are kept, the calmer the light, and the longer it takes to follow. A phone draws fewer frames than a PC, so 32 are the most.
    four(f.fogReach, o.fogReach * meter, std::max(o.fogSliceExponent, 0.1f), o.fogAtmosphere ? std::max(o.fogHeight, 0.01f) * meter : 0, 1.0f / float(std::clamp(o.fogFrames, 1, 32)));
    four(f.fogNoise, o.fogUneven ? std::max(o.fogFrequency, 0.0f) / meter : 0, std::max(o.fogGain, 0.0f), std::max(o.fogLacunarity, 0.0f), std::max(o.fogDensity, 0.0f));
    four(f.fogNoiseMore, std::max(o.fogDensityExponent, 0.0f), float(std::clamp(o.fogOctaves, 1, 8)), std::fmod(std::chrono::duration<float>(std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()) % std::chrono::hours(1)).count() * o.fogTimeScale, 4096.0f), o.fogInverted ? -1.0f : 1.0f);
  }
  if (!free.active || o.cullWithFreeCamera) {
    keepCulled(gameViewProj);
  }
  emitParticles(found.get(), f, viewProj, elapsed); in.seen |= g.particlesCollide || o.pacing.frameGeneration;
  std::memcpy(g.seen.viewProj, viewProj, sizeof(viewProj)); std::memcpy(g.seen.camToWorld, f.camToWorld, sizeof(f.camToWorld)); std::memcpy(g.seen.projXY, f.projXY, sizeof(f.projXY)); g.seen.forward = f.camera[0];
  if (!g.havePrev || g.cameraCut || free.cut) f.counts[3] |= kFlagReset;
  g.havePrev = true; g.cameraCut = false;

  const auto& unwanted = g.textureSets["rtx.ignoreLights"];
  for (auto& [h, l] : g.lights) if (!l->distant && !unwanted.count(h)) in.lights.push_back(l->light);
  // A light of the game with a falloff shines from its place. At the distance where the game halves it, it is as bright as the same light from far away.
  for (const State::GameLight& a : g.gameLights) if (a.place[3] != 0 && !o.noGameLamps) {
    GpuLight l{}; l.shapeDir[3] = -2; std::memcpy(l.posRadius, a.place, 12); const float c0 = std::max(a.falloff[0], 0.0f), c1 = std::max(a.falloff[1], 0.0f), c2 = std::max(a.falloff[2], 0.0f), room = std::max(2 - c0, 0.1f);
    float d = 0; for (int k = 0; k < 3; ++k) d += (a.place[k] - f.camToWorld[12 + k]) * (a.place[k] - f.camToWorld[12 + k]); d = std::sqrt(d);
    const float reach = c2 > 1e-12f ? (-c1 + std::sqrt(c1 * c1 + 4 * c2 * room)) / (2 * c2) : c1 > 1e-12f ? room / c1 : std::max(d, 1e-3f), size = std::max(reach * 0.02f, 1e-5f); l.posRadius[3] = size;
    for (int k = 0; k < 3; ++k) l.radianceType[k] = std::max(a.color[k], 0.0f) * o.fallbackLightRadiance[k] * o.gameLights * 0.5f * (reach / size) * (reach / size);
    in.lights.push_back(l);
  }
  size_t added = modLights.size(); in.lights.insert(in.lights.end(), modLights.begin(), modLights.end());
  if (const auto& marked = g.textureSets["rtx.lightConverter"]; !marked.empty() && o.effectLight > 0) { // the desktop's "Add Light to Textures": a small ball of light in the middle of the object
    // A plasma ball flickers between two warm colors, as on the desktop.
    const float beat = float(std::sin(std::chrono::duration<double>(now.time_since_epoch()).count() * 6)) * 0.5f + 0.5f, plasma[3] = { o.effectLightPlasma ? 1 : o.effectLightColor[0], o.effectLightPlasma ? 0.921f - 0.4f * beat : o.effectLightColor[1], o.effectLightPlasma ? 0.738f - 0.5f * beat : o.effectLightColor[2] };
    for (const DrawnInstance& d : g.drawn) {
      const remixapi_MaterialHandle_T* m = d.overrideMaterial ? d.overrideMaterial : !d.mesh->materials.empty() && alive(d.mesh->materials[0]) ? d.mesh->materials[0] : nullptr;
      if (!m || !marked.count(m->albedoTex) || added >= 64) continue;
      GpuLight l{}; l.shapeDir[3] = -2; const Box& b = d.mesh->gpu->bounds; const float middle[3] = { (b.lo[0] + b.hi[0]) / 2, (b.lo[1] + b.hi[1]) / 2, (b.lo[2] + b.hi[2]) / 2 };
      for (int k = 0; k < 3; ++k) { l.posRadius[k] = d.transform[k][0] * middle[0] + d.transform[k][1] * middle[1] + d.transform[k][2] * middle[2] + d.transform[k][3]; l.radianceType[k] = plasma[k] * o.effectLight * 200; }
      l.posRadius[3] = std::max(o.effectLightRadius * o.sceneScale, 1e-4f); in.lights.push_back(l); ++added;
    }
  }
  f.counts[0] = uint32_t(in.lights.size());
  for (auto& [h, l] : g.lights) if (l->distant && !unwanted.count(h)) in.lights.push_back(l->light);
  for (const State::GameLight& a : g.gameLights) if (a.place[3] == 0 && !o.noGameSuns) {
    GpuLight l{}; for (int k = 0; k < 3; ++k) { l.dir[k] = -a.place[k]; l.radianceType[k] = std::max(a.color[k], 0.0f) * o.fallbackLightRadiance[k] * o.gameLights; } normalize(l.dir); l.dir[3] = std::cos(o.fallbackLightAngle * 0.00872664626f); l.radianceType[3] = 3; in.lights.push_back(l);
  }
  // With the Numos sky, a fallback light from far away makes room for the sky's sun. A sphere stays, because it is a lamp and no sun.
  if (o.fallbackLightMode == 2 || (o.fallbackLightMode == 1 && in.lights.size() == added)) {
    GpuLight l{};
    std::memcpy(l.radianceType, o.fallbackLightRadiance, 12);
    l.yAxis[3] = std::max(o.fallbackLightInFog, 0.0f) - 1;
    if (o.fallbackLightType == 1) {
      l.shapeDir[3] = -2;
      for (int k = 0; k < 3; ++k) {
        l.posRadius[k] = f.camToWorld[12 + k] + o.fallbackLightOffset[k] * o.sceneScale;
      }
      l.posRadius[3] = std::max(o.fallbackLightRadius * o.sceneScale, 1e-5f);
      if (o.fallbackLightShaping) {
        for (int k = 0; k < 3; ++k) {
          l.shapeDir[k] = o.fallbackLightAhead ? f.camToWorld[8 + k] * f.camera[0] : o.fallbackLightAxis[k];
        }
        normalize(l.shapeDir);
        l.shapeDir[3] = std::cos(std::clamp(o.fallbackLightCone, 0.0f, 180.0f) * 0.01745329252f);
        l.dir[3] = std::max(o.fallbackLightConeSoftness, 0.0f);
        l.xAxis[3] = std::max(o.fallbackLightFocus, 0.0f);
      }
      in.lights.insert(in.lights.begin() + f.counts[0], l);
      ++f.counts[0];
    } else {
      std::memcpy(l.dir, o.fallbackLightDirection, 12);
      normalize(l.dir);
      l.dir[3] = std::cos(o.fallbackLightAngle * 0.00872664626f);
      l.radianceType[3] = 3;
      if (o.fallbackLightMode == 1) {
        in.fallbackLight = int(in.lights.size());
      }
      in.lights.push_back(l);
    }
  }
  f.counts[1] = uint32_t(in.lights.size()) - f.counts[0];
  g.shownLights = in.lights;
  std::memcpy(g.shownViewProj, viewProj, sizeof(viewProj));
  std::memcpy(g.shownEye, &f.camToWorld[12], 12);

  static const remixapi_MaterialHandle_T kDefault;
  static const auto epoch = std::chrono::steady_clock::now();
  const float seconds = std::chrono::duration<float>(std::chrono::steady_clock::now() - epoch).count();
  std::map<std::tuple<const void*, uint32_t, uint32_t, bool>, uint32_t> materialIds;
  const bool flashing = g.pick.stage == 3 && std::chrono::steady_clock::now() - g.pick.since < std::chrono::milliseconds(600);
  if (g.pick.stage == 1) {
    g.pick.names.clear();
  }
  const uint32_t skip = REMIXAPI_INSTANCE_CATEGORY_BIT_IGNORE | REMIXAPI_INSTANCE_CATEGORY_BIT_HIDDEN;
  int cutoutBudget = 20000;                                            // triangles that may be divided in one frame
  uint32_t paint = 0;                                                  // layers of a terrain, in the order that the game drew them
  for (const DrawnInstance& d : g.drawn) {
    if ((d.category & skip) || !d.mesh->gpu->ready) continue;
    bool inHand = d.category & REMIXAPI_INSTANCE_CATEGORY_BIT_VIEW_MODEL;
    const uint32_t first = uint32_t(in.surfaces.size()); bool opaque = true, additive = false, sky = d.category & REMIXAPI_INSTANCE_CATEGORY_BIT_SKY, drop = false; const CutoutParts* parts = nullptr; bool hair = d.category & REMIXAPI_INSTANCE_CATEGORY_BIT_HAIR_CARDS, terrain = false;
    // Particles, beams and decals cast no shadow. The player's own model shows in reflections and shadows, and not to the eye.
    bool eyeOnly = d.category & (REMIXAPI_INSTANCE_CATEGORY_BIT_PARTICLE | REMIXAPI_INSTANCE_CATEGORY_BIT_BEAM), player = d.category & (REMIXAPI_INSTANCE_CATEGORY_BIT_THIRD_PERSON_PLAYER_MODEL | REMIXAPI_INSTANCE_CATEGORY_BIT_THIRD_PERSON_PLAYER_BODY);
    bool decal = d.category & (REMIXAPI_INSTANCE_CATEGORY_BIT_DECAL_STATIC | REMIXAPI_INSTANCE_CATEGORY_BIT_DECAL_DYNAMIC | REMIXAPI_INSTANCE_CATEGORY_BIT_DECAL_SINGLE_OFFSET);
    for (size_t s = 0; s < d.mesh->materials.size() && !drop; ++s) {
      const remixapi_MaterialHandle_T* m = d.overrideMaterial ? d.overrideMaterial : alive(d.mesh->materials[s]) ? d.mesh->materials[s] : &kDefault;
      // A mesh with several surfaces keeps the others.
      const bool hidden = tagged("rtx.ignoreTextures", m->albedoTex) || tagged("rtx.hideInstanceTextures", m->albedoTex) || (tagged("rtx.uiTextures", m->albedoTex) && !(d.category & REMIXAPI_INSTANCE_CATEGORY_BIT_WORLD_UI));
      if (hidden && d.mesh->materials.size() == 1) { drop = true; break; }
      const uint64_t tex = m->albedoTex; sky |= tagged("rtx.skyBoxTextures", tex); decal |= tagged("rtx.decalTextures", tex) || tagged("rtx.dynamicDecalTextures", tex) || tagged("rtx.singleOffsetDecalTextures", tex) || tagged("rtx.nonOffsetDecalTextures", tex);
      eyeOnly |= tagged("rtx.particleTextures", tex) || tagged("rtx.beamTextures", tex) || tagged("rtx.lightConverter", tex); inHand |= tagged("rtx.viewModelTextures", tex); player |= tagged("rtx.playerModelTextures", tex) || tagged("rtx.playerModelBodyTextures", tex);
      const bool unlit = (d.category & REMIXAPI_INSTANCE_CATEGORY_BIT_WORLD_UI) || tagged("rtx.worldSpaceUiTextures", tex) || tagged("rtx.worldSpaceUiBackgroundTextures", tex);
      int mod = m->mod; if (mod < 0 && found && o.replaceMaterials) if (auto r = found->materials.find(tex ? tex : m->hash); r != found->materials.end()) mod = r->second;
      const usd::Material* replaced = mod >= 0 && found && size_t(mod) < found->all.size() ? &found->all[size_t(mod)] : nullptr; if (replaced && replaced->ignore) { drop = true; break; }
      // VkCompareOp: 0 never, 4 greater, 6 greater or equal, 7 always.
      int test = m->alphaTestType, blend = m->blendType; uint32_t ref = m->alphaRef;
      if (m->useDrawCallAlpha && d.hasBlend) {
        test = d.blend.alphaTestEnabled ? int(d.blend.alphaTestCompareOp) : 7; ref = d.blend.alphaTestReferenceValue; blend = -1;
        if (d.blend.alphaBlendEnabled) blend = d.blend.dstColorBlendFactor == VK_BLEND_FACTOR_ONE ? 6 : d.blend.dstColorBlendFactor == VK_BLEND_FACTOR_ZERO ? -1 : 0;
      }
      if (replaced && replaced->ownAlpha && !d.particle) { test = replaced->alphaTest; ref = uint32_t(replaced->alphaReference); blend = replaced->blend ? 0 : -1; }
      if (test == 0) { drop = true; break; }
      uint32_t mode = blend == 6 || blend == 1 ? kAlphaAdditive : blend >= 0 ? kAlphaBlend : (test == 4 || test == 6) ? kAlphaTest : kAlphaOpaque;
      if (mode == kAlphaBlend && (d.category & REMIXAPI_INSTANCE_CATEGORY_BIT_ALPHA_BLEND_TO_CUTOUT)) { mode = kAlphaTest; ref = 128; }
      hair |= tagged("rtx.hairCardTextures", tex); if (hair && mode == kAlphaBlend) { mode = kAlphaTest; ref = 128; }   // strands with an edge, seen from both sides
      if ((d.category & REMIXAPI_INSTANCE_CATEGORY_BIT_IGNORE_ALPHA_CHANNEL) || tagged("rtx.ignoreAlphaOnTextures", m->albedoTex) || (o.legacyNoAlpha && !replaced && !d.particle)) mode = kAlphaOpaque;
      if (hidden) { mode = kAlphaTest; ref = 1000; }
      const bool ground = (d.category & REMIXAPI_INSTANCE_CATEGORY_BIT_TERRAIN) || tagged("rtx.terrainTextures", tex), painted = mode == kAlphaBlend && ground; terrain |= painted;
      const uint32_t look = (painted ? uint32_t(kMatGround) : 0u) | (inHand && o.viewModel && o.lens.keepViewModel ? uint32_t(kMatViewModel) : 0u) | (tagged("rtx.eyeTextures", tex) ? uint32_t(kMatEye) : 0u) | (ground ? uint32_t(kMatTerrain) : 0u) | (d.particle || (d.category & REMIXAPI_INSTANCE_CATEGORY_BIT_PARTICLE) || tagged("rtx.particleTextures", tex) ? uint32_t(kMatParticle) : 0u) | (((d.category & REMIXAPI_INSTANCE_CATEGORY_BIT_HEX_TILING) || tagged("rtx.hexTilingTextures", tex)) && o.hexTiling ? uint32_t(kMatHexTiling) : 0u)
        | ((d.category & REMIXAPI_INSTANCE_CATEGORY_BIT_ANIMATED_WATER) || tagged("rtx.animatedWaterTextures", tex) ? uint32_t(kMatWater) : 0u);
      const auto screen = tagged("rtx.raytracedRenderTargetTextures", tex) ? g.screens.find(tex) : g.screens.end(); const bool isScreen = screen != g.screens.end();
      in.tagged |= (look & ~uint32_t(kMatTerrain | kMatParticle | kMatViewModel)) != 0 || isScreen;
      if (isScreen) mode = kAlphaOpaque;
      opaque &= mode == kAlphaOpaque; additive |= mode == kAlphaAdditive;
      bool baked = o.ignoreBakedVertexColor || tagged("rtx.ignoreBakedLightingTextures", m->albedoTex) || (d.category & REMIXAPI_INSTANCE_CATEGORY_BIT_IGNORE_BAKED_LIGHTING) || (d.hasBlend && d.blend.isVertexColorBakedLighting);
      const bool premultiplied = o.premultipliedAlpha && mode == kAlphaBlend && !replaced && d.hasBlend && d.blend.srcColorBlendFactor == VK_BLEND_FACTOR_ONE;
      auto [it, fresh] = materialIds.try_emplace({ m, mode | look | (isScreen ? uint32_t(kMatScreen) : 0u) | ((d.category & REMIXAPI_INSTANCE_CATEGORY_BIT_IGNORE_MOTION_BLUR) || tagged("rtx.postfx.motionBlurMaskOutTextures", tex) ? uint32_t(kMatSharp) : 0u) | (premultiplied ? uint32_t(kMatPremultiplied) : 0u) | (unlit ? uint32_t(kMatUnlit) : 0u) | (tagged("rtx.glowTextures", tex) ? uint32_t(kMatGlow) : 0u), d.particle ? ref | 0x10000u : ref, baked }, uint32_t(in.materials.size()));
      if (fresh) {
        remixapi_MaterialHandle_T changed; if (replaced && !replaced->keepsLook) { changed = *m; applyMod(changed, *replaced, textureBudget); m = &changed; }
        GpuMaterial gm{}; std::memcpy(gm.albedo, m->albedo, 16); std::memcpy(gm.tint, m->tint, 12); std::memcpy(gm.emissive, m->emissive, 12); gm.emissive[3] = m->emissiveIntensity;
        gm.roughness = ground && !replaced ? o.terrainRoughness : m->roughness; gm.metallic = ground && !replaced ? o.terrainMetallic : m->metallic; gm.alphaRef = (float(ref) + (test == 4 ? 0.5f : 0.0f)) / 255.0f; gm.vertexColor = d.particle ? 1 : baked ? 0 : std::clamp(o.vertexColorStrength, 0.0f, 1.0f);
        bool linear = false; gm.texAlbedo = slotOf(m->albedoTex, &linear); gm.texEmissive = slotOf(m->emissiveTex); gm.texRoughness = slotOf(m->roughnessTex); gm.texMetallic = slotOf(m->metallicTex); gm.texNormal = slotOf(m->normalTex);
        gm.flags = std::get<1>(it->first) | (m->wrapU == 1 ? 0u : uint32_t(kMatClampU)) | (m->wrapV == 1 ? 0u : uint32_t(kMatClampV)) | (linear ? uint32_t(kMatAlbedoLinear) : 0u) | (m->filterMode == 0 ? uint32_t(kMatNearest) : 0u);
        if (!replaced && !d.particle && !isScreen) {                   // the game's own material, with the settings that the desktop has for those
          if (!ground && m->roughness == 0.7f) gm.roughness = o.legacyRoughness;
          if (!ground && m->metallic == 0) gm.metallic = o.legacyMetallic;
          gm.albedo[3] *= std::clamp(o.legacyOpacity, 0.0f, 1.0f);
          for (int k = 0; k < 3; ++k) {
            gm.tint[k] *= o.legacyColor[k];
            gm.albedo[k] *= std::pow(std::max(o.legacyColor[k], 0.0f), 2.2f);
          }
          if (!o.legacyTextures) gm.texAlbedo = kNoTexture;
          if (o.legacyEmits) {
            for (int k = 0; k < 3; ++k) gm.emissive[k] = std::pow(std::max(o.legacyEmissiveColor[k], 0.0f), 2.2f);
            gm.emissive[3] = std::max(o.legacyEmissive, 0.0f);
          }
        }
        const float deg = 0.0174532925f, c = std::cos(m->uvRotation * deg), sn = std::sin(m->uvRotation * deg), scroll = m->scrollRate * seconds;
        const float r0[4] = { c * m->uvScale[0], -sn * m->uvScale[1], std::fmod(m->uvOffset[0] + scroll * std::cos(m->scrollAngle * deg), 1024.0f), 0 };
        const float r1[4] = { sn * m->uvScale[0], c * m->uvScale[1], std::fmod(m->uvOffset[1] + scroll * std::sin(m->scrollAngle * deg), 1024.0f), 0 };
        std::memcpy(gm.uvRow0, r0, 16); std::memcpy(gm.uvRow1, r1, 16);
        if (isScreen) { std::memcpy(gm.albedo, &screen->second[0], 16); std::memcpy(gm.tint, &screen->second[4], 16); std::memcpy(gm.emissive, &screen->second[8], 16); gm.texAlbedo = gm.texEmissive = kNoTexture; }
        gm.seconds = std::fmod(seconds, 3600.0f); gm.hexCells = 1 / std::clamp(o.hexCell, 0.02f, 50.0f);
        if (g.pick.stage == 1) g.pick.names.push_back(tex);
        if (flashing && tex && std::find(g.pick.flashing.begin(), g.pick.flashing.end(), tex) != g.pick.flashing.end()) {                     // what was picked lights up for a moment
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
    if (inHand && free.active && o.hideViewModel) drop = true;
    if (drop) { in.surfaces.resize(first); continue; }
    const size_t before = in.instances.size();
    InstanceInput i{}; i.mesh = d.mesh->gpu; i.firstSurface = first; std::memcpy(i.transform, d.transform, sizeof(i.transform));
    i.mask = sky ? kMaskSky : additive ? kMaskAdditive : opaque ? kMaskWorld | kMaskNumos | kMaskEye : kMaskWorld | kMaskEye; i.opaque = opaque; i.doubleSided = d.doubleSided || sky || additive || hair;
    if (!sky && !additive) {
      if (eyeOnly || decal || terrain) i.mask = kMaskEye; else if (player && !o.playerInPicture) i.mask &= ~uint32_t(kMaskEye);
      if (player && !o.playerShadows) i.mask &= kMaskEye;
      if (inHand && o.viewModel) {                                     // the world has no shadows or reflections of it, and it can be made smaller to keep it out of walls
        i.mask = kMaskEye;
        const float size = std::clamp(o.viewModelScale, 0.01f, 10.0f);
        for (int row = 0; row < 3; ++row) {
          for (int k = 0; k < 4; ++k) i.transform[row][k] *= size;
          i.transform[row][3] += (1 - size) * f.camToWorld[12 + row];
        }
      }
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
// After a failed Present(): the step the GPU was in, and what its driver reports.
std::string gpuTrouble() { Lock l(g.lock); return g.renderer ? g.renderer->trouble() : std::string(); }
std::vector<std::pair<const char*, float>> gpuSteps() { Lock l(g.lock); return g.renderer ? g.renderer->stepTimes() : std::vector<std::pair<const char*, float>>(); }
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
  if (!g.renderer || !g.opt.fullDetail || g.opt.debugView || g.opt.debug.composite || g.camera.flying()) {
    return 0;
  }
  const float enough = g.opt.upscaler ? 1.0f : g.outWidth * 0.99f * std::min(1.0f, 1080.0f / float(std::max(std::min(g.outWidth, g.outHeight), 1u)));
  return float(g.renderer->submittedDetail()) < enough ? g.renderer->submittedFrame() : 0;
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
  g.pick.flashing = { name };
  g.pick.since = std::chrono::steady_clock::now();
  return true;
}
// Lights these textures up together, in place of the one that picked() has just returned.
void flash(const std::vector<uint64_t>& names) { Lock l(g.lock); g.pick.flashing = names; }
// Which upscaler the wrapper has to use for the picture itself. Without what GSR 2 needs, GSR 1 stands in for it.
int upscalerOfPicture() {
  Lock l(g.lock);
  return !g.renderer || g.opt.debugView || g.opt.debug.composite ? 0 : g.opt.upscaler == 1 || (g.opt.upscaler >= 2 && !g.renderer->submittedDetail()) ? 1 : 0;
}
CameraStatus cameraStatus() {
  Lock l(g.lock);
  CameraStatus s = g.camera.status();
  s.eyeHeight = g.seen.camToWorld[g.opt.zUp ? 14 : 13];
  return s;
}
Pacing pacing() { Lock l(g.lock); return g.opt.pacing; }
const uint32_t* motionOfPicture(uint32_t& width, uint32_t& height, uint64_t& picture) {
  Lock l(g.lock);
  if (!g.renderer || !g.opt.pacing.frameGeneration || !g.opt.enableRaytracing) return nullptr;
  picture = g.renderer->frameIndex();
  return g.renderer->seenSurfaces(width, height);
}
void steerCamera(const CameraSteering& steering) { Lock l(g.lock); g.camera.steer(steering); }
std::vector<std::string> gradeNames() { Lock l(g.lock); return g.grades.names(gradeFolder()); }
std::vector<LightLine> lightLines() {
  Lock lock(g.lock);
  std::vector<LightLine> out;
  const LightView& v = g.opt.lightView;
  if (!v.on) return out;
  const float* m = g.shownViewProj;
  auto line = [&](const float* a, const float* b, uint32_t kind, const float* color) {
    float p[2][4];
    for (int k = 0; k < 4; ++k) {
      p[0][k] = a[0] * m[k] + a[1] * m[4 + k] + a[2] * m[8 + k] + m[12 + k];
      p[1][k] = b[0] * m[k] + b[1] * m[4 + k] + b[2] * m[8 + k] + m[12 + k];
    }
    if (!(p[0][3] > 1e-5f) || !(p[1][3] > 1e-5f)) return;
    LightLine l{ p[0][0] / p[0][3] * 0.5f + 0.5f, 0.5f - p[0][1] / p[0][3] * 0.5f, p[1][0] / p[1][3] * 0.5f + 0.5f, 0.5f - p[1][1] / p[1][3] * 0.5f, kind, { color[0], color[1], color[2] } };
    if (std::max(std::fabs(l.x0), std::fabs(l.x1)) < 4 && std::max(std::fabs(l.y0), std::fabs(l.y1)) < 4) out.push_back(l);
  };
  auto ring = [&](const float* middle, const float* x, const float* y, float rx, float ry, uint32_t kind, const float* color, int steps) {
    float last[3];
    for (int i = 0; i <= steps; ++i) {
      const float turn = 6.2831853f * float(i) / float(steps), c = std::cos(turn) * rx, s = std::sin(turn) * ry, p[3] = { middle[0] + x[0] * c + y[0] * s, middle[1] + x[1] * c + y[1] * s, middle[2] + x[2] * c + y[2] * s };
      if (i) line(last, p, kind, color);
      std::memcpy(last, p, sizeof(p));
    }
  };
  static const float axes[3][3] = { { 1, 0, 0 }, { 0, 1, 0 }, { 0, 0, 1 } };
  std::vector<std::pair<float, const GpuLight*>> near;
  for (const GpuLight& l : g.shownLights) {
    const float d[3] = { l.posRadius[0] - g.shownEye[0], l.posRadius[1] - g.shownEye[1], l.posRadius[2] - g.shownEye[2] };
    const float away = l.radianceType[3] == 3 ? 0 : std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
    if (v.farthest > 0 && away > v.farthest) continue;
    near.push_back({ away, &l });
  }
  std::sort(near.begin(), near.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
  if (near.size() > size_t(std::max(v.most, 0))) near.resize(size_t(std::max(v.most, 0)));
  for (const auto& [away, light] : near) {
    const GpuLight& l = *light;
    const int kind = int(l.radianceType[3]);
    const bool cone = kind != 3 && l.shapeDir[3] > -1;
    const float peak = std::max({ l.radianceType[0], l.radianceType[1], l.radianceType[2], 1e-9f }), color[3] = { l.radianceType[0] / peak, l.radianceType[1] / peak, l.radianceType[2] / peak };
    if (kind == 3) {                                                    // an arrow in front of the eye, along the light
      if (!v.distant) continue;
      LightLine arrow{ 0, 0, 0, 0, 4, { color[0], color[1], color[2] } };
      const float p[2] = { l.dir[0] * m[0] + l.dir[1] * m[4] + l.dir[2] * m[8], l.dir[0] * m[1] + l.dir[1] * m[5] + l.dir[2] * m[9] };
      const float size = std::max(std::sqrt(p[0] * p[0] + p[1] * p[1]), 1e-6f);
      arrow.x0 = arrow.y0 = 0;
      arrow.x1 = p[0] / size;
      arrow.y1 = -p[1] / size;
      out.push_back(arrow);
      continue;
    }
    if (kind == 0) {
      if (cone ? !v.spots : !v.spheres) continue;
      const float r = std::max(l.posRadius[3], away * 0.004f);
      for (int k = 0; k < 3; ++k) ring(l.posRadius, axes[k], axes[(k + 1) % 3], r, r, cone ? 1 : 0, color, 20);
    } else if (kind == 1) {
      if (!v.rects) continue;
      float corner[4][3];
      for (int i = 0; i < 4; ++i) for (int k = 0; k < 3; ++k) corner[i][k] = l.posRadius[k] + (i == 1 || i == 2 ? 1 : -1) * l.xAxis[k] * l.xAxis[3] + (i > 1 ? 1 : -1) * l.yAxis[k] * l.yAxis[3];
      for (int i = 0; i < 4; ++i) line(corner[i], corner[(i + 1) % 4], 2, color);
    } else {
      if (!v.disks) continue;
      ring(l.posRadius, l.xAxis, l.yAxis, l.xAxis[3], l.yAxis[3], 3, color, 24);
    }
    const float reach = std::sqrt(peak * std::max(kind == 0 ? l.posRadius[3] * l.posRadius[3] : l.xAxis[3] * l.yAxis[3], 1e-9f) * 3.14159265f / std::max(v.rangeThreshold, 1e-6f));
    if (v.range) for (int k = 0; k < 3; ++k) ring(l.posRadius, axes[k], axes[(k + 1) % 3], reach, reach, 5, color, 32);
    if (cone && v.cones) {
      const float length = v.range ? reach : away * 0.15f, c = std::clamp(l.shapeDir[3], -0.99f, 1.0f), spread = std::sqrt(1 - c * c);
      const bool first = std::fabs(l.shapeDir[0]) < 0.9f;
      const float e[3] = { first ? 1.0f : 0, first ? 0 : 1.0f, 0 };
      float x[3] = { e[1] * l.shapeDir[2] - e[2] * l.shapeDir[1], e[2] * l.shapeDir[0] - e[0] * l.shapeDir[2], e[0] * l.shapeDir[1] - e[1] * l.shapeDir[0] };
      normalize(x);
      const float y[3] = { l.shapeDir[1] * x[2] - l.shapeDir[2] * x[1], l.shapeDir[2] * x[0] - l.shapeDir[0] * x[2], l.shapeDir[0] * x[1] - l.shapeDir[1] * x[0] };
      float end[3];
      for (int k = 0; k < 3; ++k) end[k] = l.posRadius[k] + l.shapeDir[k] * length * c;
      ring(end, x, y, spread * length, spread * length, 1, color, 24);
      for (int i = 0; i < 4; ++i) {
        const float turn = 1.5707963f * float(i);
        float p[3];
        for (int k = 0; k < 3; ++k) p[k] = end[k] + (x[k] * std::cos(turn) + y[k] * std::sin(turn)) * spread * length;
        line(l.posRadius, p, 1, color);
      }
    }
  }
  return out;
}
std::vector<CameraLine> cameraPath(float aspect) { Lock l(g.lock); return g.opt.camera.showPath ? g.camera.pathLines(aspect) : std::vector<CameraLine>(); }
// Whether the shaders for marked surfaces or for the light in the air are being built, so that those do not show yet.
bool buildingTagged() { Lock l(g.lock); return g.renderer && (g.renderer->buildingTagged() || g.renderer->buildingFog()); }
// Whether the wrapper can keep the game's own picture, to take details from.
void keepsGamePicture(bool can) { Lock l(g.lock); g.gamePicture = can; }
// The game's own picture cannot be used for the details.
void detailWithoutPicture() { Lock l(g.lock); g.detailWithoutPicture = true; }
// Whether Present() would start a frame without keeping its caller for much longer than this.
bool canPresentWithin(uint32_t milliseconds) {
  Lock l(g.lock);
  if (!g.renderer) {
    return true;
  }
  prewarmShaders();
  const bool wait = g.opt.syncPresent;
  prewarmShaders();
  return !announces() && !waitsForShaders() && g.renderer->ready(wait || !g.opt.asyncCompilation) && (wait || g.renderer->idleWithin(milliseconds));
}
// Is called once for each frame of the game, also while it draws no scene.
ShaderWait shaderWait() {
  ShaderWait w;
  int throttle = 0;
  {
    Lock l(g.lock);
    if (announces()) {
      ++g.prewarm.announced;
      g.prewarm.screen = true;                                         // it stays until the shaders are ready
      w.screen = true;
      return w;
    }
    prewarmShaders();
    const shader_build::Counts now = shader_build::counts();
    auto& p = g.prewarm;
    if (p.running) {
      p.compiling |= now.slow > 0;
      w.total = now.queued - p.before;
      w.done = w.total - std::min(now.pending, w.total);
      w.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - p.since).count();
      if (!now.pending) {
        logf("the shaders for the start are ready: %u in %.1f s, %s", w.total, w.seconds, p.compiling ? "compiled" : "from the cache");
        p.running = false;
      }
    }
    w.screen = waitsForShaders();
    if (g.opt.asyncCompilation && now.slow && !w.screen) {
      w.inProgress = g.opt.compilationNotice ? now.pending : 0;
      throttle = g.haveCamera ? std::clamp(g.opt.compilationThrottle, 0, 1000) : 0;
    }
  }
  // The compiler gets the time that the game does not need.
  if (throttle) {
    std::this_thread::sleep_for(std::chrono::milliseconds(throttle));
  }
  return w;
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
