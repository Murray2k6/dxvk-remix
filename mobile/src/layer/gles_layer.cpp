// The OpenGL ES wrapper: watches a game's GLES calls, rebuilds its 3D scene through the Remix API and draws the path-traced
// frame under the game's UI. The game's own calls always go through, so an unsupported draw or GPU leaves the game as it was.
#define XXH_INLINE_ALL
#include "../runtime/version.h"
#include "../../../src/util/xxHash/xxhash.h"
#include "gles_layer.h"
#include "mirror.h"
#include "../runtime/profile.h"
#include "../runtime/pacing.h"
#include "remix_mobile.h"
#include "recorder.h"
#include "camera_motion.h"
#include "shader_reader.h"
#include "translated.h"
#include "../menu/menu.h"
#include "imgui.h"
#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cwchar>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <sstream>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include <dlfcn.h>
#include <link.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <unwind.h>
#include <EGL/egl.h>
#include <GLES3/gl32.h>
#include <GLES2/gl2ext.h>

using rpm::kWrapperVersion;
namespace rpm { void logf(const char* fmt, ...) __attribute__((format(printf, 1, 2))); void markPosedMesh(remixapi_MeshHandle mesh); void setGameLights(const std::vector<std::array<float, 10>>& lights); void setScreenCamera(uint64_t picture, const float* camera); void leaveRayHardware(); bool canPresentWithin(uint32_t milliseconds); std::string presentError(); void askLessOfGpu(); bool gpuStuck(); void detailWithoutPicture(); }
namespace rpm { std::string gpuTrouble(); std::vector<std::pair<const char*, float>> gpuSteps(); CameraStatus cameraStatus(); void steerCamera(const CameraSteering& steering); std::vector<LightLine> lightLines(); std::vector<std::string> gradeNames(); std::vector<CameraLine> cameraPath(float aspect); uint64_t frameWithoutDetail(); bool buildingTagged(); int upscalerOfPicture(); void keepsGamePicture(bool can); void pickAt(float x, float y); bool picked(uint64_t& name); void flash(const std::vector<uint64_t>& names); }
using rpm::logf;

namespace {

// ---------------------------------------------------------------- the real GL underneath

void* (*g_resolve)(void*, const char*) = nullptr; void* g_resolveUser = nullptr;
void* driverFunction(const char* name) { return rpm::isTranslated() ? rpm::translatedFunction(name) : g_resolve ? g_resolve(g_resolveUser, name) : nullptr; }
bool isAndroidUi();
void androidWindowSwap();
// The game's calls go to hook_*. Android draws its own windows with GLES in the same process, and those calls go straight through.
#define FORWARD(ret, name, params, args) ret (*next_##name) params = nullptr; ret hook_##name params; ret layer_##name params { if (!isAndroidUi()) return hook_##name args; if constexpr (#name[0] == 'e' && #name[3] == 'S') androidWindowSwap(); return next_##name args; }
#include "hooks.inl"
#undef FORWARD
#define GLR(name) ([]() { static auto f = reinterpret_cast<decltype(&::name)>(driverFunction(#name)); return f; }())

struct RemixHook { const char* name; RemixProc replacement; RemixProc* next; };
const RemixHook kHooks[] = {
#define FORWARD(ret, name, params, args) { #name, reinterpret_cast<RemixProc>(layer_##name), reinterpret_cast<RemixProc*>(&next_##name) },
#include "hooks.inl"
#undef FORWARD
};

// The Vulkan layer counts the starts in which it sent the game to OpenGL ES. This one got there. See src/vulkan/vulkan_layer.c.
bool g_fromVulkan = false;
void arrivedFromVulkan() { static bool done = false; if (done) return; done = true; if (const char *answer = std::getenv("REMIX_MOBILE_VULKAN_ANSWER"), *mark = std::getenv("REMIX_MOBILE_VULKAN_MARK"); answer && mark && !std::strcmp(answer, "opengl")) { g_fromVulkan = true; std::remove(mark); logf("the game asked for Vulkan and draws with OpenGL ES now"); } }

// With a translator, the game's calls to OpenGL are caught in its own libraries. Those to EGL come from Android as well, and arrive as usual.
int g_caught = 0;
void catchGameCalls() {
  static const std::vector<std::pair<const char*, void*>> functions = [] {
    std::vector<std::pair<const char*, void*>> f; for (const RemixHook& h : kHooks) if (!std::strncmp(h.name, "gl", 2) && *h.next) f.push_back({ h.name, reinterpret_cast<void*>(h.replacement) });
    return f;
  }();
  if (const int n = rpm::catchCalls(functions)) { g_caught += n; logf("running through a translator: %d more calls caught in the game, %d in total", n, g_caught); }
}

// Whether this thread belongs to Android's UI toolkit, which names its threads. An engine can use the same name for its own thread,
// and then a library from the app's folder is among the callers.
bool isAndroidUi() {
  static thread_local int answer = -1;
  if (answer >= 0) return answer == 1;
  char name[16] = {}; prctl(PR_GET_NAME, name);
  answer = !std::strcmp(name, "RenderThread") || !std::strncmp(name, "hwuiTask", 8) || !std::strncmp(name, "GrallocUpload", 13);
  if (answer) {
    struct Search { int frames = 0; bool app = false; const void* own = nullptr; } search; Dl_info me{}; if (dladdr(reinterpret_cast<void*>(&isAndroidUi), &me)) search.own = me.dli_fbase;
    _Unwind_Backtrace([](_Unwind_Context* c, void* arg) {
      auto& f = *static_cast<Search*>(arg); Dl_info i{};
      if (dladdr(reinterpret_cast<void*>(_Unwind_GetIP(c)), &i) && i.dli_fbase != f.own && i.dli_fname && (std::strstr(i.dli_fname, "/data/app/") || std::strstr(i.dli_fname, "/data/data/"))) f.app = true;
      return ++f.frames < 24 && !f.app ? _URC_NO_REASON : _URC_END_OF_STACK;
    }, &search);
    if (search.app) answer = 0;
  }
  return answer == 1;
}

uint64_t hashBytes(const void* data, size_t size, uint64_t seed) {
  const auto* p = static_cast<const uint8_t*>(data); uint64_t h = seed ^ (size * 0x9E3779B185EBCA87ull);
  auto mix = [&](uint64_t v) { h ^= v * 0xC2B2AE3D27D4EB4Full; h = ((h << 31) | (h >> 33)) * 0x9E3779B185EBCA87ull; };
  while (size >= 8) { uint64_t v; std::memcpy(&v, p, 8); mix(v); p += 8; size -= 8; }
  uint64_t v = 0; std::memcpy(&v, p, size); mix(v);
  h ^= h >> 33; h *= 0xff51afd7ed558ccdull; h ^= h >> 33; h *= 0xc4ceb9fe1a85ec53ull; h ^= h >> 33;
  return h ? h : 1;
}
template <typename T> uint64_t hashValue(const T& v, uint64_t seed) { return hashBytes(&v, sizeof(v), seed); }

// ---------------------------------------------------------------- shadow state

// A buffer's content: a copy of our own, or a look at memory that belongs to somebody else.
struct Bytes {
  std::vector<uint8_t> own; const uint8_t* seen = nullptr; size_t seenSize = 0;
  size_t size() const { return seen ? seenSize : own.size(); }
  uint8_t* data() { return seen ? const_cast<uint8_t*>(seen) : own.data(); }
  const uint8_t* data() const { return seen ? seen : own.data(); }
  template <typename A, typename B> void assign(A a, B b) { seen = nullptr; own.assign(a, b); }
  void look(const uint8_t* p, size_t n) { own.clear(); seen = p; seenSize = n; }
};
struct BufferObj { Bytes data; uint32_t version = 0; void* mapped = nullptr; size_t mapOffset = 0, mapSize = 0; GLbitfield access = 0; };
struct Sampling { bool nearest = false, clampU = false, clampV = false; };
// A texture that holds one small picture for each kind of block. Every picture gets a name of its own, which stays the same when it changes.
// Every texture name with a tag, whatever the tag is. The version changes with them.
std::map<std::string, std::vector<uint64_t>> g_tagsBySet;
std::unordered_set<uint64_t> g_tagged, g_groundTags;                  // the second: Terrain, which cuts nothing out of a solid draw
uint64_t g_tagVersion = 1;

struct Marked { std::vector<int> tiles; uint64_t at = 0, signature = 0; };                 // the pictures of a sheet that a tag cuts out of a draw
struct Sheet { Marked marked[2]; int across = 0, width = 0, height = 0; uint64_t version = 0; std::vector<uint8_t> pixels; std::unordered_map<int, uint64_t> sent;
  std::vector<int> listed; uint64_t listedVersion = 0;                  // the pictures that show something, for the menu
};                                                                       // sent: the content that Remix has. marked: for solid draws, and for see-through ones
struct TextureObj {
  std::shared_ptr<Sheet> sheet;                                       // with mobile.blockTextures
  Sampling sampling;
  struct Layer { uint64_t hash = 0, sent = 0, drawn = 0, content = 0; bool failed = false; }; // what the game uploaded last, and what Remix has. Of a picture that the game draws itself: when it was read last, and the name of its content then
  std::vector<Layer> layers = std::vector<Layer>(1); uint32_t width = 0, height = 0; GLenum internal = 0, target = 0; uint64_t renderedFrame = 0; bool keyed = false; uint8_t key[3] = {};   // keyed: this color stands for nothing
  uint64_t usedFrame = 0, sceneFrame = 0, shownHash = 0, shownSince = 0;              // for the menu, while its list of textures is open. sceneFrame: used by the game itself and not only by an emulator around it
};
struct Attrib { bool on = false, norm = false, integer = false; GLuint buffer = 0, divisor = 0; GLint size = 4; GLenum type = GL_FLOAT; GLsizei stride = 0; const void* ptr = nullptr; GLuint binding = 0, relative = 0; };
constexpr GLuint kAttribs = 16; constexpr GLuint kUnits = 32;
struct VertexBinding { GLuint buffer = 0, divisor = 0; GLintptr offset = 0; GLsizei stride = 0; };
struct Vao { Attrib a[kAttribs]; VertexBinding bindings[kAttribs]; GLuint elements = 0; Vao() { for (GLuint i = 0; i < kAttribs; ++i) a[i].binding = i; } };
struct Fbo { bool color = false; GLuint texture = 0; };

enum Role { kNone = -1, kWorld, kView, kProj, kModelView, kViewProj, kMvp, kRoles };
struct Uniform { std::string name; GLenum type = 0; int size = 1, block = -1, offset = 0, stride = 16; bool rowMajor = false; std::vector<float> value; };
// What became of a draw, for the report.
enum Outcome { kTraced, kFlat, kOtherCamera, kInstanced, kNotTriangles, kNoPosition, kNoData, kNoCamera, kOutcomes };
const char* const kOutcomeNames[kOutcomes] = { "traced", "flat or unknown matrices", "other camera", "instanced", "not triangles", "no position", "no vertex data", "no camera" };

struct Program {
  uint64_t outcomes[kOutcomes] = {}; std::string about;               // triangles by outcome; inputs and matrices by name
  bool linked = false, cutout = false, skinned = false, capture = false, appFeedback = false;
  std::vector<Uniform> uniforms; std::unordered_map<GLint, std::pair<int, int>> locations; std::vector<GLuint> blockBinding;
  int role[kRoles]; std::vector<int> mat4s; int sampler = -1, tint = -1, materialColor = -1, st = -1; bool arraySampler = false; std::vector<int> samplers; std::unordered_map<int, GLint> units;
  int position = -1, texcoord = -1, normal = -1, color = -1, layer = -1; std::vector<GLuint> shaders;
  // The game's own source, and what it says. Without it, for example after glProgramBinary, the names have to do.
  std::string vertexSource, fragmentSource, readProblem; std::shared_ptr<rpm::ShaderReader> reader; bool opened = false;
  struct LightNames { std::string place, color, falloff; }; std::vector<LightNames> lights; bool lightsKnown = false;
  std::set<std::string> notColor; int firstSampler = -1; bool firstArray = false;   // samplers that show a texture in rtx.lightmapTextures, and the choice before that
  uint64_t mark = 0;                                                  // names the program in the texture lists, for draws without a texture
  rpm::ShaderFacts facts; uint64_t factsKey = 0; std::map<uint64_t, rpm::ShaderFacts> readBefore; std::map<std::string, int> attributes; std::unordered_map<std::string, int> uniformByName; int uvAt[2] = { 0, 1 }; uint64_t askAgain = 0; int asked = 0;
  bool moves = false; double movedBy[3] = {}; uint64_t movedKey = 0; std::vector<std::string> movedUniforms;   // with mobile.movingOrigin
  int learned = 0, tries = 0, tintTries = 0; bool tintAlpha = true; uint32_t turned = 0; bool byRun = false, ownViewport = false; std::vector<std::string> clipUniforms; uint64_t clipKey = 0, learnAt = 0; float clipNow[16] = {}; bool clipDepth = true;   // for shaders without names, see learnMatrices()
  int matrixIndex = -1; std::string matrixIndexName; std::map<uint32_t, int> elements;   // the attribute that picks a matrix, with mobile.matrix.perVertex
  Program() { std::fill(std::begin(role), std::end(role), -1); }
};
// Buffers, textures and programs belong to a context and those that share with it. Another context uses the same numbers for its own.
struct Objects { std::unordered_map<GLuint, BufferObj> buffers; std::unordered_map<GLuint, TextureObj> textures; std::unordered_map<GLuint, Program> programs; std::unordered_map<GLuint, std::string> sources; std::unordered_map<GLuint, Sampling> samplers; };
struct Context {
  std::shared_ptr<Objects> objects = std::make_shared<Objects>();
  int version = 0; std::unordered_map<GLenum, GLuint> bound; std::map<GLuint, std::array<GLintptr, 3>> uniformBuffers;
  std::unordered_map<GLuint, Vao> vaos; GLuint vao = 0; float current[kAttribs][4]; GLuint program = 0, unit = 0, tex2D[kUnits] = {}, texArray[kUnits] = {}, sampler[kUnits] = {}, drawFbo = 0, readFbo = 0;
  std::unordered_map<GLuint, Fbo> fbos; bool blend = false, depthTest = false, depthMask = true, cull = false, colorMask = true; GLenum src = GL_ONE, dst = GL_ZERO, cullFace = GL_BACK, frontFace = GL_CCW;
  GLint viewport[4] = {};
  GLuint overlayProgram = 0, copyProgram = 0, overlayTexture = 0, copyFbo = 0, copyTexture = 0; GLint copySrgb = -1; GLuint copyArrayProgram = 0, copySampler = 0; GLint copyArraySrgb = -1, copyArrayLayer = -1; int overlayW = 0, overlayH = 0, copySize = 0;
  GLuint gsrProgram = 0; GLint gsrSize = -1; bool noGsr = false;
  GLuint detailProgram = 0, detailTexture[2] = {}; GLint detailSize = -1, detailLevel = -1; int detailW[2] = {}, detailH[2] = {}; uint64_t detailFrame[2] = {}; bool noDetail = false;   // the game's own picture of a frame that is being traced
  GLuint betweenProgram = 0, plainProgram = 0, frames[2] = {}, motion = 0; int framesW = 0, framesH = 0, motionW = 0, motionH = 0, frame = 0; uint64_t betweenPicture = 0; bool noBetween = false;   // see FrameGeneration
  GLuint menuProgram = 0, menuFont = 0; GLint menuScale = -1; unsigned menuFontVersion = 0;
  bool front = false; GLuint clearedFbo = 0;                          // the depth was cleared after 3D draws: a hand or weapon follows
  std::vector<std::pair<GLuint, GLsizeiptr>> captureBuffers; size_t captureUsed = 0;
  Context() { for (auto& c : current) { c[0] = c[1] = c[2] = 0; c[3] = 1; } }
};

// Triangles that use different layers of an array texture become one mesh per layer. The mesh of the whole draw then only lists them.
struct SceneMesh { remixapi_MeshHandle handle = nullptr; uint64_t used = 0, born = 0; uint32_t triangles = 0, layer = 0; float radius = 0; std::vector<uint64_t> parts; std::vector<int> tiles; bool kept = false; };
struct Capture { bool projected = false, placed = false; uint64_t name = 0, look = 0; GLuint buffer; uint32_t count; std::vector<remixapi_HardcodedVertex> vertices; std::vector<uint32_t> indices; };
struct Record {
  uint64_t mesh = 0; float clip[16], world[16], viewProj[16], view[16], proj[16], modelView[16]; bool hasWorld = false, hasViewProj = false, hasViewAndProj = false, hasModelView = false;
  uint64_t mark = 0; uint32_t triangles = 0, layer = 0; GLuint texture = 0, program = 0; Sampling sampling; float tint[4], uv[6], alphaRef = 0.5f; bool additive = false, blend = false, cutout = false, doubleSided = false, sky = false, front = false, worldUi = false; GLenum src = GL_ONE, dst = GL_ZERO; int capture = -1; GLuint fbo = 0;
};

struct Config {
  bool enable = true, menu = true, rayTracing = true, skipRaster = false, logDraws = false, dumpTextures = false, captureSkinned = true, autoSky = true, vertexColors = true;
  // For single games. games/ turns them on, so that no other game changes.
  bool streamedMeshes = false, pictureInScene = false, readClipDistances = false, transposed = false, materialColors = false, movingOrigin = false, perVertex = false, shaderOpacity = false, premultipliedAlpha = false, traceVulkan = false, findMatrices = false, skyFirst = false, projectedVertices = false, otherCameras = false, softwareRays = false, gameLights = false;
  bool keepObjects = false;
  int blockTextures = 0, fieldOfView = 60, textureSize = 512, texturesPerFrame = 8, evictFrames = 240, skinnedVertexLimit = 65536;
  std::vector<std::string> names[kRoles], albedoSamplers, materialColorNames, viewport; std::unordered_set<uint64_t> uiTextures, lightmapTextures, smoothTextures, keptTextures, screenTextures, unlightingTextures;
  std::vector<std::pair<std::string, std::string>> runtime; std::string path, folder, menuButton = "right, 0.38", blocks;
};
struct Stats { uint32_t recorded = 0, instanced = 0, unresolved = 0, otherCamera = 0, noPosition = 0, notTriangles = 0, noShadow = 0; };

std::recursive_mutex g_lock; using Lock = std::lock_guard<std::recursive_mutex>;
std::unordered_map<EGLContext, Context> g_contexts; thread_local Context* t_ctx = nullptr;
std::unordered_map<uint64_t, SceneMesh> g_meshes; std::unordered_map<uint64_t, std::pair<remixapi_TextureHandle, uint64_t>> g_remixTextures; std::unordered_map<uint64_t, std::pair<remixapi_MaterialHandle, uint64_t>> g_materials;
std::map<uint64_t, std::array<float, 10>> g_lights;                     // of this frame, with mobile.gameLights
size_t g_beforeClear = 0;                                             // the 3D draws of this frame before the game cleared the depth again
std::vector<Record> g_records; std::vector<Capture> g_captures; std::unordered_set<uint64_t> g_wanted; // texture | layer << 32
std::set<std::pair<GLuint, int>> g_wantedTiles;   // pictures of a sheet, -1 for all of it
struct Thumbnail { GLuint texture = 0; uint32_t width = 0, height = 0; uint64_t born = 0; }; std::unordered_map<uint64_t, Thumbnail> g_thumbnails;
std::vector<std::string> g_dataFolders;   // where rtx-remix is, with the captures and the mods
struct Untextured { uint64_t frame = 0; uint32_t color = 0; }; std::unordered_map<uint64_t, Untextured> g_untextured; // by the program's mark
uint32_t g_texturesFailed = 0; uint64_t g_untexturedTriangles = 0, g_texturedTriangles = 0;
Config g_config; Stats g_stats; remixapi_Interface g_remix{}; enum { kUntried, kRunning, kOff } g_state = kUntried;
// The contexts that draw the 3D scene, and when they last finished a frame. Until one does, the menu goes to the largest window.
std::shared_ptr<Objects> g_scene; std::chrono::steady_clock::time_point g_sceneSeen; int g_sceneArea = 0, g_largest = 0;
uint64_t g_gameFrames = 0, g_androidFrames = 0, g_tracedFrames = 0; std::string g_glName;  // for the report
// With mobile.pictureInScene: the image that the game draws its scene into, the part of it that the scene covers, and how many 3D draws came before
// the game's display in the last frame.
// A tap on the picture that asks for the texture there. The game may show the scene's image in any place and size, so it waits for that draw.
struct { bool waits = false, shown = false, missed = false; float x = 0, y = 0; uint64_t since = 0; } g_pick;
struct SceneTarget { GLuint fbo = 0; GLint area[4] = {}; } g_target; size_t g_lastRecords = 0, g_lateDraws = 0;   // g_lateDraws: 3D draws after the scene was handed over, counted while a texture is tagged as UI
uint64_t g_frame = 1, g_listOpen = 0; bool g_injected = false, g_configLoaded = false; EGLint g_surfaceW = 0, g_surfaceH = 0;
Stats g_lastTotals, g_lastFrame; uint32_t g_traced = 0, g_tracedNow = 0; bool g_kept = false, g_keptNow = false; bool g_cutNext = false; std::string g_problem; bool g_havePicture = false, g_preparing = false;
bool g_heldBack = false;                                               // the last runs ended with a stuck GPU, so ray tracing starts switched off
int g_gpuFailures = 0, g_failuresInARow = 0; uint64_t g_failedAt = 0; std::string g_gpuFailure;                             // how often the GPU gave up in this run, and what it said last

// A Vulkan game, see mirror.h.
struct Mirror { bool on = false; int width = 0, height = 0, turn = 0; bool flipped = true, reversedDepth = false; rpm::mirror::Seen seen = rpm::mirror::Seen::kUnknown; GLuint fbo = 0, texture = 0; int fboW = 0, fboH = 0; int box[4] = {}; } g_mirror;

Context& ctx() {
  if (!t_ctx) { Lock l(g_lock); t_ctx = &g_contexts[GLR(eglGetCurrentContext) ? GLR(eglGetCurrentContext)() : EGL_NO_CONTEXT]; }
  if (!t_ctx->version) {
    const char* v = reinterpret_cast<const char*>(GLR(glGetString)(GL_VERSION)); // "OpenGL ES 3.2 ..."
    int major = 2; if (v) if (const char* es = std::strstr(v, "ES ")) std::sscanf(es + 3, "%d", &major);
    t_ctx->version = major;
  }
  return *t_ctx;
}
std::unordered_map<GLuint, BufferObj>& buffers() { return ctx().objects->buffers; }
std::unordered_map<GLuint, TextureObj>& allTextures() { return ctx().objects->textures; }
std::unordered_map<GLuint, Program>& programs() { return ctx().objects->programs; }
std::unordered_map<GLuint, std::string>& sources() { return ctx().objects->sources; }

// ---------------------------------------------------------------- configuration

std::string trim(const std::string& s) { size_t a = s.find_first_not_of(" \t\r\n"), b = s.find_last_not_of(" \t\r\n"); return a == std::string::npos ? "" : s.substr(a, b - a + 1); }
std::vector<std::string> split(const std::string& s) { std::vector<std::string> out; size_t at = 0; while (at <= s.size()) { size_t c = std::min(s.find(',', at), s.size()); std::string t = trim(s.substr(at, c - at)); if (!t.empty()) out.push_back(t); at = c + 1; } return out; }

// The wrapper's own settings, by name.
bool* boolSetting(const std::string& k) {
  Config& c = g_config; static const std::unordered_map<std::string, bool*> t = { { "mobile.enable", &c.enable }, { "mobile.menu", &c.menu }, { "mobile.skipRaster", &c.skipRaster }, { "mobile.logDraws", &c.logDraws }, { "mobile.dumpTextures", &c.dumpTextures },
    { "mobile.captureSkinned", &c.captureSkinned }, { "mobile.autoSky", &c.autoSky }, { "mobile.vertexColors", &c.vertexColors },
    { "mobile.streamedMeshes", &c.streamedMeshes }, { "mobile.pictureInScene", &c.pictureInScene }, { "mobile.readClipDistances", &c.readClipDistances }, { "mobile.matrix.transposed", &c.transposed }, { "mobile.materialColors", &c.materialColors }, { "mobile.movingOrigin", &c.movingOrigin }, { "mobile.matrix.perVertex", &c.perVertex }, { "mobile.shaderOpacity", &c.shaderOpacity }, { "mobile.traceVulkan", &c.traceVulkan }, { "mobile.matrix.find", &c.findMatrices }, { "mobile.skyFirst", &c.skyFirst }, { "mobile.projectedVertices", &c.projectedVertices }, { "mobile.otherCameras", &c.otherCameras }, { "mobile.softwareRays", &c.softwareRays }, { "mobile.gameLights", &c.gameLights } };
  auto it = t.find(k); return it == t.end() ? nullptr : it->second;
}
struct IntSetting { int* value; int low, high; };
const IntSetting* intSetting(const std::string& k) {
  Config& c = g_config; static const std::unordered_map<std::string, IntSetting> t = { { "mobile.textureSize", { &c.textureSize, 16, 4096 } }, { "mobile.blockTextures", { &c.blockTextures, 0, 64 } }, { "mobile.fieldOfView", { &c.fieldOfView, 10, 150 } }, { "mobile.texturesPerFrame", { &c.texturesPerFrame, 1, 1000 } }, { "mobile.evictFrames", { &c.evictFrames, 2, 1000000 } }, { "mobile.skinnedVertexLimit", { &c.skinnedVertexLimit, 0, 100000000 } } };
  auto it = t.find(k); return it == t.end() ? nullptr : &it->second;
}
// The texture categories that the wrapper itself acts on.
std::unordered_set<uint64_t>* ownSet(const std::string& k) {
  Config& c = g_config; return k == "rtx.uiTextures" ? &c.uiTextures : k == "rtx.lightmapTextures" ? &c.lightmapTextures : k == "rtx.smoothNormalsTextures" ? &c.smoothTextures : k == "rtx.antiCulling.antiCullingTextures" ? &c.keptTextures : k == "rtx.raytracedRenderTargetTextures" ? &c.screenTextures : k == "rtx.ignoreLights" ? &c.unlightingTextures : nullptr;
}
bool isOn(const std::string& v) { return v == "True" || v == "true" || v == "1"; }
bool setOwn(const std::string& k, const std::string& v) {
  if (bool* b = boolSetting(k)) { *b = isOn(v); return true; }
  if (auto* i = intSetting(k)) { *i->value = std::clamp(std::atoi(v.c_str()), i->low, i->high); return true; }
  if (k == "mobile.menuButton") { g_config.menuButton = v; return true; }
  if (k == "mobile.blocks") { g_config.blocks = v; return true; }
  return false;
}

// Settings that a single game needs, from games/. They come before the player's own, which win.
struct GameSettings { const char* game; const char* text; };
constexpr GameSettings kGameSettings[] = {
#include "games.inc"
  { "", "" }
};

void noteTags(const std::string& key, const std::string& names) {
  const bool list = key == "rtx.ignoreLights" || key == "rtx.lightConverter" || (key.size() > 8 && !key.compare(key.size() - 8, 8, "Textures"));
  if (!list) {
    return;
  }
  auto& own = g_tagsBySet[key];
  own.clear();
  for (const std::string& name : split(names)) {
    own.push_back(std::strtoull(name.c_str(), nullptr, 16));
  }
  g_tagged.clear();
  g_groundTags.clear();
  for (const auto& [set, tags] : g_tagsBySet) {
    (set == "rtx.terrainTextures" ? g_groundTags : g_tagged).insert(tags.begin(), tags.end());
  }
  ++g_tagVersion;
}

void readSetting(std::string s) {
  s = trim(s.substr(0, s.find('#'))); const size_t eq = s.find('=');
  if (eq == std::string::npos) return;
  const std::string k = trim(s.substr(0, eq)), v = trim(s.substr(eq + 1));
  static const std::pair<const char*, Role> roles[] = { { "mobile.matrix.world", kWorld }, { "mobile.matrix.view", kView }, { "mobile.matrix.projection", kProj }, { "mobile.matrix.modelView", kModelView }, { "mobile.matrix.viewProjection", kViewProj }, { "mobile.matrix.modelViewProjection", kMvp } };
  bool mine = setOwn(k, v);
  noteTags(k, v);
  if (k == "mobile.albedoSamplers") { g_config.albedoSamplers = split(v); mine = true; }
  if (k == "mobile.matrix.viewport") { g_config.viewport = split(v); mine = true; }
  if (k == "mobile.materialColorNames") { g_config.materialColorNames = split(v); mine = true; }
  for (auto& r : roles) if (k == r.first) { g_config.names[r.second] = split(v); mine = true; }
  if (k == "mobile.premultipliedAlpha") g_config.premultipliedAlpha = isOn(v);   // the runtime reads it too
  if (k == "rtx.enableRaytracing") g_config.rayTracing = isOn(v);
  if (k == "rtx.antiCulling.object.enable") g_config.keepObjects = isOn(v);
  if (auto* set = ownSet(k)) for (auto& h : split(v)) set->insert(std::strtoull(h.c_str(), nullptr, 16));
  if (!mine) g_config.runtime.emplace_back(k, v);
}

void loadGameSettings(std::string game) {
  // The copy next to the original has the original's ID with this at the end.
  constexpr const char* kCopy = ".remixplus"; const size_t n = std::strlen(kCopy);
  if (game.size() > n && !game.compare(game.size() - n, n, kCopy)) game.resize(game.size() - n);
  for (const GameSettings& g : kGameSettings) {
    if (!*g.game || game != g.game) continue;
    logf("settings made for %s", g.game);
    std::string line; for (const char* c = g.text; *c; ++c) { if (*c == '\n') { readSetting(line); line.clear(); } else line += *c; }
  }
}

void loadConfig() {
  if (g_configLoaded) return;
  g_configLoaded = true;
  std::vector<std::string> paths;
  if (const char* env = std::getenv("REMIX_MOBILE_CONF")) paths.push_back(env);
#ifdef __ANDROID__
  char package[256] = {}; if (FILE* f = std::fopen("/proc/self/cmdline", "r")) { size_t n = std::fread(package, 1, sizeof(package) - 1, f); package[n] = 0; std::fclose(f); }
  if (char* colon = std::strchr(package, ':')) *colon = 0;
  for (const char* dir : { "/data/data/", "/sdcard/Android/data/" }) for (const char* sub : { "/", "/files/" }) paths.push_back(std::string(dir) + package + sub + "remix_mobile.conf");
  loadGameSettings(package);
  g_config.path = std::string("/data/data/") + package + "/remix_mobile.conf"; g_config.folder = std::string("/data/data/") + package + "/";
#endif
  if (const char* env = std::getenv("REMIX_MOBILE_GAME")) loadGameSettings(env);
  FILE* f = nullptr; std::string path;
  for (auto& p : paths) if ((f = std::fopen(p.c_str(), "r"))) { path = p; break; }
  if (!f) { logf("no remix_mobile.conf, using defaults"); return; }
  logf("settings from %s", path.c_str()); g_config.path = path; g_config.folder = path.substr(0, path.rfind('/') + 1);
  char line[8192];
  while (std::fgets(line, sizeof(line), f)) readSetting(line);
  std::fclose(f);
}

bool startRuntime() {
  if (g_state != kUntried) return g_state == kRunning;
  g_state = kOff; loadConfig();
  if (!g_config.enable) return false;
  if (g_config.softwareRays) rpm::leaveRayHardware();
  // A run that ended with a stuck GPU: the next one starts small. After two in a row, the player has to switch ray tracing on.
  rpm::recorder::open(g_config.folder, kWrapperVersion);
  rpm::recorder::stage("starting");
  if (rpm::recorder::freezes() || rpm::recorder::hadResets()) {
    rpm::askLessOfGpu();
  }
  if (rpm::recorder::freezes()) {
    rpm::askLessOfGpu();
    if (rpm::recorder::freezes() > 1) {
      g_heldBack = true;
    }
  }
  remixapi_InitializeLibraryInfo init{ REMIXAPI_STRUCT_TYPE_INITIALIZE_LIBRARY_INFO, nullptr, REMIXAPI_VERSION_MAKE(REMIXAPI_VERSION_MAJOR, REMIXAPI_VERSION_MINOR, REMIXAPI_VERSION_PATCH) };
  remixapi_StartupInfo start{}; start.sType = REMIXAPI_STRUCT_TYPE_STARTUP_INFO;
  if (remixapi_InitializeLibrary(&init, &g_remix) != REMIXAPI_ERROR_CODE_SUCCESS) return false;
  auto e = g_remix.Startup(&start);
  if (e != REMIXAPI_ERROR_CODE_SUCCESS && e != REMIXAPI_ERROR_CODE_ALREADY_EXISTS) { remixapi_MobileCaps caps{}; caps.structSize = sizeof(caps); remixapi_mobile_GetCaps(&caps);
    g_problem = std::string("Ray tracing cannot run on this phone, so the game looks as usual. ") + (caps.deviceName[0] ? caps.deviceName : "The GPU") + " lacks " + caps.missing + ".";
    logf("ray tracing is off, the game renders as usual: %s lacks %s (error 0x%X)", caps.deviceName, caps.missing, unsigned(e)); return false; }
  remixapi_MobileStats gpu{}; gpu.structSize = sizeof(gpu); remixapi_mobile_GetStats(&gpu); remixapi_MobileCaps caps{}; caps.structSize = sizeof(caps); remixapi_mobile_GetCaps(&caps);
  rpm::profile::info(std::string("Remix Plus Mobile ") + kWrapperVersion + ", " + caps.deviceName + (gpu.rayTracingHardware ? ", ray tracing hardware" : ", software ray tracing"));
  for (auto& [k, v] : g_config.runtime) rpm::profile::info(k + " = " + v);
  g_dataFolders = rpm_menu::sharedFolders(); if (g_dataFolders.empty()) g_dataFolders = { g_config.folder.substr(0, g_config.folder.size() - (g_config.folder.size() > 1)) };
  std::string folders, name = "game"; for (const std::string& d : g_dataFolders) folders += (folders.empty() ? "" : ";") + d;
  if (FILE* f = std::fopen("/proc/self/cmdline", "r")) { char b[256] = {}; if (std::fread(b, 1, sizeof(b) - 1, f)) name = b; std::fclose(f); name = name.substr(name.find_last_of('/') + 1); }
  g_remix.SetConfigVariable("mobile.dataFolders", folders.c_str()); g_remix.SetConfigVariable("mobile.gameName", name.c_str());
  g_remix.SetConfigVariable("mobile.cacheFolder", g_config.folder.c_str()); // the sky takes a while to prepare the first time
  for (auto& [k, v] : g_config.runtime) if (g_remix.SetConfigVariable(k.c_str(), v.c_str()) != REMIXAPI_ERROR_CODE_SUCCESS) logf("setting ignored: %s = %s", k.c_str(), v.c_str());
  if (g_heldBack) {
    g_config.rayTracing = false;
    g_remix.SetConfigVariable("rtx.enableRaytracing", "False");
  }
  rpm::recorder::stage("building the shaders");
  if (g_config.rayTracing) rpm::canPresentWithin(0);   // starts building the shaders, often while the game still shows its own menu
  g_state = kRunning;
  return true;
}

// ---------------------------------------------------------------- matrices. float[16] in GL column-major memory: p' = p * M for row vectors.

void mul(const float* a, const float* b, float* out) { float r[16]; for (int i = 0; i < 4; ++i) for (int j = 0; j < 4; ++j) r[i * 4 + j] = a[i * 4] * b[j] + a[i * 4 + 1] * b[4 + j] + a[i * 4 + 2] * b[8 + j] + a[i * 4 + 3] * b[12 + j]; std::memcpy(out, r, 64); }
bool invert(const float* m, double* out) {
  double a[4][8]; for (int i = 0; i < 4; ++i) for (int j = 0; j < 8; ++j) a[i][j] = j < 4 ? m[i * 4 + j] : (j - 4 == i);
  for (int c = 0; c < 4; ++c) {
    int p = c; for (int r = c + 1; r < 4; ++r) if (std::fabs(a[r][c]) > std::fabs(a[p][c])) p = r;
    if (!(std::fabs(a[p][c]) > 1e-20)) return false;
    std::swap(a[p], a[c]); double d = a[c][c]; for (double& v : a[c]) v /= d;
    for (int r = 0; r < 4; ++r) if (r != c) { double k = a[r][c]; for (int j = 0; j < 8; ++j) a[r][j] -= k * a[c][j]; }
  }
  for (int i = 0; i < 4; ++i) for (int j = 0; j < 4; ++j) out[i * 4 + j] = a[i][4 + j];
  return true;
}
bool isAffine(const float* m) { return std::fabs(m[3]) + std::fabs(m[7]) + std::fabs(m[11]) < 1e-5f * (std::fabs(m[15]) + 1e-20f); }
bool isPerspective(const float* m) { float w = std::sqrt(m[3] * m[3] + m[7] * m[7] + m[11] * m[11]); return std::isfinite(w) && w > 1e-6f; }
bool isProjection(const float* m) { return std::fabs(std::fabs(m[11]) - 1) < 1e-3f && std::fabs(m[15]) < 1e-3f && std::fabs(m[3]) < 1e-5f && std::fabs(m[7]) < 1e-5f && m[0] != 0 && m[5] != 0; }

// Splits clip = view * projection when only the product is known. The view keeps any uniform scale.
bool decompose(const float* c, float* view, float* proj) {
  float w[3] = { c[3], c[7], c[11] }, k = std::sqrt(w[0] * w[0] + w[1] * w[1] + w[2] * w[2]);
  if (!(k > 1e-12f)) return false;
  float f[3] = { w[0] / k, w[1] / k, w[2] / k }, x[3], y[3], ax = c[0] * f[0] + c[4] * f[1] + c[8] * f[2], ay = c[1] * f[0] + c[5] * f[1] + c[9] * f[2];
  for (int i = 0; i < 3; ++i) { x[i] = c[i * 4] - ax * f[i]; y[i] = c[i * 4 + 1] - ay * f[i]; }
  float px = std::sqrt(x[0] * x[0] + x[1] * x[1] + x[2] * x[2]) / k, py = std::sqrt(y[0] * y[0] + y[1] * y[1] + y[2] * y[2]) / k;
  if (!(px > 1e-6f) || !(py > 1e-6f)) return false;
  float z[3] = { x[1] * y[2] - x[2] * y[1], x[2] * y[0] - x[0] * y[2], x[0] * y[1] - x[1] * y[0] };
  float s = z[0] * f[0] + z[1] * f[1] + z[2] * f[2] < 0 ? -1.0f : 1.0f; // right-handed views look down -z
  std::memset(view, 0, 64); std::memset(proj, 0, 64);
  proj[0] = px; proj[5] = py; proj[8] = s * ax / k; proj[9] = s * ay / k; proj[11] = s;
  for (int i = 0; i < 4; ++i) { view[i * 4 + 2] = s * c[i * 4 + 3]; view[i * 4] = (c[i * 4] - proj[8] * view[i * 4 + 2]) / px; view[i * 4 + 1] = (c[i * 4 + 1] - proj[9] * view[i * 4 + 2]) / py; }
  view[3] = view[7] = view[11] = 0; view[15] = 1;
  proj[10] = (c[2] * view[2] + c[6] * view[6] + c[10] * view[10]) / (k * k); proj[14] = c[14] - proj[10] * view[14]; // depth is linear in view z
  return true;
}
// Whether a triangle runs the other way round on the screen than in the space that this matrix starts from, seen right-handed.
// Left-handed engines such as Unity have it so for everything, and any engine for a mirrored object.
bool isMirrored(const float* m) {
  return m[0] * (m[5] * m[11] - m[7] * m[9]) - m[4] * (m[1] * m[11] - m[3] * m[9]) + m[8] * (m[1] * m[7] - m[3] * m[5]) > 0;
}
// Rotation and uniform scale only. A decomposed product passes when the object is not stretched, so its projection is right.
bool isRigid(const float* m, float* scale = nullptr) {
  float l[3], d[3]; for (int i = 0; i < 3; ++i) { l[i] = 0; d[i] = 0; const int j = (i + 1) % 3; for (int k = 0; k < 3; ++k) { l[i] += m[i * 4 + k] * m[i * 4 + k]; d[i] += m[i * 4 + k] * m[j * 4 + k]; } }
  const float mean = (l[0] + l[1] + l[2]) / 3; if (scale) *scale = std::sqrt(mean);
  for (int i = 0; i < 3; ++i) if (!(std::fabs(l[i] - mean) < 2e-3f * mean) || !(std::fabs(d[i]) < 1e-3f * mean)) return false;
  return mean > 0;
}
bool nearlyEqual(const float* a, const float* b) { float d = 0, n = 0; for (int i = 0; i < 16; ++i) { d = std::max(d, std::fabs(a[i] - b[i])); n = std::max(n, std::fabs(a[i])); } return d <= 1e-4f * n; }

// ---------------------------------------------------------------- programs

std::string simplify(const std::string& name) {
  std::string s = name.substr(0, name.find('[')); size_t dot = s.rfind('.'); if (dot != std::string::npos) s = s.substr(dot + 1);
  std::string out; for (char c : s) if (std::isalnum(static_cast<unsigned char>(c))) out += char(std::tolower(c));
  if (out.compare(0, 12, "hlslccmtx4x4") == 0) out = out.substr(12);
  return out;
}
bool has(const std::string& s, std::initializer_list<const char*> words) { for (const char* w : words) if (s.find(w) != std::string::npos) return true; return false; }
bool ends(const std::string& s, const char* e) { size_t n = std::strlen(e); return s.size() >= n && !s.compare(s.size() - n, n, e); }

// A name from a settings file, which is without the block that a Vulkan shader keeps the uniform in.
bool sameName(const std::string& uniform, const std::string& wanted) { return uniform == wanted || (uniform.size() > wanted.size() + 1 && ends(uniform, wanted.c_str()) && uniform[uniform.size() - wanted.size() - 1] == '.'); }

Role roleOf(const std::string& raw) {
  std::string plain = raw.substr(0, raw.find('['));
  for (int r = 0; r < kRoles; ++r) for (auto& n : g_config.names[r]) if (sameName(plain, n)) return Role(r);
  std::string s = simplify(raw);
  if (has(s, { "inv", "prev", "last", "shadow", "light", "normal", "texture", "texmat", "nonjitter", "bone", "joint", "worldtoobject", "worldtolocal" })) return kNone;
  if (has(s, { "modelviewproj", "worldviewproj", "mvp", "wvp", "objecttoclip", "localtoclip", "modeltoclip" })) return kMvp;
  if (has(s, { "viewproj", "projview", "matrixvp", "worldtoclip", "vpmatrix" }) || s == "vp" || s == "uvp" || s == "pv") return kViewProj;
  if (has(s, { "modelview", "worldview", "objecttoview", "mvmatrix" }) || ends(s, "matrixmv") || s == "mv" || s == "umv") return kModelView;
  if (has(s, { "worldtoview", "worldtocamera" })) return kView;
  if (has(s, { "objecttoworld", "modeltoworld", "localtoworld", "world", "model" })) return kWorld;
  if (has(s, { "proj" }) || ends(s, "matrixp")) return kProj;
  if (has(s, { "view", "camera" }) || ends(s, "matrixv")) return kView;
  return kNone;
}

void reflect(GLuint id, Program& p) {
  auto keepShaders = p.shaders; bool feedback = p.appFeedback, capture = p.capture;
  p = Program(); p.shaders = keepShaders; p.appFeedback = feedback; p.capture = capture;
  GLint ok = 0; GLR(glGetProgramiv)(id, GL_LINK_STATUS, &ok); if (!ok) return;
  p.linked = true; bool es3 = ctx().version >= 3; char name[512]; GLint n = 0;
  for (GLuint s : p.shaders) if (auto it = sources().find(s); it != sources().end()) {
    GLint kind = 0; GLR(glGetShaderiv)(s, GL_SHADER_TYPE, &kind); if (kind == GL_VERTEX_SHADER) p.vertexSource = it->second; else if (kind == GL_FRAGMENT_SHADER) { p.fragmentSource = it->second; p.cutout = it->second.find("discard") != std::string::npos; }
  }

  int bestPos = 0, bestUv = 0; GLR(glGetProgramiv)(id, GL_ACTIVE_ATTRIBUTES, &n);
  for (GLint i = 0; i < n; ++i) {
    GLint size; GLenum type; GLR(glGetActiveAttrib)(id, GLuint(i), sizeof(name), nullptr, &size, &type, name);
    int loc = GLR(glGetAttribLocation)(id, name); if (loc < 0 || loc >= int(kAttribs)) continue;
    p.attributes[name] = loc;
    if (p.about.size() < 400) { p.about += p.about.empty() ? "in " : ", "; p.about += name; }
    std::string s = simplify(name);
    if (has(s, { "weight", "joint", "bone", "blendindic", "skin" })) { p.skinned = true; continue; }
    if (p.matrixIndex < 0 && has(s, { "instance" }) && (type == GL_FLOAT || type == GL_INT || type == GL_UNSIGNED_INT)) { p.matrixIndex = loc; p.matrixIndexName = name; }
    int score = has(s, { "position" }) ? 4 : has(s, { "pos", "vertex" }) ? 3 : 0;
    if (has(s, { "normal", "color", "uv", "coord", "tangent", "instance" })) score = 0;
    if (type != GL_FLOAT_VEC2 && type != GL_FLOAT_VEC3 && type != GL_FLOAT_VEC4) score = 0;
    if (score > bestPos) { bestPos = score; p.position = loc; }
    if (p.normal < 0 && has(s, { "normal" })) p.normal = loc;
    if (p.color < 0 && has(s, { "color", "colour" })) p.color = loc;
    if (type == GL_INT || type == GL_UNSIGNED_INT) { if (p.layer < 0 || has(s, { "layer", "slice", "page", "aux", "texid", "texindex" })) p.layer = loc; continue; }
    std::string t = s; if (size_t v = t.find("vertex"); v != std::string::npos) t.erase(v, 6); // "vertex" holds the letters "tex"
    int uv = type != GL_FLOAT_VEC2 && type != GL_FLOAT_VEC3 && type != GL_FLOAT_VEC4 ? 0 : has(t, { "texcoord", "texturecoord", "uv" }) ? 6 : has(t, { "coord", "tex" }) || t == "st" || ends(t, "_st") ? 4 : 0;
    if (uv && has(t, { "light", "lm", "detail", "shadow" })) uv = 2;  // a second set, for light maps and the like
    if (!uv && type == GL_FLOAT_VEC2 && !score && !has(s, { "normal", "color", "tangent", "size", "wind" })) uv = 1; // nothing else is two numbers per vertex in most games
    if (uv && t.back() >= '1' && t.back() <= '9') --uv;
    if (uv > bestUv) { bestUv = uv; p.texcoord = loc; }
  }
  if (p.position < 0 && n > 0) p.position = 0;

  if (es3) { GLint blocks = 0; GLR(glGetProgramiv)(id, GL_ACTIVE_UNIFORM_BLOCKS, &blocks); for (GLint b = 0; b < blocks; ++b) { GLint binding = 0; GLR(glGetActiveUniformBlockiv)(id, GLuint(b), GL_UNIFORM_BLOCK_BINDING, &binding); p.blockBinding.push_back(GLuint(binding)); } }
  int bestSampler = -100; GLR(glGetProgramiv)(id, GL_ACTIVE_UNIFORMS, &n);
  for (GLint i = 0; i < n; ++i) {
    Uniform u; GLint size; GLR(glGetActiveUniform)(id, GLuint(i), sizeof(name), nullptr, &size, &u.type, name); u.name = name; u.size = size;
    const int index = int(p.uniforms.size()); const bool mat = u.type == GL_FLOAT_MAT4, vec4 = u.type == GL_FLOAT_VEC4, vec3 = u.type == GL_FLOAT_VEC3;
    // Matrices of 3 by 4 and the like, for the shader reader. They keep their columns apart by their own stride.
    const bool columns = mat || u.type == GL_FLOAT_MAT2 || u.type == GL_FLOAT_MAT3 || (u.type >= GL_FLOAT_MAT2x3 && u.type <= GL_FLOAT_MAT4x3);
    if (es3) {
      GLuint k = GLuint(i); GLint v = -1; GLR(glGetActiveUniformsiv)(id, 1, &k, GL_UNIFORM_BLOCK_INDEX, &v); u.block = v;
      if (v >= 0) { GLR(glGetActiveUniformsiv)(id, 1, &k, GL_UNIFORM_OFFSET, &u.offset); GLR(glGetActiveUniformsiv)(id, 1, &k, columns ? GL_UNIFORM_MATRIX_STRIDE : GL_UNIFORM_ARRAY_STRIDE, &u.stride); GLR(glGetActiveUniformsiv)(id, 1, &k, GL_UNIFORM_IS_ROW_MAJOR, &v); u.rowMajor = v > 0; }
    }
    std::string base = u.name.substr(0, u.name.find('[')), s = simplify(u.name);
    if (u.block < 0) {
      if (mat || vec4 || vec3) u.value.assign(size_t(size) * (mat ? 16 : 4), 0.0f);
      for (int e = 0; e < size; ++e) { GLint loc = GLR(glGetUniformLocation)(id, size > 1 ? (base + "[" + std::to_string(e) + "]").c_str() : name); if (loc >= 0) p.locations[loc] = { index, e }; }
    }
    if (mat || (vec4 && size == 4 && has(u.name, { "mtx4x4", "Matrix", "matrix" }))) { p.mat4s.push_back(index); Role r = roleOf(u.name); if (p.about.size() < 800) p.about += "; mat4 " + u.name + (u.block >= 0 ? " (block)" : ""); if (r != kNone && p.role[r] < 0) p.role[r] = index; }
    if ((vec4 || vec3) && size == 1 && p.tint < 0 && (s == "color" || s == "ucolor" || has(s, { "basecolor", "diffusecolor", "maincolor", "albedocolor", "tint" }))) p.tint = index;
    if (u.type == GL_SAMPLER_2D || u.type == GL_SAMPLER_2D_ARRAY) {
      p.samplers.push_back(index); GLint unit = 0, loc = GLR(glGetUniformLocation)(id, name); if (loc >= 0) GLR(glGetUniformiv)(id, loc, &unit); p.units[index] = unit;
      int score = has(s, { "maintex", "basemap", "basetex", "albedo", "diffuse", "basecolor", "colormap" }) ? 30 : has(s, { "tex", "map", "sampler", "tile", "atlas", "terrain", "color", "image" }) ? 10 : 0;
      if (u.type == GL_SAMPLER_2D_ARRAY) score += 4;                  // what else is in a program with an array is mostly an overlay
      if (!s.empty() && s.back() >= '0' && s.back() <= '9') score += s.back() == '0' ? 1 : -1; // texture0 before texture1, whatever order the driver lists them in
      if (has(s, { "light", "shadow", "normal", "bump", "lut", "spec", "env", "noise", "mask", "detail", "depth", "occlusion", "metal", "rough", "emiss", "ramp", "crack" })) score = -20;
      for (size_t o = 0; o < g_config.albedoSamplers.size(); ++o) if (g_config.albedoSamplers[o] == base) score = 1000 - int(o);
      if (score > bestSampler) { bestSampler = score; p.sampler = index; }
    }
    p.uniformByName[u.name] = index; p.uniforms.push_back(std::move(u));
  }
  if (bestSampler < -1) p.sampler = -1;
  // The color of an object without vertex colors. The first name that the program has counts.
  if (p.color < 0) for (auto& want : g_config.materialColorNames) for (size_t i = 0; i < p.uniforms.size() && p.materialColor < 0; ++i) if (sameName(p.uniforms[i].name, want)) p.materialColor = int(i);
  p.arraySampler = p.sampler >= 0 && p.uniforms[p.sampler].type == GL_SAMPLER_2D_ARRAY;
  if (p.sampler >= 0) p.about += "; texture " + p.uniforms[p.sampler].name + (p.arraySampler ? " (array)" : "") + (p.texcoord < 0 ? ", no texture coordinates found" : "");
  if (p.sampler >= 0) { std::string want = p.uniforms[p.sampler].name.substr(0, p.uniforms[p.sampler].name.find('[')) + "_ST"; for (size_t i = 0; i < p.uniforms.size(); ++i) if (p.uniforms[i].type == GL_FLOAT_VEC4 && p.uniforms[i].name.substr(0, p.uniforms[i].name.find('[')) == want) p.st = int(i); }
  if (g_config.logDraws) {
    static const char* const roles[] = { "world", "view", "projection", "modelView", "viewProjection", "mvp" }; std::string found;
    for (int r = 0; r < kRoles; ++r) if (p.role[r] >= 0) found += std::string(" ") + roles[r] + "=" + p.uniforms[p.role[r]].name;
    if (found.empty()) { found = " none by name; mat4:"; for (int m : p.mat4s) found += " " + p.uniforms[m].name; }
    logf("program %u: albedo=%s%s%s, matrices%s", id, p.sampler >= 0 ? p.uniforms[p.sampler].name.c_str() : "none", p.skinned ? ", skinned" : "", p.cutout ? ", cutout" : "", found.c_str());
  }
}

const float* readFloats(const Program& p, int index, int floats, float* out) {
  const Uniform& u = p.uniforms[index];
  if (u.block < 0) { if (int(u.value.size()) < floats) return nullptr; std::memcpy(out, u.value.data(), size_t(floats) * 4); return out; }
  const Context& c = *t_ctx; auto b = c.uniformBuffers.find(size_t(u.block) < p.blockBinding.size() ? p.blockBinding[u.block] : 0); if (b == c.uniformBuffers.end()) return nullptr;
  auto obj = buffers().find(GLuint(b->second[0])); if (obj == buffers().end()) return nullptr;
  const auto& data = obj->second.data; size_t at = size_t(b->second[1]) + size_t(u.offset), stride = floats == 16 ? size_t(std::max(u.stride, 16)) : 16;
  for (int row = 0; row * 4 < floats; ++row) { size_t bytes = size_t(std::min(4, floats - row * 4)) * 4; if (at + row * stride + bytes > data.size()) return nullptr; std::memcpy(out + row * 4, data.data() + at + row * stride, bytes); }
  if (floats == 16 && u.rowMajor) for (int i = 0; i < 4; ++i) for (int j = 0; j < i; ++j) std::swap(out[i * 4 + j], out[j * 4 + i]);
  return out;
}

// A uniform by the name that the shader's source gives it. For the shader reader.
bool uniformValue(GLuint id, const Program& p, const std::string& path, float* out, int count) {
  auto it = p.uniformByName.find(path); int element = 0;
  if (it == p.uniformByName.end() && !path.empty() && path.back() == ']') { const size_t b = path.rfind('['); element = std::atoi(path.c_str() + b + 1); it = p.uniformByName.find(path.substr(0, b) + "[0]"); if (it == p.uniformByName.end()) it = p.uniformByName.find(path.substr(0, b)); }
  if (it == p.uniformByName.end() && g_mirror.on && path.find('.') == std::string::npos) it = std::find_if(p.uniformByName.begin(), p.uniformByName.end(), [&](const auto& u) { return sameName(u.first, path); });
  if (it == p.uniformByName.end()) return false;                      // the driver removed it, so nothing that is visible needs it
  const Uniform& u = p.uniforms[size_t(it->second)];
  if (u.block < 0) {
    const size_t slot = u.type == GL_FLOAT_MAT4 ? 16 : 4, at = size_t(element) * slot;
    if (!u.value.empty() && at + size_t(count) <= u.value.size()) { std::memcpy(out, u.value.data() + at, size_t(count) * 4); return true; }
    const GLint loc = GLR(glGetUniformLocation)(id, path.c_str()); if (loc < 0) return false;
    float all[16] = {}; GLR(glGetUniformfv)(id, loc, all); std::memcpy(out, all, size_t(std::min(count, 16)) * 4); return true;
  }
  const Context& c = *t_ctx; auto b = c.uniformBuffers.find(size_t(u.block) < p.blockBinding.size() ? p.blockBinding[size_t(u.block)] : 0); if (b == c.uniformBuffers.end()) return false;
  auto obj = buffers().find(GLuint(b->second[0])); if (obj == buffers().end()) return false;
  int rows = count, columns = 1; switch (u.type) { case GL_FLOAT_MAT2: rows = columns = 2; break; case GL_FLOAT_MAT3: rows = columns = 3; break; case GL_FLOAT_MAT4: rows = columns = 4; break; case GL_FLOAT_MAT3x4: columns = 3; rows = 4; break; case GL_FLOAT_MAT4x3: columns = 4; rows = 3; break; case GL_FLOAT_MAT2x3: columns = 2; rows = 3; break; case GL_FLOAT_MAT3x2: columns = 3; rows = 2; break; case GL_FLOAT_MAT2x4: columns = 2; rows = 4; break; case GL_FLOAT_MAT4x2: columns = 4; rows = 2; break; default: break; }
  const bool whole = u.type == GL_INT || u.type == GL_UNSIGNED_INT || u.type == GL_BOOL || (u.type >= GL_INT_VEC2 && u.type <= GL_BOOL_VEC4);
  const size_t size = obj->second.data.size(), start = size_t(b->second[1]) + size_t(u.offset) + size_t(element) * size_t(std::max(u.stride, 0)) * size_t(columns);
  for (int k = 0; k < columns; ++k) for (int y = 0; y < rows; ++y) {
    const size_t at = start + (columns == 1 ? size_t(y) * 4 : u.rowMajor ? size_t(y * u.stride + k * 4) : size_t(k * u.stride + y * 4)); if (at + 4 > size || k * rows + y >= count) return false;
    if (whole) { int32_t i; std::memcpy(&i, obj->second.data.data() + at, 4); out[k * rows + y] = float(i); } else std::memcpy(out + k * rows + y, obj->second.data.data() + at, 4);
  }
  return true;
}

// Reads the game's shader again when a value that its answer depends on has changed.
void understand(GLuint id, Program& p) {
  ScopedCpuProfileZoneN("Read the game's shader");
  if (!p.opened) {
    p.opened = true; p.reader = rpm::ShaderReader::open(p.vertexSource, p.fragmentSource, &p.readProblem, g_config.readClipDistances);
    if (g_config.dumpTextures) for (auto [text, end] : { std::pair{ &p.vertexSource, "vert" }, { &p.fragmentSource, "frag" } }) {
      std::string dir = g_config.folder + "remix_shaders"; mkdir(dir.c_str(), 0755); if (FILE* f = std::fopen((dir + "/" + std::to_string(id) + "." + end).c_str(), "wb")) { std::fwrite(text->data(), 1, text->size(), f); std::fclose(f); }
    }
    if (!p.reader && g_config.logDraws) logf("program %u: its shader was not read: %s", id, p.readProblem.c_str());
  }
  if (!p.reader) return;
  // In fog or darkness the vertex color shows nothing, so ask again a little later.
  if (p.factsKey && !p.facts.visible && p.asked < 20 && g_frame >= p.askAgain) { ++p.asked; p.askAgain = g_frame + 30; p.readBefore.clear(); p.factsKey = 1; }
  uint64_t key = 0x72656164ull; for (const std::string& u : p.facts.uniforms) { float v[16] = {}; uniformValue(id, p, u, v, 16); key = hashBytes(v, sizeof(v), key); }
  if (key == p.factsKey) return;
  if (auto it = p.readBefore.find(key); it != p.readBefore.end()) { p.facts = it->second; p.factsKey = key; return; }
  auto baseName = [](const std::string& n) { return n.substr(0, n.find('[')); };
  try {
    const bool first = !p.factsKey; const std::string preferred = p.sampler >= 0 ? baseName(p.uniforms[size_t(p.sampler)].name) : "";
    std::string color; for (auto& [name, loc] : p.attributes) if (loc == p.color) color = name;
    auto skipped = [&](const std::string& n) { return p.notColor.count(n) != 0; };
    rpm::ShaderFacts f = p.reader->read([&](const std::string& n, float* out, int count) { return uniformValue(id, p, n, out, count); }, preferred, color, [&](const std::string& n) {
      if (skipped(n)) return -100000;
      if (std::find(g_config.albedoSamplers.begin(), g_config.albedoSamplers.end(), n) != g_config.albedoSamplers.end()) return 100000;
      return has(simplify(n), { "light", "shadow", "lm" }) ? -200 : has(simplify(n), { "mask", "detail", "crack", "noise", "lut" }) ? -100 : 0; });
    if (first) for (int s : p.samplers) if (f.sampled && baseName(p.uniforms[size_t(s)].name) == f.sampler) { p.sampler = s; p.arraySampler = p.uniforms[size_t(s)].type == GL_SAMPLER_2D_ARRAY; }
    if (auto a = p.attributes.find(f.attribute); f.mapped && a != p.attributes.end()) { p.texcoord = a->second; p.uvAt[0] = f.component[0]; p.uvAt[1] = f.component[1]; } else f.mapped = false;
    if (first) {
      char b[200]; std::snprintf(b, sizeof(b), "; read: color %s%s", f.sampled ? f.sampler.c_str() : "not found", !f.sampled ? "" : f.mapped ? "" : ", coordinates by name"); p.about += b;
      if (f.mapped) { std::snprintf(b, sizeof(b), " at %s (%.3g %.3g %.3g / %.3g %.3g %.3g)", f.attribute.c_str(), double(f.uv[0]), double(f.uv[1]), double(f.uv[2]), double(f.uv[3]), double(f.uv[4]), double(f.uv[5])); p.about += b; }
      if (!color.empty() && !(f.vertexColor && f.vertexAlpha)) p.about += !f.vertexColor ? ", vertex color is no color" : p.facts.bakedLight || f.bakedLight ? ", vertex color holds light" : ", vertex alpha is no opacity";
      if (f.vertexAlpha && !color.empty() && f.opacity[0] > 0.01f) { std::snprintf(b, sizeof(b), ", vertex alpha 0 to 1 is an opacity of %.2f to %.2f", double(f.opacity[0]), double(f.opacity[1])); p.about += b; }
      if (f.cutoutKnown && f.cutout) { std::snprintf(b, sizeof(b), ", alpha below %.2f is cut", double(f.alphaRef)); p.about += b; }
      if (g_config.logDraws) logf("program %u%s", id, p.about.c_str());
    }
    p.facts = f;
  } catch (const std::exception& e) {
    p.reader.reset(); p.readProblem = e.what(); p.facts = {}; p.about += "; not read: " + p.readProblem; if (g_config.logDraws) logf("program %u: its shader was not run: %s", id, e.what());
    return;
  }
  key = 0x72656164ull; for (const std::string& u : p.facts.uniforms) { float v[16] = {}; uniformValue(id, p, u, v, 16); key = hashBytes(v, sizeof(v), key); }
  if (p.readBefore.size() > 512) p.readBefore.clear();
  p.readBefore[key] = p.facts; p.factsKey = key;
}

// Vulkan turns the picture upside down and has depths from 0 to 1, or from 1 to 0. This makes the matrix one for OpenGL.
void toOpenGl(float* m, bool depth = true) {
  for (int i = 0; i < 4; ++i) {
    if (g_mirror.flipped) m[i * 4 + 1] = -m[i * 4 + 1];
    if (!depth) continue;
    m[i * 4 + 2] = g_mirror.reversedDepth ? m[i * 4 + 3] - 2 * m[i * 4 + 2] : 2 * m[i * 4 + 2] - m[i * 4 + 3];
  }
}

// Whether the matrices of a shader are found by running it. OpenGL games usually name them.
bool findsMatrices() { return g_mirror.on || g_config.findMatrices; }

bool isMatrix(const Uniform& u) { return u.size == 1 && (u.type == GL_FLOAT_MAT4 || u.type == GL_FLOAT_MAT3x4 || u.type == GL_FLOAT_MAT4x3) ? true : u.type == GL_FLOAT_VEC4 && (u.size == 4 || u.size == 3); }

// A matrix of any of these kinds, filled up to 4 by 4 and turned so that p' = p * M. The kinds with 12 numbers leave out what never changes.
bool readMatrix(GLuint id, const Program& p, int index, float* out) {
  const Uniform& u = p.uniforms[size_t(index)]; const bool rows = u.type == GL_FLOAT_MAT3x4 || (u.type == GL_FLOAT_VEC4 && u.size == 3), short_ = u.type == GL_FLOAT_MAT4x3;
  if (!rows && !short_) return readFloats(p, index, 16, out);
  float v[12] = {}; if (u.type != GL_FLOAT_VEC4) { if (!uniformValue(id, p, u.name, v, 12)) return false; }
  else for (int k = 0; k < 3; ++k) if (!uniformValue(id, p, u.name.substr(0, u.name.find('[')) + "[" + std::to_string(k) + "]", v + k * 4, 4)) return false;
  for (int i = 0; i < 4; ++i) { for (int j = 0; j < 3; ++j) out[i * 4 + j] = rows ? v[j * 4 + i] : v[i * 3 + j]; out[i * 4 + 3] = i == 3; }
  return true;
}

// The shader places the picture itself: pixel = xy / w * scale + offset - origin, then position = ((pixel + area.xy) * area.zw - 1) * w.
bool placedByShader(GLuint id, const Program& p, float* m) {
  float v[4][4] = {}; static const int kSize[4] = { 3, 3, 2, 4 };
  for (size_t k = 0; k < 4; ++k) if (!uniformValue(id, p, g_config.viewport[k], v[k], kSize[k])) return false;
  for (int i = 0; i < 4; ++i) for (int c = 0; c < 2; ++c) m[i * 4 + c] = m[i * 4 + c] * v[0][c] * v[3][c + 2] + m[i * 4 + 3] * ((v[1][c] - v[2][c] + v[3][c]) * v[3][c + 2] - 1);
  return true;
}

// What the shader does to a position, by running it. Returns false when that is no matrix.
bool runForClip(GLuint id, Program& p, float* out) {
  uint64_t key = 0x636c6970ull; for (const std::string& u : p.clipUniforms) { float v[16] = {}; uniformValue(id, p, u, v, 16); key = hashBytes(v, sizeof(v), key); }
  if (p.clipKey == key && !p.clipUniforms.empty()) { std::memcpy(out, p.clipNow, 64); return true; }
  std::string position; for (auto& [name, loc] : p.attributes) if (loc == p.position) position = name;
  double m[16]; std::vector<std::string> names; bool depth = true;
  if (!p.reader->clip([&](const std::string& n, float* v, int count) { return uniformValue(id, p, n, v, count); }, position, m, depth, names)) return false;
  // Without the depth of the shader, one that begins right in front of the eye stands in.
  p.clipDepth = depth; if (!depth) for (int i = 0; i < 4; ++i) m[i * 4 + 2] = m[i * 4 + 3] - (i == 3 ? 0.1 : 0);
  for (int i = 0; i < 16; ++i) out[i] = p.clipNow[i] = float(m[i]);
  p.clipUniforms = std::move(names); p.clipKey = 0x636c6970ull; for (const std::string& u : p.clipUniforms) { float v[16] = {}; uniformValue(id, p, u, v, 16); p.clipKey = hashBytes(v, sizeof(v), p.clipKey); }
  return true;
}

// Whether the code of a shader reads this member of a block.
bool usesMember(const std::string& source, const std::string& name) {
  const size_t dot = name.rfind('.'); if (dot == std::string::npos) return true;
  const std::string member = name.substr(dot, name.find('[', dot) - dot);
  for (size_t at = source.find(member); at != std::string::npos; at = source.find(member, at + 1)) if (const char next = at + member.size() < source.size() ? source[at + member.size()] : ' '; !std::isalnum(uint8_t(next)) && next != '_') return true;
  return false;
}

// Finds out which uniforms are the matrices of a shader without names. The shader shows where a vertex ends up, and the matrix of the camera
// is the one that leaves a plain transform when it is taken out of that. After that, the draws only read the two uniforms.
void learnMatrices(GLuint id, Program& p) {
  constexpr int kFound = 1, kFlatOnly = 2;
  if (p.learned == kFound || g_frame < p.learnAt) return;
  for (size_t i = 0; i < p.uniforms.size(); ++i) if (const Uniform& u = p.uniforms[i]; isMatrix(u) && (u.type == GL_FLOAT_MAT3x4 || u.type == GL_FLOAT_MAT4x3)) if (const Role r = roleOf(u.name); r != kNone && p.role[r] < 0) p.role[r] = int(i);
  // A block of uniforms lists all of its members, also those that this shader leaves alone.
  for (int& role : p.role) if (role >= 0 && p.uniforms[size_t(role)].block >= 0 && !usesMember(p.vertexSource, p.uniforms[size_t(role)].name)) role = -1;
  if (g_mirror.on && (p.role[kMvp] >= 0 || p.role[kViewProj] >= 0 || (p.role[kProj] >= 0 && (p.role[kModelView] >= 0 || p.role[kView] >= 0)))) {
    // Such a shader can also throw away what is outside of the screen, so running it would not help. Its own formula is known.
    float probe[16] = {}; p.ownViewport = g_config.viewport.size() == 4 && p.role[kProj] >= 0 && placedByShader(id, p, probe); p.learned = kFound; return;
  }
  if (!p.opened) { p.opened = true; p.reader = rpm::ShaderReader::open(p.vertexSource, p.fragmentSource, &p.readProblem, true); if (!p.reader && g_config.logDraws) logf("program %u: its shader was not read: %s", id, p.readProblem.c_str()); }
  p.learnAt = g_frame + (++p.tries < 5 ? 1 : 120);
  // An OpenGL shader that cannot be run keeps the matrices that its names tell.
  const int cannotRun = g_mirror.on || std::none_of(std::begin(p.role), std::end(p.role), [](int r) { return r >= 0; }) ? kFlatOnly : kFound;
  float clip[16]; double inverse[16];
  try { if (!p.reader || !runForClip(id, p, clip)) { p.learned = cannotRun; return; } } catch (const std::exception& e) { p.readProblem = e.what(); if (g_config.logDraws) logf("program %u: its shader was not run: %s", id, e.what()); p.reader.reset(); p.learned = cannotRun; return; }
  if (!isPerspective(clip)) { p.learned = kFlatOnly; return; }
  auto close = [&](const float* a, const float* b, bool depth) { float d = 0, n = 1e-6f; for (int i = 0; i < 16; ++i) if (depth || i % 4 != 2) { d = std::max(d, std::fabs(a[i] - b[i])); n = std::max(n, std::fabs(b[i])); } return d < 1e-4f * n; };
  auto same = [&](const float* a, const float* b) { return close(a, b, true); };
  auto turn = [](float* m) { for (int i = 0; i < 4; ++i) for (int j = 0; j < i; ++j) std::swap(m[i * 4 + j], m[j * 4 + i]); };
  struct Candidate { int index; bool turned; float m[16]; bool placed = false; }; std::vector<Candidate> all;
  for (size_t i = 0; i < p.uniforms.size(); ++i) if (const Uniform& u = p.uniforms[i]; isMatrix(u)) {
    Candidate c{ int(i), false, {}, false }; if (!readMatrix(id, p, int(i), c.m)) continue; all.push_back(c); if (g_config.viewport.size() == 4 && isPerspective(c.m)) if (Candidate own = c; placedByShader(id, p, own.m)) { own.placed = true; all.push_back(own); }
    if (u.type == GL_FLOAT_MAT3x4 || u.type == GL_FLOAT_MAT4x3 || u.size == 3) continue; turn(c.m); c.turned = true; all.push_back(c);
  }
  const Candidate *camera = nullptr, *world = nullptr, *view = nullptr; float left[16]; std::fill(std::begin(p.role), std::end(p.role), -1);
  for (const Candidate& c : all) if (!camera && close(c.m, clip, p.clipDepth)) { p.role[kMvp] = c.index; p.turned = c.turned << kMvp; p.learned = kFound; }
  for (const Candidate& c : all) {
    if (p.learned == kFound || !isPerspective(c.m) || !invert(c.m, inverse)) continue;
    double x[16], most = 0; for (int i = 0; i < 4; ++i) for (int j = 0; j < 4; ++j) { x[i * 4 + j] = 0; for (int k = 0; k < 4; ++k) x[i * 4 + j] += double(clip[i * 4 + k]) * inverse[k * 4 + j]; if (j < 3) most = std::max(most, std::fabs(x[i * 4 + j])); }
    if (!p.clipDepth) {                                                // three equations for three numbers in each row, without the depth
      double e[3][3], back[3][3]; static const int at[3] = { 0, 1, 3 }; for (int i = 0; i < 3; ++i) for (int j = 0; j < 3; ++j) e[i][j] = double(c.m[i * 4 + at[j]]);
      const double det = e[0][0] * (e[1][1] * e[2][2] - e[1][2] * e[2][1]) - e[0][1] * (e[1][0] * e[2][2] - e[1][2] * e[2][0]) + e[0][2] * (e[1][0] * e[2][1] - e[1][1] * e[2][0]); if (!(std::fabs(det) > 1e-20)) continue;
      for (int i = 0; i < 3; ++i) for (int j = 0; j < 3; ++j) back[j][i] = (e[(i + 1) % 3][(j + 1) % 3] * e[(i + 2) % 3][(j + 2) % 3] - e[(i + 1) % 3][(j + 2) % 3] * e[(i + 2) % 3][(j + 1) % 3]) / det;
      for (int i = 0; i < 4; ++i) { double r[3]; for (int j = 0; j < 3; ++j) r[j] = double(clip[i * 4 + at[j]]) - (i == 3 ? double(c.m[12 + at[j]]) : 0); for (int j = 0; j < 3; ++j) x[i * 4 + j] = r[0] * back[0][j] + r[1] * back[1][j] + r[2] * back[2][j]; x[i * 4 + 3] = i == 3; }
    }
    if (std::fabs(x[3]) + std::fabs(x[7]) + std::fabs(x[11]) > 1e-3 * std::max(most, 1e-6) || std::fabs(x[15] - 1) > 1e-2) continue;
    for (int i = 0; i < 16; ++i) left[i] = float(x[i]);
    const Candidate* fits = nullptr; for (const Candidate& w : all) if (&w != &c && isAffine(w.m) && same(left, w.m)) { fits = &w; break; }
    if (!camera || fits) { camera = &c; world = fits; }
    // The object, the camera and the lens each on their own.
    if (!fits) for (const Candidate& w : all) for (const Candidate& e : all) if (!view && &w != &e && w.index != e.index && isAffine(w.m) && isAffine(e.m)) { float both[16]; mul(w.m, e.m, both); if (same(both, left)) { camera = &c; world = &w; view = &e; } }
    if (fits || view) break;
  }
  if (camera && world && view) { p.ownViewport = camera->placed; p.role[kProj] = camera->index; p.role[kWorld] = world->index; p.role[kView] = view->index; p.turned = uint32_t(camera->turned) << kProj | uint32_t(world->turned) << kWorld | uint32_t(view->turned) << kView; p.learned = kFound; }
  else if (camera && world && !camera->placed && isProjection(camera->m)) { p.role[kProj] = camera->index; p.role[kModelView] = world->index; p.turned = uint32_t(camera->turned) << kProj | uint32_t(world->turned) << kModelView; p.learned = kFound; }
  else if (camera && world) { p.role[kViewProj] = camera->index; p.role[kWorld] = world->index; p.turned = uint32_t(camera->turned) << kViewProj | uint32_t(world->turned) << kWorld; p.learned = kFound; }
  else if (p.learned != kFound) { p.byRun = true; p.learned = kFound; }
  const std::string found = p.byRun ? "none in the uniforms, the shader is run for each draw" : p.role[kMvp] >= 0 ? "mvp " + p.uniforms[size_t(p.role[kMvp])].name : [&] { static const char* const roles[] = { "world", "view", "projection", "modelView", "viewProjection", "mvp" }; std::string s; for (int r = 0; r < kRoles; ++r) if (p.role[r] >= 0) s += (s.empty() ? "" : ", ") + std::string(roles[r]) + " " + p.uniforms[size_t(p.role[r])].name; return s; }();
  p.about += "; matrices found by running it: " + found; if (g_config.logDraws) logf("program %u: matrices: %s", id, found.c_str());
}

// The color of a material in a shader without names. Lights multiply the picture as well, but they lie with the camera, for all objects.
void learnTint(GLuint id, Program& p) {
  if (p.tint >= 0 || p.materialColor >= 0 || !p.reader || !p.facts.sampled || p.tintTries > 4 || g_frame < p.learnAt) return;
  ++p.tintTries; const int camera = p.role[kViewProj] >= 0 ? p.uniforms[size_t(p.role[kViewProj])].block : -1;
  for (size_t i = 0; i < p.uniforms.size() && p.tint < 0; ++i) if (const Uniform& u = p.uniforms[i]; (u.type == GL_FLOAT_VEC4 || u.type == GL_FLOAT_VEC3) && u.size == 1 && (u.block < 0 || u.block != camera)) {
    try { if (p.reader->tints([&](const std::string& n, float* out, int count) { return uniformValue(id, p, n, out, count); }, u.name, p.facts.sampler, p.tintAlpha)) p.tint = int(i); } catch (const std::exception&) { p.tintTries = 5; return; }
  }
  if (p.tint >= 0) { p.about += "; tinted by " + p.uniforms[size_t(p.tint)].name; if (g_config.logDraws) logf("program %u: tinted by %s", id, p.uniforms[size_t(p.tint)].name.c_str()); }
}

// Fills the record's matrices. Returns false when the draw is not a perspective 3D draw.
bool readMatrices(const Program& p, Record& r) {
  if (findsMatrices() && p.byRun) {
    try { if (!runForClip(ctx().program, const_cast<Program&>(p), r.clip) || !isPerspective(r.clip)) return false; } catch (const std::exception&) { return false; }
    if (g_mirror.on) toOpenGl(r.clip);
    return true;
  }
  if (findsMatrices() && p.learned != 1) return false;                        // drawn flat, or not understood
  float m[kRoles][16]; bool got[kRoles];
  for (int i = 0; i < kRoles; ++i) got[i] = p.role[i] >= 0 && (findsMatrices() ? readMatrix(ctx().program, p, p.role[i], m[i]) : readFloats(p, p.role[i], 16, m[i]) != nullptr);
  for (int role = 0; role < kRoles; ++role) if (p.turned >> role & 1 && got[role]) for (int i = 0; i < 4; ++i) for (int j = 0; j < i; ++j) std::swap(m[role][i * 4 + j], m[role][j * 4 + i]);
  if (findsMatrices() && p.ownViewport && got[kProj]) placedByShader(ctx().program, p, m[kProj]);
  if (g_mirror.on) for (Role role : { kProj, kViewProj, kMvp }) if (got[role]) toOpenGl(m[role], !p.ownViewport);
  // The shader multiplies these from the other side.
  if (g_config.transposed && !findsMatrices()) for (Role role : { kWorld, kView, kModelView }) if (got[role]) for (int i = 0; i < 4; ++i) for (int j = 0; j < i; ++j) std::swap(m[role][i * 4 + j], m[role][j * 4 + i]);
  if (g_config.viewport.size() == 4 && got[kProj] && !findsMatrices()) placedByShader(ctx().program, p, m[kProj]);
  if (!std::any_of(got, got + kRoles, [](bool b) { return b; })) // no known names: judge by the values
    for (int index : p.mat4s) { float v[16]; if (!readFloats(p, index, 16, v)) continue; Role role = isProjection(v) ? kProj : isPerspective(v) ? kMvp : isAffine(v) && std::fabs(v[15] - 1) < 1e-4f ? kModelView : kNone; if (role != kNone && !got[role]) { got[role] = true; std::memcpy(m[role], v, 64); } }
  if (got[kViewProj]) { std::memcpy(r.viewProj, m[kViewProj], 64); r.hasViewProj = true; }
  if (got[kView] && got[kProj]) { std::memcpy(r.view, m[kView], 64); std::memcpy(r.proj, m[kProj], 64); r.hasViewAndProj = true; if (!r.hasViewProj) { mul(r.view, r.proj, r.viewProj); r.hasViewProj = true; } }
  if (got[kWorld]) { std::memcpy(r.world, m[kWorld], 64); r.hasWorld = true; }
  if (got[kModelView]) { std::memcpy(r.modelView, m[kModelView], 64); if (got[kProj]) { std::memcpy(r.proj, m[kProj], 64); r.hasModelView = true; } }
  if (got[kMvp]) std::memcpy(r.clip, m[kMvp], 64);
  else if (r.hasModelView) mul(r.modelView, r.proj, r.clip);
  else if (r.hasViewProj) { if (r.hasWorld) mul(r.world, r.viewProj, r.clip); else { std::memcpy(r.clip, r.viewProj, 64); static const float I[16] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 }; std::memcpy(r.world, I, 64); r.hasWorld = true; } }
  else return false;
  if (r.hasViewProj && !isPerspective(r.viewProj)) return false;
  return isPerspective(r.clip);
}

// Some games keep their world far from zero and draw it around a point near the player, which their shader subtracts. The view-projection
// matrix belongs to that point. This makes it one for the world itself, so that the ground stays where it is when the point moves on.
void followOrigin(GLuint id, Program& p, Record& r) {
  if (!r.hasViewProj || r.hasViewAndProj || p.role[kViewProj] < 0 || p.role[kWorld] >= 0 || p.role[kMvp] >= 0 || !p.reader) return;
  auto keyNow = [&] { uint64_t key = 0x6f726967ull; for (const std::string& u : p.movedUniforms) { float v[16] = {}; uniformValue(id, p, u, v, 16); key = hashBytes(v, sizeof(v), key); } return key; };
  if (!p.movedKey || keyNow() != p.movedKey) {
    std::string position; for (auto& [name, loc] : p.attributes) if (loc == p.position) position = name;
    const bool first = !p.movedKey; p.moves = false; p.movedUniforms.clear();
    try { p.moves = p.reader->moved([&](const std::string& n, float* out, int count) { return uniformValue(id, p, n, out, count); }, position, p.uniforms[size_t(p.role[kViewProj])].name, p.movedBy, p.movedUniforms); }
    catch (const std::exception& e) { if (g_config.logDraws) logf("program %u: its origin was not found: %s", id, e.what()); }
    p.movedKey = keyNow();
    if (first) { p.about += p.moves ? "; drawn around a point that moves" : "; no moving origin"; if (g_config.logDraws) logf("program %u: moved by %g %g %g", id, p.movedBy[0], p.movedBy[1], p.movedBy[2]); }
  }
  if (!p.moves) return;
  for (int k = 0; k < 4; ++k) r.viewProj[12 + k] = float(p.movedBy[0] * double(r.viewProj[k]) + p.movedBy[1] * double(r.viewProj[4 + k]) + p.movedBy[2] * double(r.viewProj[8 + k]) + double(r.viewProj[12 + k]));
  std::memcpy(r.clip, r.viewProj, 64);
}

// Some games draw the parts of an object together, each with a matrix from a list. Whether this program does, and with which matrices.
int matrixList(const Program& p) { for (Role role : { kMvp, kWorld }) if (const int i = p.role[role]; i >= 0 && p.uniforms[size_t(i)].size > 1 && p.uniforms[size_t(i)].type == GL_FLOAT_MAT4 && p.uniforms[size_t(i)].block < 0) return i; return -1; }

// Gives the record the matrix of one part.
bool pickMatrix(GLuint id, Program& p, uint32_t part, Record& r) {
  const int list = matrixList(p); const Uniform& u = p.uniforms[size_t(list)];
  auto [it, fresh] = p.elements.try_emplace(part, int(part));
  if (fresh && p.reader) try { it->second = p.reader->element([&](const std::string& n, float* out, int count) { return uniformValue(id, p, n, out, count); }, p.matrixIndexName, part, u.name.substr(0, u.name.find('['))); } catch (const std::exception&) {}
  if (it->second < 0 || size_t(it->second + 1) * 16 > u.value.size()) return false;
  const float* m = u.value.data() + size_t(it->second) * 16;
  if (list == p.role[kMvp]) { std::memcpy(r.clip, m, 64); r.hasWorld = false; } else { std::memcpy(r.world, m, 64); if (r.hasViewProj) mul(r.world, r.viewProj, r.clip); }
  return true;
}

// ---------------------------------------------------------------- geometry

size_t typeSize(GLenum t) { switch (t) { case GL_BYTE: case GL_UNSIGNED_BYTE: return 1; case GL_SHORT: case GL_UNSIGNED_SHORT: case GL_HALF_FLOAT: case GL_HALF_FLOAT_OES: return 2; default: return 4; } }
size_t attribBytes(const Attrib& a) { return a.type == GL_INT_2_10_10_10_REV || a.type == GL_UNSIGNED_INT_2_10_10_10_REV ? 4 : typeSize(a.type) * size_t(a.size); }
float halfToFloat(uint16_t h) {
  uint32_t s = uint32_t(h & 0x8000) << 16, e = (h >> 10) & 31, m = h & 1023; if (e == 0) { float f = float(m) * (1.0f / 16777216.0f); return s ? -f : f; }
  uint32_t v = s | (e == 31 ? 0x7f800000u | m << 13 : (e + 112) << 23 | m << 13); float f; std::memcpy(&f, &v, 4); return f;
}
void decode(const Attrib& a, const uint8_t* p, float out[4]) {
  out[0] = out[1] = out[2] = 0; out[3] = 1;
  if (a.type == GL_INT_2_10_10_10_REV || a.type == GL_UNSIGNED_INT_2_10_10_10_REV) {
    uint32_t v; std::memcpy(&v, p, 4); bool sg = a.type == GL_INT_2_10_10_10_REV;
    for (int i = 0; i < 4; ++i) { int bits = i < 3 ? 10 : 2; int32_t x = int32_t((v >> (10 * i)) & ((1u << bits) - 1)); if (sg && (x >> (bits - 1))) x -= 1 << bits; out[i] = a.norm ? std::max(float(x) / float((1 << (bits - (sg ? 1 : 0))) - 1), -1.0f) : float(x); }
    return;
  }
  for (int i = 0; i < a.size && i < 4; ++i) switch (a.type) {
    case GL_FLOAT: std::memcpy(&out[i], p + i * 4, 4); break;
    case GL_HALF_FLOAT: case GL_HALF_FLOAT_OES: { uint16_t h; std::memcpy(&h, p + i * 2, 2); out[i] = halfToFloat(h); break; }
    case GL_BYTE: { auto v = int8_t(p[i]); out[i] = a.norm ? std::max(v / 127.0f, -1.0f) : v; break; }
    case GL_UNSIGNED_BYTE: out[i] = a.norm ? p[i] / 255.0f : p[i]; break;
    case GL_SHORT: { int16_t v; std::memcpy(&v, p + i * 2, 2); out[i] = a.norm ? std::max(v / 32767.0f, -1.0f) : v; break; }
    case GL_UNSIGNED_SHORT: { uint16_t v; std::memcpy(&v, p + i * 2, 2); out[i] = a.norm ? v / 65535.0f : v; break; }
    case GL_INT: { int32_t v; std::memcpy(&v, p + i * 4, 4); out[i] = float(v); break; }
    case GL_UNSIGNED_INT: { uint32_t v; std::memcpy(&v, p + i * 4, 4); out[i] = float(v); break; }
    case GL_FIXED: { int32_t v; std::memcpy(&v, p + i * 4, 4); out[i] = float(v) / 65536.0f; break; }
    default: break;
  }
}

struct DrawCall { GLenum mode; GLsizei count; GLint first; GLenum indexType; const void* indices; GLint baseVertex; GLsizei instances; };

bool readIndices(const DrawCall& d, const Vao& vao, std::vector<uint32_t>& out) {
  std::vector<uint32_t> raw(size_t(d.count));
  if (d.indexType == 0) for (GLsizei i = 0; i < d.count; ++i) raw[size_t(i)] = uint32_t(d.first + i);
  else {
    const size_t size = typeSize(d.indexType); const uint8_t* src = static_cast<const uint8_t*>(d.indices);
    if (vao.elements) { auto b = buffers().find(vao.elements); size_t at = reinterpret_cast<size_t>(d.indices); if (b == buffers().end() || at + size * size_t(d.count) > b->second.data.size()) return false; src = b->second.data.data() + at; }
    if (!src) return false;
    for (size_t i = 0; i < raw.size(); ++i) { uint32_t v = 0; std::memcpy(&v, src + i * size, size); raw[i] = v; }
  }
  const uint32_t restart = d.indexType == GL_UNSIGNED_BYTE ? 0xff : d.indexType == GL_UNSIGNED_SHORT ? 0xffff : 0xffffffffu;
  if (d.mode == GL_TRIANGLES) out = std::move(raw);
  else for (size_t start = 0, i = 0; i <= raw.size(); ++i) {
    if (i < raw.size() && !(d.indexType && raw[i] == restart)) continue;
    for (size_t k = start; k + 2 < i; ++k) { uint32_t a = d.mode == GL_TRIANGLE_FAN ? raw[start] : raw[k], b = raw[k + 1], c = raw[k + 2]; if (d.mode == GL_TRIANGLE_STRIP && ((k - start) & 1)) std::swap(a, b); if (a != b && b != c && a != c) { out.push_back(a); out.push_back(b); out.push_back(c); } }
    start = i + 1;
  }
  out.resize(out.size() / 3 * 3);
  if (d.baseVertex) for (uint32_t& v : out) v = uint32_t(int64_t(v) + d.baseVertex);
  return !out.empty();
}

// Turns the draw into Remix vertices with compact indices. False when its data is not on the CPU side.
bool readGeometry(const Context& c, const Program& p, const DrawCall& d, bool flip, std::vector<remixapi_HardcodedVertex>& vertices, std::vector<uint32_t>& indices, uint32_t& lowest, std::vector<uint32_t>* layers = nullptr, int layerAt = -1) {
  const Vao& vao = c.vaos.at(c.vao);
  if (!readIndices(d, vao, indices)) return false;
  auto [lo, hi] = std::minmax_element(indices.begin(), indices.end()); lowest = *lo; const size_t count = size_t(*hi) - lowest + 1;
  if (count > 4000000) return false;
  struct Source { const uint8_t* data; size_t stride; const Attrib* a; } src[5]; std::vector<uint8_t> padded[5]; const int locs[5] = { p.position, p.normal, p.texcoord, g_config.vertexColors ? p.color : -1, layers ? layerAt >= 0 ? layerAt : p.layer : -1 };
  for (int k = 0; k < 5; ++k) {
    src[k] = { nullptr, 0, nullptr }; if (locs[k] < 0) continue;
    const Attrib& a = vao.a[locs[k]];
    if (!a.on || a.divisor) { if (k == 0) return false; continue; }
    const size_t bytes = attribBytes(a), stride = a.stride ? size_t(a.stride) : bytes; const uint8_t* base = static_cast<const uint8_t*>(a.ptr);
    if (a.buffer) { auto b = buffers().find(a.buffer); size_t at = reinterpret_cast<size_t>(a.ptr); const size_t size = b == buffers().end() ? 0 : b->second.data.size(), end = at + stride * *hi + bytes; if (at + stride * *hi + bytes / size_t(std::max(a.size, 1)) > size) { if (k == 0) return false; continue; } base = b->second.data.data() + at;
      // The last vertex can end behind the buffer. OpenGL reads zeros there.
      if (end > size) { padded[k].assign(base, base + (size - at)); padded[k].resize(end - at); base = padded[k].data(); } }
    if (!base) { if (k == 0) return false; continue; }
    src[k] = { base, stride, &a };
  }
  vertices.assign(count, {}); if (layers) layers->assign(count, 0);
  for (size_t i = 0; i < count; ++i) {
    auto& v = vertices[i]; float f[4]; const size_t at = lowest + i;
    decode(*src[0].a, src[0].data + at * src[0].stride, f); std::memcpy(v.position, f, 12); if (src[0].a->size == 4 && f[3] != 0 && f[3] != 1) for (float& x : v.position) x /= f[3];
    if (src[1].data) { decode(*src[1].a, src[1].data + at * src[1].stride, f); std::memcpy(v.normal, f, 12); }
    if (src[2].data) { decode(*src[2].a, src[2].data + at * src[2].stride, f); v.texcoord[0] = f[p.uvAt[0]]; v.texcoord[1] = f[p.uvAt[1]]; if (layers && layerAt < 0 && src[2].a->size >= 3) (*layers)[i] = uint32_t(std::max(0.0f, f[2] + 0.5f)); }
    if (src[4].data) { decode(*src[4].a, src[4].data + at * src[4].stride, f); (*layers)[i] = uint32_t(std::max(0.0f, f[0] + 0.001f)); }
    v.color = 0xffffffff;
    if (src[3].data) { decode(*src[3].a, src[3].data + at * src[3].stride, f); auto b = [](float x) { return uint32_t(std::lround(std::clamp(x, 0.0f, 1.0f) * 255)); }; if (!p.facts.vertexColor) f[0] = f[1] = f[2] = 1; if (!p.facts.vertexAlpha) f[3] = 1; else if (g_config.shaderOpacity) { f[3] = p.facts.opacity[0] + (p.facts.opacity[1] - p.facts.opacity[0]) * std::clamp(f[3], 0.0f, 1.0f); if (p.facts.opacity[0] > 0.01f && g_config.premultipliedAlpha) for (int k = 0; k < 3; ++k) f[k] *= f[3]; } if (const float top = std::max({ f[0], f[1], f[2] }); p.facts.bakedLight && top > 0) for (int k = 0; k < 3; ++k) f[k] /= top; v.color = b(f[3]) << 24 | b(f[0]) << 16 | b(f[1]) << 8 | b(f[2]); }
  }
  for (uint32_t& i : indices) i -= lowest;
  if (flip) for (size_t i = 0; i < indices.size(); i += 3) std::swap(indices[i + 1], indices[i + 2]);
  return true;
}

// Rounds an object off: corners in the same place share one normal, weighted by the size of the triangles around them.
void smoothNormals(std::vector<remixapi_HardcodedVertex>& vertices, const std::vector<uint32_t>& indices) {
  struct Sum { double n[3] = {}; }; std::unordered_map<uint64_t, Sum> sums; auto at = [&](uint32_t i) -> Sum& { float p[3]; for (int k = 0; k < 3; ++k) p[k] = vertices[i].position[k] + 0.0f; return sums[hashBytes(p, 12, 0x6e6f726dull)]; };
  for (size_t i = 0; i + 2 < indices.size(); i += 3) {
    const float *a = vertices[indices[i]].position, *b = vertices[indices[i + 1]].position, *c = vertices[indices[i + 2]].position; double e[3], f[3]; for (int k = 0; k < 3; ++k) { e[k] = double(b[k] - a[k]); f[k] = double(c[k] - a[k]); }
    const double n[3] = { e[1] * f[2] - e[2] * f[1], e[2] * f[0] - e[0] * f[2], e[0] * f[1] - e[1] * f[0] }; for (size_t j = 0; j < 3; ++j) { Sum& s = at(indices[i + j]); for (int k = 0; k < 3; ++k) s.n[k] += n[k]; }
  }
  for (uint32_t i = 0; i < vertices.size(); ++i) { const Sum& s = at(i); const double l = std::sqrt(s.n[0] * s.n[0] + s.n[1] * s.n[1] + s.n[2] * s.n[2]); for (int k = 0; k < 3; ++k) vertices[i].normal[k] = l > 0 ? float(s.n[k] / l) : 0; }
}

remixapi_MeshHandle createMesh(uint64_t hash, const std::vector<remixapi_HardcodedVertex>& v, const std::vector<uint32_t>& i) {
  remixapi_MeshInfoSurfaceTriangles s{}; s.vertices_values = v.data(); s.vertices_count = v.size(); s.indices_values = i.data(); s.indices_count = i.size();
  remixapi_MeshInfo m{}; m.sType = REMIXAPI_STRUCT_TYPE_MESH_INFO; m.hash = hash; m.surfaces_values = &s; m.surfaces_count = 1; remixapi_MeshHandle h = nullptr;
  return g_remix.CreateMesh(&m, &h) == REMIXAPI_ERROR_CODE_SUCCESS ? h : nullptr;
}

void addMesh(SceneMesh& m, uint64_t key, const std::vector<remixapi_HardcodedVertex>& vertices, const std::vector<uint32_t>& indices) {
  m.handle = createMesh(key, vertices, indices); m.triangles = uint32_t(indices.size() / 3); for (auto& v : vertices) for (float x : v.position) m.radius = std::max(m.radius, std::fabs(x));
}
remixapi_MaterialHandle tileMaterial(const Record& r, const TextureObj& t, int tile);
uint64_t tileName(const TextureObj& t, int tile);
// One mesh for each layer that the triangles use. The first vertex of a triangle decides.
void addLayers(uint64_t key, const std::vector<remixapi_HardcodedVertex>& vertices, const std::vector<uint32_t>& indices, const std::vector<uint32_t>& layers, const TextureObj* t) {
  std::map<uint32_t, std::vector<uint32_t>> byLayer; for (size_t i = 0; i + 2 < indices.size(); i += 3) { auto& l = byLayer[layers[indices[i]]]; l.insert(l.end(), &indices[i], &indices[i] + 3); }
  std::vector<uint64_t> parts; std::vector<uint32_t> place(vertices.size());
  for (auto& [layer, list] : byLayer) {
    std::fill(place.begin(), place.end(), ~0u); std::vector<remixapi_HardcodedVertex> used; for (uint32_t& i : list) { if (place[i] == ~0u) { place[i] = uint32_t(used.size()); used.push_back(vertices[i]); } i = place[i]; }
    const uint64_t part = hashValue(layer, hashValue(key, 0x6c61796572ull)); if (t && g_config.smoothTextures.count(t->layers[std::min<size_t>(layer, t->layers.size() - 1)].hash)) smoothNormals(used, list);
    SceneMesh& m = g_meshes[part]; m.layer = layer; m.used = g_frame; if (!m.handle) addMesh(m, part, used, list); parts.push_back(part);
  }
  g_meshes[key].parts = std::move(parts);
}

// One mesh with a surface and a material for each picture of the sheet in the lists. The lists are used up.
void addTileMesh(SceneMesh& m, uint64_t key, const std::vector<remixapi_HardcodedVertex>& vertices, std::map<int, std::vector<uint32_t>>& byTile, const Record& r, const TextureObj& t) {
  const float across = float(t.sheet->across);
  std::vector<std::vector<remixapi_HardcodedVertex>> own;
  own.reserve(byTile.size());
  std::vector<remixapi_MeshInfoSurfaceTriangles> surfaces;
  std::vector<uint32_t> place(vertices.size());
  size_t triangles = 0;
  m.tiles.clear();
  for (auto& [tile, list] : byTile) {
    std::fill(place.begin(), place.end(), ~0u);
    auto& used = own.emplace_back();
    for (uint32_t& i : list) {
      if (place[i] == ~0u) {
        place[i] = uint32_t(used.size());
        used.push_back(vertices[i]);
      }
      i = place[i];
    }
    if (tile >= 0) {
      for (auto& v : used) {
        v.texcoord[0] = v.texcoord[0] * across - float(tile % t.sheet->across);
        v.texcoord[1] = v.texcoord[1] * across - float(tile / t.sheet->across);
      }
    }
    if (g_config.smoothTextures.count(tileName(t, tile))) {
      smoothNormals(used, list);
    }
    remixapi_MeshInfoSurfaceTriangles s{};
    s.vertices_values = used.data();
    s.vertices_count = used.size();
    s.indices_values = list.data();
    s.indices_count = list.size();
    s.material = tileMaterial(r, t, tile);
    surfaces.push_back(s);
    m.tiles.push_back(tile);
    triangles += list.size() / 3;
    for (auto& v : used) {
      for (float x : v.position) {
        m.radius = std::max(m.radius, std::fabs(x));
      }
    }
  }
  remixapi_MeshInfo i{};
  i.sType = REMIXAPI_STRUCT_TYPE_MESH_INFO;
  i.hash = key;
  i.surfaces_values = surfaces.data();
  i.surfaces_count = uint32_t(surfaces.size());
  if (surfaces.empty() || g_remix.CreateMesh(&i, &m.handle) != REMIXAPI_ERROR_CODE_SUCCESS) {
    m.handle = nullptr;
    return;
  }
  m.triangles = uint32_t(triangles);
}

// Finds out which pictures of a sheet have a tag, when that has changed.
const Marked& findMarked(const TextureObj& t, bool blend) {
  const int count = t.sheet->across * t.sheet->across;
  Marked& s = t.sheet->marked[blend];
  if (s.at == g_tagVersion) {
    return s;
  }
  s = { {}, g_tagVersion, 0 };
  const bool any = !g_tagged.empty() || (blend && !g_groundTags.empty());
  for (int tile = -1; any && tile < count; ++tile) {
    if (const uint64_t name = tileName(t, tile); g_tagged.count(name) || (blend && g_groundTags.count(name))) {
      s.tiles.push_back(tile);
      s.signature = hashValue(tile * 2 + int(g_config.smoothTextures.count(name)), s.signature);
    }
  }
  return s;
}

// Divides a draw by the pictures of the sheet that its triangles show. Triangles that show more than one keep the whole sheet.
// A picture with a tag gets a mesh of its own, because many tags are for whole objects. The others share one.
void addTiles(SceneMesh& m, uint64_t key, const std::vector<remixapi_HardcodedVertex>& vertices, const std::vector<uint32_t>& indices, const Record& r, const TextureObj& t) {
  const float across = float(t.sheet->across); std::map<int, std::vector<uint32_t>> byTile;
  for (size_t i = 0; i + 2 < indices.size(); i += 3) {
    float at[2]; int tile[2]; bool fits = true;
    for (int k = 0; k < 2; ++k) { at[k] = 0; for (size_t j = 0; j < 3; ++j) at[k] += vertices[indices[i + j]].texcoord[k] * across / 3; tile[k] = int(std::floor(at[k])); for (size_t j = 0; j < 3; ++j) fits &= std::fabs(vertices[indices[i + j]].texcoord[k] * across - float(tile[k]) - 0.5f) < 0.52f; }
    auto& list = byTile[fits && tile[0] >= 0 && tile[1] >= 0 && tile[0] < t.sheet->across && tile[1] < t.sheet->across ? tile[1] * t.sheet->across + tile[0] : -1]; list.insert(list.end(), &indices[i], &indices[i] + 3);
  }
  std::vector<uint64_t> parts;
  auto part = [&](int tile, std::map<int, std::vector<uint32_t>>& lists) {
    const uint64_t name = hashValue(tile, hashValue(key, 0x6d61726b6564ull));
    SceneMesh& own = g_meshes[name];
    own.used = g_frame;
    if (!own.handle) {
      own.born = g_frame;
      addTileMesh(own, name, vertices, lists, r, t);
    }
    parts.push_back(name);
  };
  for (int tile : t.sheet->marked[r.blend].tiles) {
    if (auto list = byTile.extract(tile)) {
      std::map<int, std::vector<uint32_t>> one;
      one.insert(std::move(list));
      part(tile, one);
    }
  }
  if (parts.empty()) {
    addTileMesh(m, key, vertices, byTile, r, t);
    return;
  }
  if (!byTile.empty()) {
    part(-2, byTile);
  }
  m.parts = std::move(parts);
}

// A skinned shader poses its vertices on the GPU. Running it once more as points with transform feedback returns the pose.
bool captureSkinned(Context& c, uint32_t first, uint32_t count, GLuint& buffer) {
  ScopedCpuProfileZoneN("Capture a character");
  GLboolean active = GL_FALSE; GLR(glGetBooleanv)(GL_TRANSFORM_FEEDBACK_ACTIVE, &active);
  if (active || int(count) > g_config.skinnedVertexLimit) return false;
  if (c.captureUsed == c.captureBuffers.size()) { GLuint b = 0; GLR(glGenBuffers)(1, &b); c.captureBuffers.emplace_back(b, 0); }
  auto& slot = c.captureBuffers[c.captureUsed++]; buffer = slot.first;
  GLint object = 0, generic = 0, indexed = 0; GLR(glGetIntegerv)(GL_TRANSFORM_FEEDBACK_BINDING, &object); GLR(glBindTransformFeedback)(GL_TRANSFORM_FEEDBACK, 0);
  GLR(glGetIntegerv)(GL_TRANSFORM_FEEDBACK_BUFFER_BINDING, &generic); GLR(glGetIntegeri_v)(GL_TRANSFORM_FEEDBACK_BUFFER_BINDING, 0, &indexed);
  const GLboolean discarding = GLR(glIsEnabled)(GL_RASTERIZER_DISCARD);
  next_glBindBuffer(GL_TRANSFORM_FEEDBACK_BUFFER, buffer);
  if (slot.second < GLsizeiptr(count) * 16) { slot.second = GLsizeiptr(count) * 16; next_glBufferData(GL_TRANSFORM_FEEDBACK_BUFFER, slot.second, nullptr, GL_STREAM_READ); }
  next_glBindBufferBase(GL_TRANSFORM_FEEDBACK_BUFFER, 0, buffer);
  next_glEnable(GL_RASTERIZER_DISCARD); GLR(glBeginTransformFeedback)(GL_POINTS); next_glDrawArrays(GL_POINTS, GLint(first), GLsizei(count)); GLR(glEndTransformFeedback)();
  if (!discarding) next_glDisable(GL_RASTERIZER_DISCARD);
  next_glBindBufferBase(GL_TRANSFORM_FEEDBACK_BUFFER, 0, GLuint(indexed)); next_glBindBuffer(GL_TRANSFORM_FEEDBACK_BUFFER, GLuint(generic)); GLR(glBindTransformFeedback)(GL_TRANSFORM_FEEDBACK, GLuint(object));
  return true;
}

// ---------------------------------------------------------------- our own GL work

const char* const kQuadVs = "attribute vec2 p; varying highp vec2 uv; void main() { uv = p * 0.5 + 0.5; gl_Position = vec4(p, 0.0, 1.0); }";
const char* const kOverlayFs = "precision mediump float; varying highp vec2 uv; uniform sampler2D t; void main() { gl_FragColor = vec4(texture2D(t, vec2(uv.x, 1.0 - uv.y)).rgb, 1.0); }";
const char* const kCopyFs = "precision highp float; varying highp vec2 uv; uniform sampler2D t; uniform float srgb; void main() { vec4 c = texture2D(t, uv);"
  " if (srgb > 0.5) c.rgb = mix(c.rgb * 12.92, 1.055 * pow(max(c.rgb, vec3(0.0031308)), vec3(1.0 / 2.4)) - 0.055, step(vec3(0.0031308), c.rgb)); gl_FragColor = c; }";

const char* const kCopyArrayVs = "#version 300 es\nin vec2 p; out highp vec2 uv; void main() { uv = p * 0.5 + 0.5; gl_Position = vec4(p, 0.0, 1.0); }";
const char* const kCopyArrayFs = "#version 300 es\nprecision highp float; in highp vec2 uv; out vec4 o; uniform highp sampler2DArray t; uniform float srgb, layer; void main() { vec4 c = texture(t, vec3(uv, layer));"
  " if (srgb > 0.5) c.rgb = mix(c.rgb * 12.92, 1.055 * pow(max(c.rgb, vec3(0.0031308)), vec3(1.0 / 2.4)) - 0.055, step(vec3(0.0031308), c.rgb)); o = c; }";

// The traced picture is small. What the game has drawn at the same moment tells where its edges are, and has the textures in full size.
// So each traced pixel counts by how much the game's picture is alike there, and is scaled by how much this spot differs from it.
const char* const kDetailVs = "#version 300 es\nin vec2 p; out highp vec2 uv; void main() { uv = p * 0.5 + 0.5; gl_Position = vec4(p, 0.0, 1.0); }";
const char* const kDetailFs = "#version 300 es\nprecision highp float; in highp vec2 uv; out vec4 o; uniform highp sampler2D t, game; uniform vec2 size; uniform float level;\n"
  "void main() { vec2 at = vec2(uv.x, 1.0 - uv.y) * size - 0.5, f = fract(at); ivec2 corner = ivec2(floor(at)), last = ivec2(size) - 1; vec3 here = textureLod(game, uv, 0.0).rgb, sum = vec3(0.0); float total = 0.0;\n"
  " for (int k = 0; k < 4; ++k) { ivec2 s = ivec2(k & 1, k >> 1), q = clamp(corner + s, ivec2(0), last); vec2 there = (vec2(q) + 0.5) / size; vec3 traced = texelFetch(t, q, 0).rgb, there_ = textureLod(game, vec2(there.x, 1.0 - there.y), level).rgb, d = here - there_;\n"
  "  float w = (mix(1.0 - f.x, f.x, float(s.x)) * mix(1.0 - f.y, f.y, float(s.y)) + 0.02) * (exp(-dot(d, d) * 40.0) + 1e-4);\n"
  "  sum += w * traced * traced * clamp((here * here + 0.02) / (there_ * there_ + 0.02), 0.25, 4.0); total += w; }\n"
  " o = vec4(sqrt(sum / total), 1.0); }";

// Snapdragon GSR 1 (third_party/gsr), a pass that enlarges the traced picture and sharpens its edges.
const char* const kGsrVs = "#version 310 es\nin vec2 p; layout(location = 0) out highp vec4 at; void main() { at = vec4(p.x * 0.5 + 0.5, 0.5 - p.y * 0.5, 0.0, 1.0); gl_Position = vec4(p, 0.0, 1.0); }";
const char* const kGsrFs =
#include "gsr1_gles.inc"
;

GLuint buildProgram(const char* fs, const char* vs = kQuadVs) {
  GLuint p = GLR(glCreateProgram)();
  for (auto [type, src] : { std::pair{ GLenum(GL_VERTEX_SHADER), vs }, { GLenum(GL_FRAGMENT_SHADER), fs } }) { GLuint s = GLR(glCreateShader)(type); next_glShaderSource(s, 1, &src, nullptr); GLR(glCompileShader)(s); next_glAttachShader(p, s); GLR(glDeleteShader)(s); }
  GLR(glBindAttribLocation)(p, 0, "p"); GLR(glBindAttribLocation)(p, 1, "t"); GLR(glBindAttribLocation)(p, 2, "c"); next_glLinkProgram(p);
  GLint ok = 0; GLR(glGetProgramiv)(p, GL_LINK_STATUS, &ok); if (!ok) { char log[512] = {}; GLR(glGetProgramInfoLog)(p, sizeof(log), nullptr, log); logf("overlay shader: %s", log); }
  next_glUseProgram(p); next_glUniform1i(GLR(glGetUniformLocation)(p, "t"), 0);
  return p;
}

// Saves everything our quads touch, and puts it back.
uint64_t g_framesBetween = 0;                                            // made by the frame generation
struct StateGuard {
  Context& c; bool es3; GLint fboDraw = 0, fboRead = 0, viewport[4], sampler = 0, packBuffer = 0, unpackBuffer = 0, pack[2] = {}, unpack[5] = {}, texture = 0, textureArray = 0; GLboolean mask[4], depthMask;
  GLboolean on[6]; static constexpr GLenum caps[6] = { GL_BLEND, GL_DEPTH_TEST, GL_CULL_FACE, GL_SCISSOR_TEST, GL_STENCIL_TEST, GL_DITHER };
  static constexpr GLenum unpackNames[5] = { GL_UNPACK_ALIGNMENT, GL_UNPACK_ROW_LENGTH, GL_UNPACK_SKIP_ROWS, GL_UNPACK_SKIP_PIXELS, GL_UNPACK_IMAGE_HEIGHT };
  explicit StateGuard(Context& context) : c(context), es3(context.version >= 3) {
    auto get = GLR(glGetIntegerv); get(es3 ? GL_DRAW_FRAMEBUFFER_BINDING : GL_FRAMEBUFFER_BINDING, &fboDraw); if (es3) get(GL_READ_FRAMEBUFFER_BINDING, &fboRead);
    get(GL_VIEWPORT, viewport); GLR(glGetBooleanv)(GL_COLOR_WRITEMASK, mask); GLR(glGetBooleanv)(GL_DEPTH_WRITEMASK, &depthMask);
    for (int i = 0; i < 6; ++i) { on[i] = GLR(glIsEnabled)(caps[i]); next_glDisable(caps[i]); }
    next_glColorMask(1, 1, 1, 1); next_glDepthMask(0);
    get(GL_PACK_ALIGNMENT, &pack[0]); GLR(glPixelStorei)(GL_PACK_ALIGNMENT, 4);
    for (int i = 0; i < (es3 ? 5 : 1); ++i) { get(unpackNames[i], &unpack[i]); GLR(glPixelStorei)(unpackNames[i], i ? 0 : 4); }
    if (es3) { get(GL_PACK_ROW_LENGTH, &pack[1]); GLR(glPixelStorei)(GL_PACK_ROW_LENGTH, 0); get(GL_PIXEL_PACK_BUFFER_BINDING, &packBuffer); get(GL_PIXEL_UNPACK_BUFFER_BINDING, &unpackBuffer); next_glBindBuffer(GL_PIXEL_PACK_BUFFER, 0); next_glBindBuffer(GL_PIXEL_UNPACK_BUFFER, 0); next_glBindVertexArray(0); }
    next_glActiveTexture(GL_TEXTURE0); get(GL_TEXTURE_BINDING_2D, &texture); if (es3) { get(GL_TEXTURE_BINDING_2D_ARRAY, &textureArray); get(GL_SAMPLER_BINDING, &sampler); GLR(glBindSampler)(0, 0); }
    next_glBindBuffer(GL_ARRAY_BUFFER, 0);
    next_glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
    if (next_glVertexAttribDivisor) for (GLuint i = 0; i < 3; ++i) if (c.vaos[0].a[i].divisor) next_glVertexAttribDivisor(i, 0);
    for (GLuint i = 1; i < kAttribs; ++i) if (c.vaos[0].a[i].on) next_glDisableVertexAttribArray(i);
  }
  void quad() const { static const float v[] = { -1, -1, 3, -1, -1, 3 }; next_glEnableVertexAttribArray(0); next_glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, v); next_glDrawArrays(GL_TRIANGLES, 0, 3); }
  ~StateGuard() {
    const Vao& base = c.vaos[0];
    for (GLuint i = 0; i < kAttribs; ++i) {
      const Attrib& a = base.a[i];
      if (i < 3) { next_glBindBuffer(GL_ARRAY_BUFFER, a.buffer); next_glVertexAttribPointer(i, a.size, a.type, a.norm, a.stride, a.ptr); if (a.divisor && next_glVertexAttribDivisor) next_glVertexAttribDivisor(i, a.divisor); }
      if (a.on) next_glEnableVertexAttribArray(i); else if (i < 3) next_glDisableVertexAttribArray(i);
    }
    next_glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, base.elements);
    if (es3) { next_glBindVertexArray(c.vao); next_glBindBuffer(GL_PIXEL_PACK_BUFFER, GLuint(packBuffer)); next_glBindBuffer(GL_PIXEL_UNPACK_BUFFER, GLuint(unpackBuffer)); GLR(glPixelStorei)(GL_PACK_ROW_LENGTH, pack[1]); GLR(glBindSampler)(0, GLuint(sampler)); }
    next_glBindBuffer(GL_ARRAY_BUFFER, c.bound[GL_ARRAY_BUFFER]);
    GLR(glPixelStorei)(GL_PACK_ALIGNMENT, pack[0]); for (int i = 0; i < (es3 ? 5 : 1); ++i) GLR(glPixelStorei)(unpackNames[i], unpack[i]);
    next_glBindTexture(GL_TEXTURE_2D, GLuint(texture)); if (es3) next_glBindTexture(GL_TEXTURE_2D_ARRAY, GLuint(textureArray)); next_glActiveTexture(GL_TEXTURE0 + c.unit); next_glUseProgram(c.program);
    if (es3) { next_glBindFramebuffer(GL_DRAW_FRAMEBUFFER, GLuint(fboDraw)); next_glBindFramebuffer(GL_READ_FRAMEBUFFER, GLuint(fboRead)); } else next_glBindFramebuffer(GL_FRAMEBUFFER, GLuint(fboDraw));
    for (int i = 0; i < 6; ++i) if (on[i]) next_glEnable(caps[i]);
    next_glColorMask(mask[0], mask[1], mask[2], mask[3]); next_glDepthMask(depthMask); next_glViewport(viewport[0], viewport[1], viewport[2], viewport[3]);
  }
};
constexpr GLenum StateGuard::caps[6]; constexpr GLenum StateGuard::unpackNames[5];

bool isSrgb(GLenum f) { return f == GL_SRGB8 || f == GL_SRGB8_ALPHA8 || f == GL_SRGB_EXT || f == GL_SRGB_ALPHA_EXT || f == GL_COMPRESSED_SRGB8_ETC2 || f == GL_COMPRESSED_SRGB8_PUNCHTHROUGH_ALPHA1_ETC2 || f == GL_COMPRESSED_SRGB8_ALPHA8_ETC2_EAC || (f >= GL_COMPRESSED_SRGB8_ALPHA8_ASTC_4x4_KHR && f <= GL_COMPRESSED_SRGB8_ALPHA8_ASTC_12x12_KHR); }

// A small copy for the menu. It outlives the game's own texture, and shows a layer of an array like any other texture.
void keepThumbnail(uint64_t hash, uint32_t width, uint32_t height, const std::vector<uint8_t>& pixels, int w, int h) {
  Thumbnail& out = g_thumbnails[hash]; if (out.texture) return;
  const int step = std::max(1, (std::max(w, h) + 95) / 96), tw = std::max(1, w / step), th = std::max(1, h / step); std::vector<uint8_t> small(size_t(tw) * size_t(th) * 4);
  for (int y = 0; y < th; ++y) for (int x = 0; x < tw; ++x) for (int k = 0; k < 4; ++k) {
    int sum = 0, n = 0; for (int j = y * step; j < std::min(h, (y + 1) * step); ++j) for (int i = x * step; i < std::min(w, (x + 1) * step); ++i, ++n) sum += pixels[(size_t(j) * size_t(w) + size_t(i)) * 4 + size_t(k)];
    small[(size_t(y) * size_t(tw) + size_t(x)) * 4 + size_t(k)] = uint8_t(sum / std::max(n, 1));
  }
  out.width = width; out.height = height; out.born = g_frame; GLR(glGenTextures)(1, &out.texture); next_glBindTexture(GL_TEXTURE_2D, out.texture);
  next_glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, tw, th, 0, GL_RGBA, GL_UNSIGNED_BYTE, small.data());
  const GLint filter = std::max(w, h) <= 64 ? GL_NEAREST : GL_LINEAR; next_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, filter); next_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, filter);
  next_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE); next_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
}

// Lets the driver decode the texture (ASTC, ETC2 and all others) by drawing it, reads it back once and hands it to Remix. Returns the pixels it read.
// Makes the pixels of a color see-through. They get the color of a pixel beside them, so that nothing shines through at the edges.
void cutKey(std::vector<uint8_t>& pixels, const uint8_t* key) {
  auto isKey = [&](size_t i) { for (size_t k = 0; k < 3; ++k) if (std::abs(int(pixels[i + k]) - int(key[k])) > 4) return false; return true; };
  uint8_t last[3] = {}; bool known = false;
  for (size_t i = 0; i + 3 < pixels.size() && !known; i += 4) if (!isKey(i)) { std::memcpy(last, &pixels[i], 3); known = true; }
  for (size_t i = 0; i + 3 < pixels.size(); i += 4) if (isKey(i)) { std::memcpy(&pixels[i], last, 3); pixels[i + 3] = 0; } else std::memcpy(last, &pixels[i], 3);
}

bool readTexture(Context& c, const StateGuard& guard, const TextureObj& t, GLuint id, uint32_t layer, std::vector<uint8_t>& pixels, int& w, int& h) {
  const bool array = t.target == GL_TEXTURE_2D_ARRAY; const int limit = g_config.textureSize; float scale = std::min(1.0f, float(limit) / float(std::max(t.width, t.height)));
  w = std::max(1, int(std::lround(float(t.width) * scale))); h = std::max(1, int(std::lround(float(t.height) * scale)));
  if (!c.copyProgram) { c.copyProgram = buildProgram(kCopyFs); c.copySrgb = GLR(glGetUniformLocation)(c.copyProgram, "srgb"); GLR(glGenFramebuffers)(1, &c.copyFbo); GLR(glGenTextures)(1, &c.copyTexture); }
  if (array && !c.copyArrayProgram) { c.copyArrayProgram = buildProgram(kCopyArrayFs, kCopyArrayVs); c.copyArraySrgb = GLR(glGetUniformLocation)(c.copyArrayProgram, "srgb"); c.copyArrayLayer = GLR(glGetUniformLocation)(c.copyArrayProgram, "layer"); }
  next_glBindTexture(GL_TEXTURE_2D, c.copyTexture);
  if (c.copySize != limit) { next_glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, limit, limit, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr); next_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST); c.copySize = limit; }
  next_glBindFramebuffer(GL_FRAMEBUFFER, c.copyFbo); next_glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, c.copyTexture, 0);
  if (GLR(glCheckFramebufferStatus)(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) return false;
  const GLenum target = array ? GL_TEXTURE_2D_ARRAY : GL_TEXTURE_2D; next_glBindTexture(target, id);
  // A texture whose smaller mips are still missing reads as black through its own filter. Level 0 is enough here.
  GLint own[3] = {}; constexpr GLenum names[3] = { GL_TEXTURE_MIN_FILTER, GL_TEXTURE_WRAP_S, GL_TEXTURE_WRAP_T };
  if (c.version >= 3) {
    if (!c.copySampler) { GLR(glGenSamplers)(1, &c.copySampler); next_glSamplerParameteri(c.copySampler, GL_TEXTURE_MIN_FILTER, GL_LINEAR); next_glSamplerParameteri(c.copySampler, GL_TEXTURE_MAG_FILTER, GL_LINEAR); next_glSamplerParameteri(c.copySampler, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE); next_glSamplerParameteri(c.copySampler, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE); }
    next_glBindSampler(0, c.copySampler);
  } else for (int i = 0; i < 3; ++i) { GLR(glGetTexParameteriv)(target, names[i], &own[i]); next_glTexParameteri(target, names[i], i ? GL_CLAMP_TO_EDGE : GL_LINEAR); }
  next_glUseProgram(array ? c.copyArrayProgram : c.copyProgram); GLR(glUniform1f)(array ? c.copyArraySrgb : c.copySrgb, isSrgb(t.internal) ? 1.0f : 0.0f); if (array) GLR(glUniform1f)(c.copyArrayLayer, float(layer));
  next_glViewport(0, 0, w, h); guard.quad();
  if (c.version >= 3) next_glBindSampler(0, 0); else for (int i = 0; i < 3; ++i) next_glTexParameteri(target, names[i], own[i]);
  pixels.resize(size_t(w) * size_t(h) * 4); GLR(glReadPixels)(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
  if (t.keyed) cutKey(pixels, t.key);
  return true;
}

size_t sendTexture(Context& c, const StateGuard& guard, TextureObj& t, GLuint id, uint32_t layer) {
  TextureObj::Layer& l = t.layers[layer]; auto fail = [&] { l.failed = true; ++g_texturesFailed; return size_t(0); };
  std::vector<uint8_t> pixels; int w = 0, h = 0; if (!readTexture(c, guard, t, id, layer, pixels, w, h)) return fail();
  if (t.renderedFrame) {
    l.drawn = t.renderedFrame / 30 + 1;
    l.content = hashBytes(pixels.data(), pixels.size(), 0x636f6e74656e74ull) | 1;
  }
  remixapi_TextureInfoHostImportEXT again{};
  again.sType = REMIXAPI_STRUCT_TYPE_TEXTURE_INFO_HOST_IMPORT_EXT;
  again.flags = REMIXAPI_TEXTURE_HOST_IMPORT_FLAG_REPLACE;
  remixapi_TextureInfo info{}; info.sType = REMIXAPI_STRUCT_TYPE_TEXTURE_INFO; if (t.renderedFrame) info.pNext = &again; info.hash = l.hash; info.width = uint32_t(w); info.height = uint32_t(h); info.depth = info.mipLevels = 1; info.format = REMIXAPI_FORMAT_R8G8B8A8_UNORM; info.data = pixels.data(); info.dataSize = pixels.size();
  remixapi_TextureHandle handle = nullptr;
  if (g_remix.CreateTexture(&info, &handle) != REMIXAPI_ERROR_CODE_SUCCESS) return fail();
  g_remixTextures[l.hash] = { handle, g_frame }; l.sent = l.hash; keepThumbnail(l.hash, t.width, t.height, pixels, w, h);
  if (g_config.logDraws) logf("texture 0x%016llX %ux%u layer %u format 0x%X", static_cast<unsigned long long>(l.hash), t.width, t.height, layer, t.internal);
  if (g_config.dumpTextures) {
    std::string dir = g_config.folder + "remix_textures"; mkdir(dir.c_str(), 0755); char name[40]; std::snprintf(name, sizeof(name), "/%016llX.tga", static_cast<unsigned long long>(l.hash));
    if (FILE* f = std::fopen((dir + name).c_str(), "wb")) { uint8_t head[18] = { 0, 0, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0, uint8_t(w), uint8_t(w >> 8), uint8_t(h), uint8_t(h >> 8), 32, 0x28 }; for (size_t i = 0; i < pixels.size(); i += 4) std::swap(pixels[i], pixels[i + 2]); std::fwrite(head, 1, 18, f); std::fwrite(pixels.data(), 1, pixels.size(), f); std::fclose(f); }
  }
  return size_t(w) * size_t(h);
}

// The texture to trace with: the current content if Remix has it, else the content before it, so a texture that changes all the time does not vanish.
// A picture that the game draws itself has other content all the time. This name for it stays, see rtx.raytracedRenderTargetTextures.
uint64_t pictureName(GLuint id, const TextureObj& t) { const uint64_t what[3] = { id, uint64_t(t.width) << 32 | t.height, t.internal }; return hashBytes(what, sizeof(what), 0x70696374757265ull); }

uint64_t textureFor(GLuint id, uint32_t layer) {
  ScopedCpuProfileZoneN("Look up texture");
  auto found = allTextures().find(id); if (!id || found == allTextures().end() || !found->second.width) return 0;
  TextureObj& t = found->second; TextureObj::Layer& l = t.layers[std::min<size_t>(layer, t.layers.size() - 1)]; layer = uint32_t(&l - t.layers.data());
  if (t.renderedFrame) {
    // The game drew this one itself, so no upload names its content. While the game keeps drawing it, it is read again twice a second.
    // Its name stays, or a tag would be lost with the next reading. One that is drawn only once gets the name of its content, which is the same in every run.
    const uint64_t version = t.renderedFrame / 30 + 1;
    const bool settled = l.content && l.drawn > t.renderedFrame / 30 && t.renderedFrame + 60 < g_frame;
    const uint64_t name = settled ? l.content : pictureName(id, t);
    if (name != l.hash) {
      l.hash = name;
      l.failed = false;
    }
    if (g_config.screenTextures.count(name)) {
      return name;
    }
    if (l.drawn != version && !l.failed) {
      g_wanted.insert(id | uint64_t(layer) << 32);
    }
  }
  if (!l.hash) return 0;
  if (auto s = g_remixTextures.find(l.hash); s != g_remixTextures.end()) { s->second.second = g_frame; return l.hash; }
  if (!l.failed) g_wanted.insert(id | uint64_t(layer) << 32);
  if (auto s = g_remixTextures.find(l.sent); l.sent && s != g_remixTextures.end()) { s->second.second = g_frame; return l.sent; }
  return l.failed ? 0 : l.hash;
}

uint64_t tileName(const TextureObj& t, int tile) { const int64_t what[4] = { t.width, t.height, t.sheet->across, tile }; return hashBytes(what, sizeof(what), 0x7368656574ull) | 1; }
uint64_t sheetVersion(const TextureObj& t) { return t.renderedFrame ? hashValue(t.renderedFrame / 30, 0x647261776eull) : t.layers[0].hash; }

// The name of one picture of a sheet. Asks for it when Remix does not have it yet, or when the game has drawn the sheet again.
uint64_t tileFor(GLuint id, TextureObj& t, int tile) {
  const uint64_t name = tileName(t, tile); if (sheetVersion(t) != t.sheet->version) g_wanted.insert(id | uint64_t(0xffffffffu) << 32);
  if (auto s = g_remixTextures.find(name); s != g_remixTextures.end()) s->second.second = g_frame; else g_wantedTiles.insert({ id, tile });
  return name;
}

// Hands one picture to Remix under its name. A picture that has changed takes the place of the old one.
void sendTile(TextureObj& t, int tile) {
  Sheet& s = *t.sheet; if (s.pixels.empty()) return;
  const bool all = tile < 0; const int w = all ? s.width : s.width / s.across, h = all ? s.height : s.height / s.across, x0 = all ? 0 : tile % s.across * w, y0 = all ? 0 : tile / s.across * h;
  std::vector<uint8_t> pixels(size_t(w) * size_t(h) * 4); for (int y = 0; y < h; ++y) std::memcpy(&pixels[size_t(y) * size_t(w) * 4], &s.pixels[(size_t(y0 + y) * size_t(s.width) + size_t(x0)) * 4], size_t(w) * 4);
  const uint64_t name = tileName(t, tile), content = hashBytes(pixels.data(), pixels.size(), 1); auto known = g_remixTextures.find(name);
  if (known != g_remixTextures.end() && s.sent[tile] == content) return;
  remixapi_TextureInfoHostImportEXT again{}; again.sType = REMIXAPI_STRUCT_TYPE_TEXTURE_INFO_HOST_IMPORT_EXT; again.flags = REMIXAPI_TEXTURE_HOST_IMPORT_FLAG_REPLACE;
  remixapi_TextureInfo info{}; info.sType = REMIXAPI_STRUCT_TYPE_TEXTURE_INFO; info.pNext = &again; info.hash = name; info.width = uint32_t(w); info.height = uint32_t(h); info.depth = info.mipLevels = 1; info.format = REMIXAPI_FORMAT_R8G8B8A8_UNORM; info.data = pixels.data(); info.dataSize = pixels.size();
  remixapi_TextureHandle handle = nullptr; if (g_remix.CreateTexture(&info, &handle) != REMIXAPI_ERROR_CODE_SUCCESS) { ++g_texturesFailed; return; }
  if (g_config.logDraws && known == g_remixTextures.end()) logf("texture 0x%016llX %dx%d, number %d of a sheet", static_cast<unsigned long long>(name), w, h, tile);
  g_remixTextures[name] = { handle, g_frame }; s.sent[tile] = content; keepThumbnail(name, uint32_t(w), uint32_t(h), pixels, w, h);
}

void sendSheets(Context& c, const StateGuard& guard) {
  for (auto it = g_wanted.begin(); it != g_wanted.end();) {
    if (*it >> 32 != 0xffffffffu) { ++it; continue; }
    if (auto t = allTextures().find(GLuint(*it)); t != allTextures().end() && t->second.sheet) {
      Sheet& s = *t->second.sheet; const uint64_t version = sheetVersion(t->second);
      if (readTexture(c, guard, t->second, t->first, 0, s.pixels, s.width, s.height)) { s.version = version; std::vector<int> inUse; for (auto& [tile, content] : s.sent) inUse.push_back(tile); for (int tile : inUse) if (g_remixTextures.count(tileName(t->second, tile))) sendTile(t->second, tile); }
    }
    it = g_wanted.erase(it);
  }
  for (auto it = g_wantedTiles.begin(); it != g_wantedTiles.end();) { auto t = allTextures().find(it->first); if (t != allTextures().end() && t->second.sheet) { if (t->second.sheet->pixels.empty()) { ++it; continue; } sendTile(t->second, it->second); } it = g_wantedTiles.erase(it); }
}

// The menu also lists the pictures of a sheet that nothing has shown yet, so that they can get a tag beforehand. A picture in a single color or without anything to see is an empty place.
void listSheets(const StateGuard&) {
  if (g_listOpen + 2 <= g_frame) {
    return;
  }
  for (auto& [id, t] : allTextures()) {
    if (!t.sheet || t.sheet->pixels.empty()) {
      continue;
    }
    Sheet& s = *t.sheet;
    // A sky or a font has the size of a sheet too, but nothing shows single pictures of it.
    if (std::count_if(s.sent.begin(), s.sent.end(), [](const auto& picture) { return picture.first >= 0; }) < 2) {
      continue;
    }
    const int w = s.width / s.across;
    const int h = s.height / s.across;
    if (w < 1 || h < 1) {
      continue;
    }
    auto pictureOf = [&](int tile) {
      std::vector<uint8_t> pixels(size_t(w) * size_t(h) * 4);
      for (int y = 0; y < h; ++y) {
        std::memcpy(&pixels[size_t(y) * size_t(w) * 4], &s.pixels[(size_t(tile / s.across * h + y) * size_t(s.width) + size_t(tile % s.across * w)) * 4], size_t(w) * 4);
      }
      return pixels;
    };
    if (s.listedVersion != s.version || s.listed.empty()) {
      s.listedVersion = s.version;
      s.listed.clear();
      for (int tile = 0; tile < s.across * s.across; ++tile) {
        const std::vector<uint8_t> pixels = pictureOf(tile);
        const bool clear = pixels[3] == 0;
        bool plain = true;
        for (size_t i = 4; i < pixels.size() && plain; i += 4) {
          plain = clear ? pixels[i + 3] == 0 : !std::memcmp(&pixels[i], &pixels[0], 4);
        }
        if (!plain) {
          s.listed.push_back(tile);
        }
      }
    }
    for (int tile : s.listed) {
      if (const uint64_t name = tileName(t, tile); !g_thumbnails.count(name)) {
        keepThumbnail(name, uint32_t(w), uint32_t(h), pictureOf(tile), w, h);
      }
    }
  }
}

// ---------------------------------------------------------------- the frame

remixapi_MaterialHandle materialFor(const Record& r, uint64_t texture) {
  float key[10]; for (int i = 0; i < 4; ++i) key[i] = std::round(r.tint[i] * 255) / 255;
  for (int i = 0; i < 6; ++i) key[4 + i] = std::round(r.uv[i] * 65536) / 65536;
  // Remix knows a scale, a turn and an offset. A flipped texture has a negative scale.
  const float turn = std::atan2(key[7], key[4]), scaleU = std::hypot(key[4], key[7]), scaleV = key[8] * std::cos(turn) - key[5] * std::sin(turn);
  const uint8_t sampling[3] = { r.sampling.nearest, r.sampling.clampU, r.sampling.clampV };
  uint64_t hash = hashBytes(key, sizeof(key), hashBytes(sampling, sizeof(sampling), hashValue(texture, 0x6d61746cull))); auto& slot = g_materials[hash]; slot.second = g_frame;
  if (slot.first) return slot.first;
  wchar_t path[24]; std::swprintf(path, 24, L"0x%016llX", static_cast<unsigned long long>(texture));
  remixapi_MaterialInfoTextureTransformEXT uv{}; uv.sType = REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_TEXTURE_TRANSFORM_EXT; uv.textureScale_hasvalue = 1; uv.textureScale_value = { scaleU, scaleV }; uv.textureOffset = { key[6], key[9] }; uv.textureRotation = turn * 57.2957795f;
  remixapi_MaterialInfoOpaqueAlbedoTintEXT tint{}; tint.sType = REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_OPAQUE_ALBEDO_TINT_EXT; tint.pNext = &uv; tint.albedoTint = { key[0], key[1], key[2] };
  remixapi_MaterialInfoOpaqueEXT o{}; o.sType = REMIXAPI_STRUCT_TYPE_MATERIAL_INFO_OPAQUE_EXT; o.pNext = &tint; o.opacityConstant = key[3]; o.roughnessConstant = 0.7f; o.alphaTestType = 7; o.useDrawCallAlphaState = 1;
  auto linear = [](float c) { return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f); }; o.albedoConstant = { linear(key[0]), linear(key[1]), linear(key[2]) };
  remixapi_MaterialInfo m{}; m.sType = REMIXAPI_STRUCT_TYPE_MATERIAL_INFO; m.pNext = &o; m.hash = hash; m.albedoTexture = texture ? path : nullptr; m.filterMode = !r.sampling.nearest; m.wrapModeU = !r.sampling.clampU; m.wrapModeV = !r.sampling.clampV;
  // Additive draws glow. Their texture is the light, so the runtime reads it as the emission.
  g_remix.CreateMaterial(&m, &slot.first);
  return slot.first;
}

remixapi_MaterialHandle tileMaterial(const Record& r, const TextureObj& t, int tile) { Record own = r; if (tile >= 0) own.sampling.clampU = own.sampling.clampV = true; return materialFor(own, tileName(t, tile)); }

uint32_t vkBlendFactor(GLenum f) {
  switch (f) { case GL_ZERO: return 0; case GL_ONE: return 1; case GL_SRC_COLOR: return 2; case GL_ONE_MINUS_SRC_COLOR: return 3; case GL_DST_COLOR: return 4; case GL_ONE_MINUS_DST_COLOR: return 5; case GL_SRC_ALPHA: return 6; case GL_ONE_MINUS_SRC_ALPHA: return 7; case GL_DST_ALPHA: return 8; case GL_ONE_MINUS_DST_ALPHA: return 9; default: return 1; }
}

// clip * inverse = the transform left once the camera is taken out. False when the draw used another projection.
bool withoutCamera(const float* clip, const double* inverse, float* out) {
  double m[16], size = 0;
  for (int i = 0; i < 4; ++i) for (int j = 0; j < 4; ++j) { m[i * 4 + j] = 0; for (int k = 0; k < 4; ++k) m[i * 4 + j] += double(clip[i * 4 + k]) * inverse[k * 4 + j]; }
  if (!(std::fabs(m[15]) > 1e-12)) return false;
  for (int i = 0; i < 3; ++i) for (int j = 0; j < 3; ++j) size = std::max(size, std::fabs(m[i * 4 + j] / m[15]));
  for (int i = 0; i < 16; ++i) out[i] = float(m[i] / m[15]);
  return std::fabs(out[3]) + std::fabs(out[7]) + std::fabs(out[11]) <= 1e-3 * std::max(size, 1e-6);
}

float g_lastProj[16]; bool g_haveLastProj = false; uint64_t g_anchor = 0;

// The camera that most triangles were drawn with. Shadow and reflection passes lose the vote.
bool pickCamera(float* view, float* proj, float* viewProj, bool& cut) {
  struct Vote { float m[16]; const Record* record; uint64_t triangles; }; std::vector<Vote> votes;
  auto vote = [&](const float* m, const Record& r) { auto it = std::find_if(votes.begin(), votes.end(), [&](const Vote& v) { return nearlyEqual(v.m, m); }); if (it != votes.end()) { it->triangles += r.triangles; return; } votes.push_back({ {}, &r, uint64_t(r.triangles) + 1 }); std::memcpy(votes.back().m, m, 64); };
  auto winner = [&] { return std::max_element(votes.begin(), votes.end(), [](const Vote& a, const Vote& b) { return a.triangles < b.triangles; }); };
  cut = false;
  for (const Record& r : g_records) if (r.hasViewProj) vote(r.viewProj, r);
  if (!votes.empty()) {
    const Record& best = *winner()->record; std::memcpy(viewProj, best.viewProj, 64);
    if (best.hasViewAndProj && isAffine(best.view) && isProjection(best.proj)) { std::memcpy(view, best.view, 64); std::memcpy(proj, best.proj, 64); return true; }
    return decompose(viewProj, view, proj);
  }
  // The game only tells where each object is relative to the camera. First the projection, then a world frame.
  for (const Record& r : g_records) {
    if (r.hasModelView) { if (isProjection(r.proj)) vote(r.proj, r); continue; }
    float mv[16], p[16]; if (decompose(r.clip, mv, p) && isRigid(mv)) vote(p, r);
  }
  if (!votes.empty()) { std::memcpy(g_lastProj, winner()->m, 64); g_haveLastProj = true; }
  double inverse[16]; if (!g_haveLastProj || !invert(g_lastProj, inverse)) return false;
  std::memcpy(proj, g_lastProj, 64);
  // The largest unstretched object, most likely the level, stands still: its frame is the world, so the sun and sky do not turn with the camera.
  float best = 0, now = 0; uint64_t bestKey = 0; float bestView[16], anchorView[16]; bool found = false;
  for (const Record& r : g_records) {
    auto it = g_meshes.find(r.mesh); float mv[16], k; if (r.capture >= 0 || r.sky || it == g_meshes.end() || !withoutCamera(r.clip, inverse, mv) || !isRigid(mv, &k)) continue;
    for (int i = 0; i < 3; ++i) for (int j = 0; j < 3; ++j) mv[i * 4 + j] /= k;
    const float size = it->second.radius * k;
    if (size > best) { best = size; bestKey = r.mesh; std::memcpy(bestView, mv, 64); }
    if (r.mesh == g_anchor && !found) { found = true; now = size; std::memcpy(anchorView, mv, 64); }
  }
  if (found && now * 4 >= best) std::memcpy(view, anchorView, 64);
  else if (bestKey) { std::memcpy(view, bestView, 64); cut = g_anchor != 0; g_anchor = bestKey; }
  else { std::memset(view, 0, 64); view[0] = view[5] = view[10] = view[15] = 1; }
  mul(view, proj, viewProj);
  return true;
}

// Puts an object that was drawn with another projection where it belongs in front of the scene's camera.
// The game draws these over everything, so they also move towards the camera by the factor closer. On the screen that changes nothing.
// Clip space already says where each point shows on the screen and, in w, how far it is, so the draw's own camera does not matter.
bool handTransform(const Record& r, const float* viewProj, const float* view, const float* proj, float closer, float* world) {
  if (r.hasViewProj && nearlyEqual(viewProj, r.viewProj)) return false;
  double back[16];
  if (!invert(view, back) || proj[0] == 0 || proj[5] == 0 || proj[11] == 0 || r.clip[3] * r.clip[3] + r.clip[7] * r.clip[7] + r.clip[11] * r.clip[11] < 1e-24f) return false;
  for (int i = 0; i < 4; ++i) {
    const float* c = r.clip + i * 4; const double z = closer * c[3] / proj[11], eye[4] = { (closer * c[0] - proj[8] * z) / proj[0], (closer * c[1] - proj[9] * z) / proj[5], z, i == 3 ? 1.0 : 0.0 };
    for (int j = 0; j < 4; ++j) { double sum = 0; for (int k = 0; k < 4; ++k) sum += eye[k] * back[k * 4 + j]; world[i * 4 + j] = float(sum); }
  }
  return true;
}

// With mobile.otherCameras: the place of an object that was drawn into the same picture with another view, but through the same lens.
bool besideCamera(const Record& r, const float* view, const float* proj, float* world) {
  if (!r.hasViewAndProj || !r.hasWorld || r.fbo != g_target.fbo) return false;
  for (int i : { 0, 5, 8, 9, 11 }) if (std::fabs(r.proj[i] - proj[i]) > 1e-3f * std::max(std::fabs(proj[i]), 0.1f)) return false;
  double back[16]; if (!invert(view, back)) return false;
  float before[16]; mul(r.world, r.view, before);
  for (int i = 0; i < 4; ++i) for (int j = 0; j < 4; ++j) { double sum = 0; for (int k = 0; k < 4; ++k) sum += double(before[i * 4 + k]) * back[k * 4 + j]; world[i * 4 + j] = float(sum); }
  return true;
}

// Keeps the game's own picture of the frame that has just been handed over, until that is traced.
void keepDetail(Context& c) {
  const bool can = !g_mirror.on && c.version >= 3 && !c.noDetail && !g_config.skipRaster;
  rpm::keepsGamePicture(can);
  const uint64_t frame = can ? rpm::frameWithoutDetail() : 0;
  if (!frame) return;
  StateGuard guard(c); const int slot = int(frame & 1);
  if (!c.detailTexture[slot]) GLR(glGenTextures)(1, &c.detailTexture[slot]);
  next_glBindFramebuffer(GL_READ_FRAMEBUFFER, g_target.fbo); next_glBindTexture(GL_TEXTURE_2D, c.detailTexture[slot]);
  if (c.detailW[slot] == g_surfaceW && c.detailH[slot] == g_surfaceH) next_glCopyTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, g_target.area[0], g_target.area[1], g_surfaceW, g_surfaceH);
  else {
    while (GLR(glGetError)() != GL_NO_ERROR) {}
    next_glCopyTexImage2D(GL_TEXTURE_2D, 0, GL_RGB, g_target.area[0], g_target.area[1], g_surfaceW, g_surfaceH, 0);
    if (GLR(glGetError)() != GL_NO_ERROR) { c.noDetail = true; logf("the game's picture cannot be copied, so a low resolution looks coarse"); return; }   // such as one with several samples
    for (auto [k, v] : { std::pair{ GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR }, { GL_TEXTURE_MAG_FILTER, GL_LINEAR }, { GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE }, { GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE } }) next_glTexParameteri(GL_TEXTURE_2D, GLenum(k), v);
    c.detailW[slot] = g_surfaceW; c.detailH[slot] = g_surfaceH;
  }
  GLR(glGenerateMipmap)(GL_TEXTURE_2D); c.detailFrame[slot] = frame;
}

// Puts the newest traced picture over the scene. Returns whether there is one.
bool showPicture(Context& c) {
  ScopedCpuProfileZoneN("Show the picture");
  remixapi_MobileFrame f{}; f.structSize = sizeof(f);
  if (remixapi_mobile_GetFrame(&f) != REMIXAPI_ERROR_CODE_SUCCESS || !f.pixels) return false;
  if (g_mirror.on) return true;                                         // the Vulkan side shows it
  StateGuard guard(c);
  if (!c.overlayProgram) { c.overlayProgram = buildProgram(kOverlayFs); GLR(glGenTextures)(1, &c.overlayTexture); }
  next_glBindTexture(GL_TEXTURE_2D, c.overlayTexture);
  if (c.overlayW != int(f.width) || c.overlayH != int(f.height)) {
    next_glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, GLsizei(f.width), GLsizei(f.height), 0, GL_RGBA, GL_UNSIGNED_BYTE, f.pixels); c.overlayW = int(f.width); c.overlayH = int(f.height);
    for (auto [k, v] : { std::pair{ GL_TEXTURE_MIN_FILTER, GL_LINEAR }, { GL_TEXTURE_MAG_FILTER, GL_LINEAR }, { GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE }, { GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE } }) GLR(glTexParameteri)(GL_TEXTURE_2D, GLenum(k), v);
  } else next_glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, GLsizei(f.width), GLsizei(f.height), GL_RGBA, GL_UNSIGNED_BYTE, f.pixels);
  next_glBindFramebuffer(GL_FRAMEBUFFER, g_target.fbo); next_glViewport(g_target.area[0], g_target.area[1], g_surfaceW, g_surfaceH);
  const int slot = int(f.frameIndex & 1);
  const bool fromGame = c.detailTexture[slot] && c.detailFrame[slot] == f.frameIndex && c.detailW[slot] > int(f.width);
  if (rpm::upscalerOfPicture() == 1 && int(f.width) < g_surfaceW && !c.noGsr && !fromGame) {
    if (!c.gsrProgram) {
      c.gsrProgram = buildProgram(kGsrFs, kGsrVs);
      GLint linked = 0;
      GLR(glGetProgramiv)(c.gsrProgram, GL_LINK_STATUS, &linked);
      c.noGsr = !linked;                                              // OpenGL ES 3.0
      next_glUniform1i(GLR(glGetUniformLocation)(c.gsrProgram, "ps0"), 0);
      c.gsrSize = GLR(glGetUniformLocation)(c.gsrProgram, "ViewportInfo[0]");
    }
    if (!c.noGsr) {
      next_glUseProgram(c.gsrProgram);
      GLR(glUniform4f)(c.gsrSize, 1 / float(f.width), 1 / float(f.height), float(f.width), float(f.height));
      guard.quad();
      return true;
    }
  }
  if (!fromGame) { next_glUseProgram(c.overlayProgram); guard.quad(); return true; }
  if (!c.detailProgram) { c.detailProgram = buildProgram(kDetailFs, kDetailVs); next_glUniform1i(GLR(glGetUniformLocation)(c.detailProgram, "game"), 1); c.detailSize = GLR(glGetUniformLocation)(c.detailProgram, "size"); c.detailLevel = GLR(glGetUniformLocation)(c.detailProgram, "level"); }
  next_glUseProgram(c.detailProgram); GLR(glUniform2f)(c.detailSize, float(f.width), float(f.height)); GLR(glUniform1f)(c.detailLevel, std::max(std::log2(float(c.detailW[slot]) / float(f.width)) - 1.0f, 0.0f));
  GLint texture = 0, sampler = 0; next_glActiveTexture(GL_TEXTURE1); GLR(glGetIntegerv)(GL_TEXTURE_BINDING_2D, &texture); GLR(glGetIntegerv)(GL_SAMPLER_BINDING, &sampler); GLR(glBindSampler)(1, 0);
  next_glBindTexture(GL_TEXTURE_2D, c.detailTexture[slot]); guard.quad();
  next_glBindTexture(GL_TEXTURE_2D, GLuint(texture)); GLR(glBindSampler)(1, GLuint(sampler)); next_glActiveTexture(GL_TEXTURE0);
  return true;
}

// The GPU gave up on a frame. Its driver gives nothing back after that, so ray tracing starts again from nothing and asks less of the GPU.
void restartAfterFailure() {
  constexpr int kTries = 4;
  remixapi_MobileStats s{}; s.structSize = sizeof(s); remixapi_mobile_GetStats(&s); remixapi_MobileCaps caps{}; caps.structSize = sizeof(caps); remixapi_mobile_GetCaps(&caps); char at[480];
  std::snprintf(at, sizeof(at), " at %u x %u with %u objects, %.0f MB, %.0f ms, %s, %s", s.tracedWidth, s.tracedHeight, s.instances, double(s.deviceMemoryBytes) / 1048576, double(s.gpuMilliseconds), caps.deviceName, s.rayTracingHardware ? "with its own ray tracing" : "with a compute shader");
  const bool stuck = rpm::gpuStuck();
  const std::string trouble = rpm::gpuTrouble();
  rpm::recorder::gaveUp(stuck, trouble);
  g_gpuFailure = rpm::presentError() + at + (trouble.empty() ? "" : "; " + trouble); ++g_gpuFailures; g_failuresInARow = g_frame - g_failedAt > 1800 ? 1 : g_failuresInARow + 1; g_failedAt = g_frame; logf("the GPU gave up, %d of %d: %s", g_failuresInARow, kTries, g_gpuFailure.c_str());
  g_remix.Shutdown(); g_meshes.clear(); g_remixTextures.clear(); g_materials.clear(); g_wanted.clear(); g_havePicture = false; g_preparing = true; g_cutNext = true;
  if (!stuck && g_failuresInARow < kTries) {
    rpm::askLessOfGpu();
    remixapi_StartupInfo start{}; start.sType = REMIXAPI_STRUCT_TYPE_STARTUP_INFO;
    if (g_remix.Startup(&start) == REMIXAPI_ERROR_CODE_SUCCESS) return;
  }
  g_problem = (stuck ? "The GPU stopped answering while it traced a frame" : "The GPU gave up on ray tracing " + std::to_string(g_gpuFailures) + (g_gpuFailures == 1 ? " time" : " times")) + ", so it is off until the game starts again. Copy the report in the Remix Plus app and send it, it says why.";
  logf("ray tracing is off"); g_state = kOff; g_preparing = false;
}

// With mobile.projectedVertices. Some emulators move the vertices themselves, so that a shader gets them as they lie on the screen, with
// their distance. Whether a kind of draw has distances is known after the first time, from the positions that the GPU returns.
std::unordered_map<uint64_t, bool> g_hasDepth;
uint64_t lookOf(const Context& c, const Program& p, const Record& r) { auto t = allTextures().find(r.texture); const uint64_t what[4] = { p.mark, t == allTextures().end() ? 0 : t->second.layers[0].hash, uint64_t(c.depthTest) << 1 | uint64_t(c.depthMask), uint64_t(c.blend) << 32 | c.src << 16 | c.dst }; return hashBytes(what, sizeof(what), 0x6c6f6f6bull); }
bool seemsProjected(const Context& c, const Program& p, const Record& r) { const auto it = g_hasDepth.find(lookOf(c, p, r)); return it == g_hasDepth.end() || it->second; }

// Turns what the GPU returned for projected vertices into places in the world. Draws without distances belong to the display.
rpm::CameraMotion g_motion;
void placeProjected() {
  ScopedCpuProfileZoneN("Place projected vertices");
  GLint bound = 0; GLR(glGetIntegerv)(GL_COPY_READ_BUFFER_BINDING, &bound); std::vector<std::vector<float>> places; std::vector<rpm::CameraMotion::Draw> draws; std::vector<Record*> with; std::unordered_map<uint64_t, uint32_t> often; bool any = false;
  for (Record& r : g_records) {
    if (r.capture < 0 || !g_captures[size_t(r.capture)].projected) continue;
    Capture& cap = g_captures[size_t(r.capture)]; any = true; next_glBindBuffer(GL_COPY_READ_BUFFER, cap.buffer);
    const auto* p = static_cast<const float*>(next_glMapBufferRange(GL_COPY_READ_BUFFER, 0, GLsizeiptr(cap.count) * 16, GL_MAP_READ_BIT)); if (!p) { r.capture = -1; continue; }
    float nearest = 1e30f, farthest = -1e30f; std::vector<float> at(size_t(cap.count) * 3);
    for (uint32_t i = 0; i < cap.count; ++i) { const float* q = p + i * 4; nearest = std::min(nearest, q[3]); farthest = std::max(farthest, q[3]); at[i * 3] = q[0] / r.proj[0]; at[i * 3 + 1] = q[1] / r.proj[5]; at[i * 3 + 2] = -q[3]; }
    next_glUnmapBuffer(GL_COPY_READ_BUFFER);
    if (g_hasDepth.size() > 20000) g_hasDepth.clear();
    // One polygon that faces the camera has one distance too. Only a distance of 1 says that there is none.
    if (!(farthest - nearest > 1e-4f * std::fabs(farthest)) && std::fabs(farthest - 1) < 1e-4f) { g_hasDepth.emplace(cap.look, false); r.capture = -1; r.mesh = 0; continue; }
    g_hasDepth[cap.look] = true;
    uint64_t name = hashBytes(cap.indices.data(), cap.indices.size() * 4, cap.look); for (const auto& v : cap.vertices) name = hashBytes(v.texcoord, 8, name); name = hashValue(often[name]++, name);
    places.push_back(std::move(at)); with.push_back(&r); draws.push_back({ name, places.back().data(), cap.count, cap.indices.data(), cap.indices.size() });
  }
  next_glBindBuffer(GL_COPY_READ_BUFFER, GLuint(bound));
  if (!any) return;
  char zUp[8] = {}; uint32_t size = sizeof(zUp); bool cut = false; if (remixapi_GetConfigValue("rtx.zUp", zUp, &size) != REMIXAPI_ERROR_CODE_SUCCESS) zUp[0] = 0;
  const rpm::Pose camera = g_motion.follow(draws, zUp[0] == 'T', cut); if (cut) g_cutNext = true;
  float view[16] = {}; view[15] = 1; for (int i = 0; i < 3; ++i) { for (int j = 0; j < 3; ++j) { view[i * 4 + j] = float(camera.turn[i * 3 + j]); view[12 + i] -= float(camera.turn[j * 3 + i] * camera.shift[j]); } }
  for (size_t d = 0; d < with.size(); ++d) {
    Record& r = *with[d]; Capture& cap = g_captures[size_t(r.capture)]; std::memcpy(r.view, view, 64); mul(r.view, r.proj, r.viewProj); std::memcpy(r.clip, r.viewProj, 64); cap.placed = true;
    for (uint32_t i = 0; i < cap.count; ++i) for (int k = 0; k < 3; ++k) cap.vertices[i].position[k] = float(camera.turn[k * 3] * double(places[d][i * 3]) + camera.turn[k * 3 + 1] * double(places[d][i * 3 + 1]) + camera.turn[k * 3 + 2] * double(places[d][i * 3 + 2]) + camera.shift[k]);
  }
  g_records.erase(std::remove_if(g_records.begin(), g_records.end(), [](const Record& r) { return r.capture < 0 && !r.mesh; }), g_records.end());
}

// Some games draw their sky as a small dome around the camera, and clear the depth before the world. It would lie in front of everything.
void markFirstDrawsAsSky() {
  const auto world = g_records.begin() + long(std::min(g_beforeClear, g_records.size())); uint64_t before = 0, after = 0;
  for (auto r = g_records.begin(); r != world; ++r) before += r->triangles;
  for (auto r = world; r != g_records.end(); ++r) after += r->triangles;
  if (before * 10 < after) for (auto r = g_records.begin(); r != world; ++r) r->sky = r->capture < 0;
}

void submitScene(Context& c) {
  ScopedCpuProfileZoneN("Hand over the scene");
  float view[16], proj[16], viewProj[16]; double inverse[16]; bool cut;
  g_tracedNow = 0; g_keptNow = false;
  if (g_config.skyFirst) markFirstDrawsAsSky();
  if (g_config.projectedVertices) placeProjected();
  { std::vector<std::array<float, 10>> lights; for (auto& [name, a] : g_lights) lights.push_back(a); rpm::setGameLights(lights); g_lights.clear(); }
  // The game runs on this thread, and Android closes one that does not react to a touch for five seconds.
  // So a frame that the GPU is slow with, such as the first one, is left to finish, and the last picture stays.
  // It waits only once for the same frame, so that the game keeps its speed when the GPU is much slower than usual.
  static bool waited = false;
  const bool ready = rpm::canPresentWithin(!g_havePicture ? 15 : waited ? 1 : 250);
  waited = !ready;
  if (!ready) { g_preparing = !g_havePicture; if (g_havePicture) showPicture(c); g_keptNow = g_havePicture; return; }
  auto became = [](const Record& r, Outcome o) { if (auto p = programs().find(r.program); p != programs().end()) p->second.outcomes[o] += r.triangles; };
  if (!pickCamera(view, proj, viewProj, cut) || !invert(viewProj, inverse)) { for (const Record& r : g_records) became(r, kNoCamera); g_stats.unresolved += uint32_t(g_records.size()); return; }
  remixapi_CameraInfo cam{}; cam.sType = REMIXAPI_STRUCT_TYPE_CAMERA_INFO; cam.type = REMIXAPI_CAMERA_TYPE_WORLD; std::memcpy(cam.view, view, 64); std::memcpy(cam.projection, proj, 64);
  remixapi_CameraInfoFrameEventsEXT events{}; events.sType = REMIXAPI_STRUCT_TYPE_CAMERA_INFO_FRAME_EVENTS_EXT; events.flags = REMIXAPI_CAMERA_FRAME_EVENT_HISTORY_INVALID; if (cut || g_cutNext) cam.pNext = &events; g_cutNext = false;
  if (g_remix.SetupCamera(&cam) != REMIXAPI_ERROR_CODE_SUCCESS) return;

  std::unordered_set<uint64_t> seen; std::vector<remixapi_MeshHandle> temporary; GLint copyRead = 0;
  if (!g_captures.empty()) GLR(glGetIntegerv)(GL_COPY_READ_BUFFER_BINDING, &copyRead);
  // The scene has nothing in front of its near plane, so held items go to twice that distance. They share one factor to stay together.
  const float nearPlane = std::fabs(proj[14] / (proj[10] + proj[11])); float deepest = 0;
  for (const Record& r : g_records) if (r.front && !(r.hasViewProj && nearlyEqual(viewProj, r.viewProj))) deepest = std::max(deepest, std::fabs(r.clip[15]));
  const float closer = std::isfinite(nearPlane) && nearPlane > 0 && deepest > 2 * nearPlane ? 2 * nearPlane / deepest : 1.0f;
  // Some games clear the depth after the sky, and all of the world comes after that. So hands are hands only when they are the smaller part of the scene.
  uint64_t inFront = 0, behind = 0;
  for (const Record& r : g_records) if (!r.sky) (r.front ? inFront : behind) += r.triangles;
  const bool hasHands = inFront < behind;
  for (Record& r : g_records) {
    float world[16]; remixapi_MeshHandle mesh = nullptr; const bool sameCamera = r.hasViewProj && nearlyEqual(viewProj, r.viewProj);
    const bool hand = r.front && r.capture < 0 && handTransform(r, viewProj, view, proj, closer, world); // drawn over the scene, often with a field of view of its own
    // Some games put a part of the object into the view, or use another depth range. What counts is where the object lies before the lens.
    const bool moved = !hand && !sameCamera && g_config.otherCameras && r.capture < 0 && besideCamera(r, view, proj, world);
    if (!hand && !moved && r.hasViewProj && !sameCamera) { ++g_stats.otherCamera; became(r, kOtherCamera); continue; }
    if (r.capture >= 0) {
      Capture& cap = g_captures[size_t(r.capture)]; if (!cap.placed) {
      next_glBindBuffer(GL_COPY_READ_BUFFER, cap.buffer);
      auto* p = static_cast<const float*>(next_glMapBufferRange(GL_COPY_READ_BUFFER, 0, GLsizeiptr(cap.count) * 16, GL_MAP_READ_BIT)); if (!p) continue;
      for (uint32_t i = 0; i < cap.count; ++i) { // clip space back to the world
        double q[4]; for (int k = 0; k < 4; ++k) q[k] = p[i * 4] * inverse[k] + p[i * 4 + 1] * inverse[4 + k] + p[i * 4 + 2] * inverse[8 + k] + p[i * 4 + 3] * inverse[12 + k];
        auto& v = cap.vertices[i]; for (int k = 0; k < 3; ++k) v.position[k] = std::fabs(q[3]) > 1e-12 ? float(q[k] / q[3]) : 0; v.normal[0] = v.normal[1] = v.normal[2] = 0;
      }
      next_glUnmapBuffer(GL_COPY_READ_BUFFER);
      }
      std::vector<float> sums(cap.vertices.size() * 3, 0.0f); // the posed normals never leave the shader, so make smooth ones
      for (size_t i = 0; i < cap.indices.size(); i += 3) { const float *a = cap.vertices[cap.indices[i]].position, *b = cap.vertices[cap.indices[i + 1]].position, *d = cap.vertices[cap.indices[i + 2]].position; float e[3], f[3]; for (int k = 0; k < 3; ++k) { e[k] = b[k] - a[k]; f[k] = d[k] - a[k]; } float n[3] = { e[1] * f[2] - e[2] * f[1], e[2] * f[0] - e[0] * f[2], e[0] * f[1] - e[1] * f[0] }; for (int j = 0; j < 3; ++j) for (int k = 0; k < 3; ++k) sums[cap.indices[i + size_t(j)] * 3 + size_t(k)] += n[k]; }
      for (size_t i = 0; i < cap.vertices.size(); ++i) std::memcpy(cap.vertices[i].normal, &sums[i * 3], 12);
      mesh = createMesh(hashValue(g_frame, hashValue(r.capture, 0x736b696eull)), cap.vertices, cap.indices); if (mesh) { temporary.push_back(mesh); rpm::markPosedMesh(mesh); }
      static const float I[16] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 }; std::memcpy(world, I, 64);
    } else {
      auto it = g_meshes.find(r.mesh); if (it == g_meshes.end()) continue; mesh = it->second.handle;
      if (hand || moved) {}
      else if (sameCamera && r.hasWorld) std::memcpy(world, r.world, 64);
      else if (!withoutCamera(r.clip, inverse, world)) { ++g_stats.otherCamera; became(r, kOtherCamera); continue; }
    }
    if (!mesh) continue;
    if (r.capture < 0) { float q[12]; for (int i = 0; i < 12; ++i) q[i] = std::round(world[i / 3 * 4 + i % 3] * 1024); if (!seen.insert(hashBytes(q, sizeof(q), r.mesh)).second) continue; } // depth prepass or second pass
    uint64_t texture = 0; const SceneMesh* tiled = nullptr;
    if (r.texture) {
      auto t = allTextures().find(r.texture); const bool sheet = t != allTextures().end() && t->second.sheet && t->second.layers[0].hash + t->second.renderedFrame;
      if (auto m = g_meshes.find(r.mesh); sheet && m != g_meshes.end() && !m->second.tiles.empty()) { tiled = &m->second; for (int tile : m->second.tiles) { texture = tileFor(r.texture, t->second, tile); tileMaterial(r, t->second, tile); } }
      else texture = sheet ? tileFor(r.texture, t->second, -1) : textureFor(r.texture, r.layer);
    }
    (texture ? g_texturedTriangles : g_untexturedTriangles) += r.triangles;
    if (r.sky && !texture) continue;                                  // cube-mapped sky: the runtime's own sky stands in
    if (!texture) { uint32_t color = 0xff000000u; for (int k = 0; k < 3; ++k) color |= uint32_t(std::lround(std::clamp(r.tint[k], 0.0f, 1.0f) * 255)) << (8 * k); g_untextured[r.mark] = { g_frame, color }; }
    remixapi_InstanceInfoMaterialOverrideEXT material{}; material.sType = REMIXAPI_STRUCT_TYPE_INSTANCE_INFO_MATERIAL_OVERRIDE_EXT; if (!tiled) material.material = materialFor(r, texture ? texture : r.mark);
    remixapi_InstanceInfoBlendEXT blend{}; blend.sType = REMIXAPI_STRUCT_TYPE_INSTANCE_INFO_BLEND_EXT; blend.pNext = tiled ? nullptr : &material; blend.alphaTestEnabled = r.cutout && !r.blend; blend.alphaTestReferenceValue = uint32_t(std::clamp(std::lround(r.alphaRef * 255), 1l, 255l)); blend.alphaTestCompareOp = 6;
    blend.alphaBlendEnabled = r.blend; blend.srcColorBlendFactor = vkBlendFactor(r.src); blend.dstColorBlendFactor = vkBlendFactor(r.dst);
    remixapi_InstanceInfo inst{}; inst.sType = REMIXAPI_STRUCT_TYPE_INSTANCE_INFO; inst.pNext = &blend; inst.mesh = mesh; inst.doubleSided = r.doubleSided; inst.categoryFlags = r.sky ? REMIXAPI_INSTANCE_CATEGORY_BIT_SKY : hand && hasHands ? REMIXAPI_INSTANCE_CATEGORY_BIT_VIEW_MODEL : 0;
    if (r.worldUi || (tiled && tiled->tiles.size() == 1 && g_config.uiTextures.count(texture))) inst.categoryFlags |= REMIXAPI_INSTANCE_CATEGORY_BIT_WORLD_UI;
    for (int row = 0; row < 3; ++row) for (int col = 0; col < 4; ++col) inst.transform.matrix[row][col] = world[col * 4 + row];
    if (g_remix.DrawInstance(&inst) == REMIXAPI_ERROR_CODE_SUCCESS) { ++g_stats.recorded; ++g_tracedNow; became(r, kTraced); }
  }
  if (!g_captures.empty()) next_glBindBuffer(GL_COPY_READ_BUFFER, GLuint(copyRead));

  {
    StateGuard guard(c); if (g_config.blockTextures) { sendSheets(c, guard); listSheets(guard); }
    size_t budget = size_t(g_config.texturesPerFrame) * 256 * 256, read = 0; int sent = 0; // small ones are cheap, so many of them fit in a frame
    for (auto it = g_wanted.begin(); it != g_wanted.end() && read < budget && sent < g_config.texturesPerFrame * 8; it = g_wanted.erase(it)) {
      auto t = allTextures().find(GLuint(*it)); const uint32_t layer = uint32_t(*it >> 32); if (t == allTextures().end() || layer >= t->second.layers.size()) continue;
      const auto& l = t->second.layers[layer]; if (l.hash && !l.failed && (!g_remixTextures.count(l.hash) || (t->second.renderedFrame && l.drawn != t->second.renderedFrame / 30 + 1))) { read += sendTexture(c, guard, t->second, t->first, layer); ++sent; }
    }
  }
  remixapi_mobile_SetOutputSize(uint32_t(g_surfaceW), uint32_t(g_surfaceH));
  auto e = g_remix.Present(nullptr);
  for (auto m : temporary) g_remix.DestroyMesh(m);
  if (e != REMIXAPI_ERROR_CODE_SUCCESS) { restartAfterFailure(); return; }

  keepDetail(c); g_havePicture = showPicture(c); if (g_havePicture) g_preparing = false;
}

void surfaceSize(EGLint& w, EGLint& h);
void inject() {
  g_injected = true;
  if (g_state != kRunning || g_records.empty()) return;
  surfaceSize(g_surfaceW, g_surfaceH);
  if (g_config.pictureInScene) { g_surfaceW = g_target.area[2]; g_surfaceH = g_target.area[3]; }
  if (g_surfaceW > 0 && g_surfaceH > 0) submitScene(ctx());
}

void surfaceSize(EGLint& w, EGLint& h) { if (g_mirror.on) { w = g_mirror.width; h = g_mirror.height; return; } EGLDisplay d = GLR(eglGetCurrentDisplay)(); EGLSurface s = GLR(eglGetCurrentSurface)(EGL_DRAW); w = h = 0; if (s == EGL_NO_SURFACE) return; GLR(eglQuerySurface)(d, s, EGL_WIDTH, &w); GLR(eglQuerySurface)(d, s, EGL_HEIGHT, &h); }
void leaveScene() { g_scene.reset(); g_sceneArea = g_largest = 0; g_records.clear(); g_captures.clear(); g_wanted.clear(); g_wantedTiles.clear(); g_injected = false; }

// ---------------------------------------------------------------- the menu

struct MenuHost final : rpm_menu::Host {
  std::map<std::string, std::string> before; // values at the last save, for the settings that changed since
  bool get(const char* key, std::string& v) override {
    const std::string k = key;
    if (bool* b = boolSetting(k)) { v = *b ? "True" : "False"; return true; }
    if (auto* i = intSetting(k)) { v = std::to_string(*i->value); return true; }
    if (k == "mobile.menuButton") { v = g_config.menuButton; return true; }
    if (k == "mobile.blocks") { v = g_config.blocks; return true; }
    uint32_t size = 0; if (remixapi_GetConfigValue(key, nullptr, &size) != REMIXAPI_ERROR_CODE_SUCCESS) return false;
    v.resize(size); if (remixapi_GetConfigValue(key, &v[0], &size) != REMIXAPI_ERROR_CODE_SUCCESS) return false;
    v.resize(size - 1); return true;
  }
  void apply(const std::string& k, const std::string& v) {
    if (setOwn(k, v)) {
      if (k == "mobile.readClipDistances") for (auto& c : g_contexts) if (c.second.objects) for (auto& [id, p] : c.second.objects->programs) { p.opened = false; p.reader.reset(); p.facts = {}; p.factsKey = 0; p.readBefore.clear(); }
      return;
    }
    noteTags(k, v);
    remixapi_Interface& r = g_remix; if (r.SetConfigVariable) r.SetConfigVariable(k.c_str(), v.c_str());
    if (k == "rtx.enableRaytracing") { g_config.rayTracing = isOn(v); g_cutNext = true; }
    if (k == "rtx.antiCulling.object.enable") { g_config.keepObjects = isOn(v); }
    if (auto* set = ownSet(k)) {
      set->clear(); for (auto& h : split(v)) set->insert(std::strtoull(h.c_str(), nullptr, 16));
      if (set == &g_config.lightmapTextures) for (auto& c : g_contexts) if (c.second.objects) for (auto& [id, p] : c.second.objects->programs) if (!p.notColor.empty()) { p.notColor.clear(); p.sampler = p.firstSampler; p.arraySampler = p.firstArray; p.factsKey = 0; p.readBefore.clear(); }
    }
  }
  void set(const char* key, const std::string& v) override { std::string old; if (!std::strcmp(key, "mobile.lightningStrike") || !std::strcmp(key, "rtx.camera.enableFreeCamera") || !std::strncmp(key, "mobile.camera.", 14)) { apply(key, v); return; } if (!get(key, old) || old == v) return; if (!std::strcmp(key, "mobile.menuButton")) { apply(key, v); write({ { key, "" } }, g_config.path); return; } before.emplace(key, old); apply(key, v); std::string now; if (get(key, now) && before[key] == now) before.erase(key); }
  bool dirty() override { return !before.empty(); }
  void undo() override { auto old = std::move(before); before.clear(); for (auto& [k, v] : old) apply(k, v); }
  // Rewrites only the lines that changed, so the file keeps its comments and order.
  bool write(const std::map<std::string, std::string>& keys, const std::string& path) {
    std::vector<std::string> lines; if (FILE* f = path.empty() ? nullptr : std::fopen(path.c_str(), "r")) { char b[8192]; while (std::fgets(b, sizeof(b), f)) { std::string l = b; while (!l.empty() && (l.back() == '\n' || l.back() == '\r')) l.pop_back(); lines.push_back(l); } std::fclose(f); }
    for (auto& [k, unused] : keys) {
      std::string v; if (!get(k.c_str(), v)) continue;
      size_t live = lines.size(), sample = lines.size();
      for (size_t i = 0; i < lines.size(); ++i) { std::string l = trim(lines[i]); const bool off = !l.empty() && l[0] == '#'; if (off) l = trim(l.substr(1)); size_t eq = l.find('='); if (eq == std::string::npos || trim(l.substr(0, eq)) != k) continue; if (off) sample = i; else live = i; } // the last one counts when loading
      const std::string text = k + " = " + v;
      if (live < lines.size()) { size_t c = lines[live].find('#'); std::string note = c == std::string::npos ? "" : lines[live].substr(c); lines[live] = note.empty() ? text : text + std::string(text.size() + 1 < c ? c - text.size() : 1, ' ') + note; }
      else if (sample < lines.size()) lines.insert(lines.begin() + long(sample) + 1, text); else lines.push_back(text);
    }
    const std::string temp = path + ".new"; FILE* f = path.empty() ? nullptr : std::fopen(temp.c_str(), "w"); bool ok = f != nullptr;
    if (f) { for (auto& l : lines) ok &= std::fprintf(f, "%s\n", l.c_str()) >= 0; ok &= std::fclose(f) == 0; ok = ok && std::rename(temp.c_str(), path.c_str()) == 0; }
    if (!ok) logf("could not write %s", path.empty() ? "settings: no file is set" : path.c_str());
    return ok;
  }
  bool save(std::string& message) override {
    const bool ok = write(before, corePath());
    if (ok) {
      if (!core.empty()) {
        shared.insert(before.begin(), before.end());
      }
      before.clear();
    }
    message = !ok ? "Could not save" : core.empty() ? "Saved" : "Saved for this core";
    return ok;
  }

  // An emulator such as RetroArch loads a library for each console, its core.
  // Each core has a settings file of its own, whose values replace the shared ones while it runs.
  std::string core;
  std::map<std::string, std::string> shared;  // the values that the core's own replaced

  std::string corePath() const {
    return core.empty() || g_config.path.empty() ? g_config.path : g_config.path.substr(0, g_config.path.rfind('/') + 1) + "remix_mobile." + core + ".conf";
  }

  void switchCore(const std::string& name) {
    if (name == core) {
      return;
    }
    undo();
    for (const auto& [k, v] : shared) {
      apply(k, v);
    }
    shared.clear();
    core = name;
    if (core.empty()) {
      return;
    }
    // What every player of a core needs is in games/core.<name>.conf. The player's own values come after it.
    for (const GameSettings& g : kGameSettings) {
      if (g.game != "core." + core) {
        continue;
      }
      logf("settings made for the core %s", core.c_str());
      std::string line;
      for (const char* c = g.text; *c; ++c) {
        if (*c == '\n') {
          useLine(line);
          line.clear();
        } else {
          line += *c;
        }
      }
    }
    const std::string path = corePath();
    FILE* const f = path.empty() ? nullptr : std::fopen(path.c_str(), "r");
    logf("core %s: %s %s", core.c_str(), f ? "settings from" : "no settings of its own in", path.c_str());
    if (!f) {
      return;
    }
    char line[8192];
    while (std::fgets(line, sizeof(line), f)) {
      useLine(line);
    }
    std::fclose(f);
  }

  // Uses one line of a core's settings, and remembers the shared value that it replaces.
  void useLine(const std::string& line) {
    const std::string s = trim(line.substr(0, line.find('#')));
    const size_t eq = s.find('=');
    if (eq == std::string::npos) {
      return;
    }
    const std::string k = trim(s.substr(0, eq));
    std::string old;
    if (!get(k.c_str(), old)) {
      logf("setting ignored: %s", s.c_str());
      return;
    }
    shared.emplace(k, old);
    apply(k, trim(s.substr(eq + 1)));
  }
  static const char* setName(rpm_menu::Tag t) { static const char* const n[] = { "", "rtx.uiTextures", "rtx.skyBoxTextures", "rtx.ignoreTextures" }; return n[t]; }
  std::vector<uint64_t> hashes(rpm_menu::Tag t) { std::vector<uint64_t> out; std::string v; if (get(setName(t), v)) for (auto& h : split(v)) out.push_back(std::strtoull(h.c_str(), nullptr, 16)); return out; }
  // The block that a picture of a sheet belongs to, with the names of all its pictures. See mobile.blocks in docs/TextureTags.md.
  rpm_menu::Block shownBlock;
  uint64_t shownBlockOf = 0;
  std::string shownBlocks;
  const rpm_menu::Block& block(uint64_t hash) override {
    if (hash == shownBlockOf && shownBlocks == g_config.blocks) {
      return shownBlock;
    }
    shownBlockOf = hash;
    shownBlocks = g_config.blocks;
    shownBlock = { "", { hash } };
    for (const auto& [id, t] : allTextures()) {
      const int count = t.sheet ? t.sheet->across * t.sheet->across : 0;
      int tile = 0;
      while (tile < count && tileName(t, tile) != hash) {
        ++tile;
      }
      if (tile == count) {
        continue;
      }
      for (const std::string& entry : split(g_config.blocks)) {          // "Grass 16 32 0": its name, and the numbers of its pictures
        const size_t end = entry.find_first_of("0123456789");
        std::vector<int> tiles;
        std::istringstream numbers(end == std::string::npos ? "" : entry.substr(end));
        for (int n; numbers >> n;) {
          if (n >= 0 && n < count) {
            tiles.push_back(n);
          }
        }
        if (std::find(tiles.begin(), tiles.end(), tile) == tiles.end()) {
          continue;
        }
        shownBlock = { trim(entry.substr(0, end)), {} };
        for (int n : tiles) {
          shownBlock.pictures.push_back(tileName(t, n));
        }
        return shownBlock;
      }
    }
    return shownBlock;
  }
  // The list without some textures, or with them at its end.
  static std::string listed(const std::vector<std::string>& names, const std::vector<uint64_t>& which, bool on) {
    std::string v;
    auto add = [&](uint64_t h) {
      char b[24];
      std::snprintf(b, sizeof(b), "0x%016llX", static_cast<unsigned long long>(h));
      v += (v.empty() ? "" : ", ") + std::string(b);
    };
    for (const std::string& name : names) {
      if (const uint64_t h = std::strtoull(name.c_str(), nullptr, 16); std::find(which.begin(), which.end(), h) == which.end()) {
        add(h);
      }
    }
    for (uint64_t h : which) {
      if (on) {
        add(h);
      }
    }
    return v;
  }
  // Both act on the whole block.
  void tag(uint64_t hash, rpm_menu::Tag tag) override {
    for (auto t : { rpm_menu::kUi, rpm_menu::kSky, rpm_menu::kIgnore }) {
      if (std::string old; get(setName(t), old)) {
        set(setName(t), listed(split(old), block(hash).pictures, t == tag));
      }
    }
  }
  bool in(const char* set, uint64_t hash) override { std::string v; if (get(set, v)) for (auto& h : split(v)) if (std::strtoull(h.c_str(), nullptr, 16) == hash) return true; return false; }
  void put(const char* key, uint64_t hash, bool on) override {
    if (std::string old; get(key, old)) {
      set(key, listed(split(old), block(hash).pictures, on));
    }
  }
  bool tagged(uint64_t hash) { for (auto t : { rpm_menu::kUi, rpm_menu::kSky, rpm_menu::kIgnore }) for (uint64_t h : hashes(t)) if (h == hash) return true; return false; }
  std::vector<rpm_menu::TextureItem> textures() override {
    std::unordered_map<uint64_t, rpm_menu::Tag> tags; for (auto t : { rpm_menu::kUi, rpm_menu::kSky, rpm_menu::kIgnore }) for (uint64_t h : hashes(t)) tags[h] = t;
    std::vector<rpm_menu::TextureItem> out; std::unordered_set<uint64_t> seen;
    for (auto& [hash, t] : g_thumbnails) { // marked ones stay in the list, although nothing draws with them any more
      auto sent = g_remixTextures.find(hash);
      auto tag = tags.find(hash);
      // What was there for more than a moment stays in the list when the player looks away. Each frame of a video is a texture that was there for one frame.
      if (tag == tags.end() && (sent == g_remixTextures.end() || (sent->second.second + 120 < g_frame && sent->second.second < t.born + 60))) {
        continue;
      }
      seen.insert(hash); out.push_back({ hash, t.texture, t.width, t.height, tag == tags.end() ? rpm_menu::kWorld : tag->second, 0, false, true });
    }
    for (auto& [mark, u] : g_untextured) { auto tag = tags.find(mark); if (tag == tags.end() && u.frame + 120 < g_frame) continue; if (seen.insert(mark).second) out.push_back({ mark, 0, 0, 0, tag == tags.end() ? rpm_menu::kWorld : tag->second, u.color }); }
    // The rest of what the game draws with. A texture with new content all the time, such as a video, has no name that stays.
    g_listOpen = g_frame;
    for (auto& [id, t] : allTextures()) {
      for (int tile : t.sheet ? t.sheet->listed : std::vector<int>()) {
        const uint64_t name = tileName(t, tile);
        if (auto picture = g_thumbnails.find(name); picture != g_thumbnails.end() && seen.insert(name).second) {
          out.push_back({ name, picture->second.texture, picture->second.width, picture->second.height, rpm_menu::kWorld });
        }
      }
    }
    for (auto& [id, t] : allTextures()) {
      const uint64_t hash = t.renderedFrame && !t.layers[0].hash ? pictureName(id, t) : t.layers[0].hash; if (t.target != GL_TEXTURE_2D || !t.width || !hash || t.sheet) continue;
      if (t.shownHash != hash) { t.shownHash = hash; t.shownSince = g_frame; }
      if (t.usedFrame + 120 > g_frame && t.shownSince + 15 < g_frame && seen.insert(hash).second) { auto tag = tags.find(hash); out.push_back({ hash, id, t.width, t.height, tag == tags.end() ? rpm_menu::kWorld : tag->second, 0, t.sceneFrame + 120 < g_frame || !t.sceneFrame }); }
    }
    for (auto& [id, t] : allTextures()) if (t.target == GL_TEXTURE_2D && t.width) if (auto tag = tags.find(t.layers[0].hash); tag != tags.end() && seen.insert(tag->first).second) out.push_back({ tag->first, id, t.width, t.height, tag->second });
    std::sort(out.begin(), out.end(), [](auto& a, auto& b) { return a.traced != b.traced ? a.traced : a.width * a.height != b.width * b.height ? a.width * a.height > b.width * b.height : a.hash < b.hash; }); // a stable order, so nothing moves under the finger
    return out;
  }
  rpm_menu::Stats stats() override {
    remixapi_MobileStats s{}; s.structSize = sizeof(s); remixapi_mobile_GetStats(&s); static const std::string gpu = [] { remixapi_MobileCaps c{}; c.structSize = sizeof(c); remixapi_mobile_GetCaps(&c); return std::string(c.deviceName); }();
    rpm_menu::Stats o; o.gpu = gpu; o.gpuMs = s.gpuMilliseconds; o.waitMs = s.cpuMilliseconds; o.memoryMb = float(double(s.deviceMemoryBytes) / 1048576); o.traced = g_traced; o.meshes = s.meshes; o.textures = s.textures;
    o.width = s.tracedWidth; o.height = s.tracedHeight; o.hardware = s.rayTracingHardware != 0; o.sky = int(s.skyState); o.skyDone = s.skyShadersDone; o.skyTotal = s.skyShaders; o.skyProblem = s.skyProblem; o.missing = g_untexturedTriangles && !g_texturedTriangles ? "No texture was read from this game yet." : ""; o.failed = g_texturesFailed;
    o.instanced = g_lastFrame.instanced; o.otherCamera = g_lastFrame.otherCamera; o.noData = g_lastFrame.noShadow + g_lastFrame.noPosition + g_lastFrame.notTriangles; o.noMatrix = g_lastFrame.unresolved; return o;
  }
  std::string dataFolder() override { return g_dataFolders.empty() ? "" : g_dataFolders[0]; }
  void exportScene() override { remixapi_mobile_Capture(); }
  rpm_menu::Export exported() override { remixapi_MobileCapture c{}; c.structSize = sizeof(c); remixapi_mobile_GetCapture(&c); return { int(c.state), c.meshes, c.materials, c.textures, c.instances, c.folder, c.text }; }
  rpm_menu::Mods mods() override { remixapi_MobileMods m{}; m.structSize = sizeof(m); remixapi_mobile_GetMods(&m); return { m.loading != 0, m.mods, m.materials, m.meshes, m.textures, m.problems, m.names, m.firstProblem }; }
  void reloadMods() override { apply("mobile.reloadReplacements", "1"); }
  int profiler() override { return int(rpm::profile::state()); }
  bool preparing() override { return g_preparing; }
  void pick(float x, float y) override {
    g_pick = { g_config.pictureInScene, false, false, x, y, g_frame };
    if (!g_pick.waits) {
      const int turn = g_mirror.on ? g_mirror.turn : 0;               // as in overlay.frag, the other way round
      rpm::pickAt(turn == 1 ? 1 - y : turn == 2 ? 1 - x : turn == 3 ? y : x, turn == 1 ? x : turn == 2 ? 1 - y : turn == 3 ? 1 - x : y);
    }
  }
  bool picked(uint64_t& hash) override {
    if (g_pick.missed) {
      g_pick.missed = false;
      hash = 0;
      return true;
    }
    if (!rpm::picked(hash)) {
      return false;
    }
    rpm::flash(block(hash).pictures);
    return true;
  }
  bool heldBack() override { return g_heldBack && !g_config.rayTracing; }
  bool building() override { return rpm::buildingTagged(); }
  std::vector<std::pair<const char*, float>> steps() override { return rpm::gpuSteps(); }
  rpm::ShaderWait shaders() override { return g_state == kRunning ? rpm::shaderWait() : rpm::ShaderWait(); }
  rpm::CameraStatus camera() override { return rpm::cameraStatus(); }
  void steer(const rpm::CameraSteering& steering) override { rpm::steerCamera(steering); }
  std::vector<rpm::CameraLine> cameraPath(float aspect) override { return rpm::cameraPath(aspect); }
  std::vector<rpm::LightLine> lights() override { return rpm::lightLines(); }
  std::vector<std::string> grades() override { return rpm::gradeNames(); }
  std::string problem() override { return g_state == kRunning ? "" : g_state == kUntried ? "Waiting for the game to draw." : g_problem.empty() ? "Ray tracing is switched off in remix_mobile.conf (mobile.enable)." : g_problem; }
  int uiState() override { return g_remix.GetUIState ? int(g_remix.GetUIState()) : 0; }
  void setUiState(int s) override { if (g_remix.SetUIState) g_remix.SetUIState(remixapi_UIState(s)); }
} g_menuHost;

// Returns the name of the emulator core that was loaded last, such as "mupen64plus_next_gles3".
// Returns an empty name when there is none.
const std::string& loadedCore() {
  struct Search {
    unsigned long long changes = 0;
    std::string core;
  };
  static Search last;
  Search now;
  now.changes = last.changes;
  dl_iterate_phdr([](dl_phdr_info* i, size_t size, void* out) {
    Search& found = *static_cast<Search*>(out);
    if (size >= offsetof(dl_phdr_info, dlpi_subs) + sizeof(i->dlpi_subs)) {
      const unsigned long long changes = i->dlpi_adds + i->dlpi_subs;
      if (changes == last.changes) {
        return 1;
      }
      found.changes = changes;
    }
    const std::string path = i->dlpi_name ? i->dlpi_name : "";
    const size_t start = path.rfind('/') + 1;
    const size_t end = path.find("_libretro", start);
    if (end != std::string::npos && end > start) {
      found.core = path.substr(start, end - start);
    }
    return 0;
  }, &now);
  if (now.changes != last.changes || !now.changes) {
    last = now;
  }
  return last.core;
}

const char* const kMenuVs = "attribute vec2 p; attribute vec2 t; attribute vec4 c; uniform vec2 scale; varying highp vec2 uv; varying lowp vec4 color; void main() { uv = t; color = c; gl_Position = vec4(p.x * scale.x - 1.0, 1.0 - p.y * scale.y, 0.0, 1.0); }";
const char* const kMenuFs = "precision mediump float; varying highp vec2 uv; varying lowp vec4 color; uniform sampler2D t; void main() { gl_FragColor = color * texture2D(t, uv); }";

void drawMenu() {
  ScopedCpuProfileZoneN("Menu");
  EGLint w = 0, h = 0; surfaceSize(w, h); std::fill(std::begin(g_mirror.box), std::end(g_mirror.box), 0); if (g_mirror.turn & 1) std::swap(w, h);
  if (w < 64 || h < 64) return;
  static auto last = std::chrono::steady_clock::now(); auto now = std::chrono::steady_clock::now(); const float seconds = std::chrono::duration<float>(now - last).count(); last = now;
  rpm_menu::startTouch();
  ImDrawData* data = rpm_menu::frame(g_menuHost, w, h, seconds); if (!data || !data->TotalVtxCount) return;

  Context& c = ctx(); GLint scissor[4], blend[4], equation[2]; auto get = GLR(glGetIntegerv); get(GL_SCISSOR_BOX, scissor);
  get(GL_BLEND_SRC_RGB, &blend[0]); get(GL_BLEND_DST_RGB, &blend[1]); get(GL_BLEND_SRC_ALPHA, &blend[2]); get(GL_BLEND_DST_ALPHA, &blend[3]); get(GL_BLEND_EQUATION_RGB, &equation[0]); get(GL_BLEND_EQUATION_ALPHA, &equation[1]);
  {
    StateGuard guard(c); unsigned char* pixels; int fw, fh; const unsigned version = rpm_menu::fontAtlas(&pixels, &fw, &fh);
    if (!c.menuProgram) { c.menuProgram = buildProgram(kMenuFs, kMenuVs); c.menuScale = GLR(glGetUniformLocation)(c.menuProgram, "scale"); GLR(glGenTextures)(1, &c.menuFont); }
    if (c.menuFontVersion != version) {
      next_glBindTexture(GL_TEXTURE_2D, c.menuFont); next_glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, fw, fh, 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels); c.menuFontVersion = version;
      for (auto [k, v] : { std::pair{ GL_TEXTURE_MIN_FILTER, GL_LINEAR }, { GL_TEXTURE_MAG_FILTER, GL_LINEAR }, { GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE }, { GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE } }) GLR(glTexParameteri)(GL_TEXTURE_2D, GLenum(k), v);
    }
    next_glBindFramebuffer(GL_FRAMEBUFFER, g_mirror.fbo); next_glViewport(0, 0, w, h); next_glUseProgram(c.menuProgram); GLR(glUniform2f)(c.menuScale, 2.0f / float(w), 2.0f / float(h));
    next_glEnable(GL_BLEND); next_glEnable(GL_SCISSOR_TEST); GLR(glBlendEquation)(GL_FUNC_ADD); next_glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    for (GLuint i = 0; i < 3; ++i) next_glEnableVertexAttribArray(i);
    for (ImDrawList* list : data->CmdLists) {
      const auto* v = reinterpret_cast<const char*>(list->VtxBuffer.Data);
      next_glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, sizeof(ImDrawVert), v + offsetof(ImDrawVert, pos)); next_glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, sizeof(ImDrawVert), v + offsetof(ImDrawVert, uv)); next_glVertexAttribPointer(2, 4, GL_UNSIGNED_BYTE, GL_TRUE, sizeof(ImDrawVert), v + offsetof(ImDrawVert, col));
      for (const ImDrawCmd& cmd : list->CmdBuffer) {
        const int x0 = std::max(0, int(cmd.ClipRect.x)), y0 = std::max(0, int(cmd.ClipRect.y)), x1 = std::min(w, int(cmd.ClipRect.z)), y1 = std::min(h, int(cmd.ClipRect.w)); if (x1 <= x0 || y1 <= y0) continue;
        GLR(glScissor)(x0, h - y1, x1 - x0, y1 - y0);
        if (g_mirror.on) { int* b = g_mirror.box; const bool none = b[2] <= b[0]; b[0] = none ? x0 : std::min(b[0], x0); b[1] = none ? y0 : std::min(b[1], y0); b[2] = std::max(b[2], x1); b[3] = std::max(b[3], y1); }
        next_glBindTexture(GL_TEXTURE_2D, cmd.GetTexID() ? GLuint(cmd.GetTexID()) : c.menuFont); next_glDrawElements(GL_TRIANGLES, GLsizei(cmd.ElemCount), GL_UNSIGNED_SHORT, list->IdxBuffer.Data + cmd.IdxOffset);
      }
    }
    next_glDisable(GL_SCISSOR_TEST);
  }
  GLR(glScissor)(scissor[0], scissor[1], scissor[2], scissor[3]); next_glBlendFuncSeparate(GLenum(blend[0]), GLenum(blend[1]), GLenum(blend[2]), GLenum(blend[3])); GLR(glBlendEquationSeparate)(GLenum(equation[0]), GLenum(equation[1]));
}

// Without such a draw, the scene is taken to fill the screen as far as its shape allows.
void guessPick() {
  g_pick.waits = false;
  if (g_pick.shown) {                                                 // the scene is on the screen, but not under the finger
    g_pick.missed = true;
    return;
  }
  EGLint w = 0, h = 0;
  surfaceSize(w, h);
  const float wide = float(std::max(g_target.area[2], 1)) / float(std::max(g_target.area[3], 1)) * float(std::max(h, 1)) / float(std::max(w, 1));   // 1: the same shape
  rpm::pickAt((g_pick.x - 0.5f) / std::min(wide, 1.0f) + 0.5f, (g_pick.y - 0.5f) * std::max(wide, 1.0f) + 0.5f);
}

void endFrame() {
  // A game can load a library or look a function up at any time. Most do it at the start.
  if (rpm::isTranslated() && (rpm::librariesChanged() || !(g_gameFrames & (g_gameFrames - 1)))) catchGameCalls();
  if (g_state == kRunning) {
    g_menuHost.switchCore(loadedCore());
    if (g_pick.waits && g_frame > g_pick.since + 4) {
      guessPick();
    }
  }
  Context& c = ctx(); EGLint w, h; surfaceSize(w, h);
  arrivedFromVulkan();
  if (!g_gameFrames++) { auto text = [](GLenum e) { auto* t = reinterpret_cast<const char*>(GLR(glGetString)(e)); return std::string(t ? t : "?"); }; g_glName = text(GL_RENDERER) + ", " + text(GL_VERSION); }
  if (c.objects == g_scene) { g_sceneSeen = std::chrono::steady_clock::now(); g_sceneArea = std::max(g_sceneArea, w * h); }
  else if (g_scene && std::chrono::steady_clock::now() - g_sceneSeen < std::chrono::seconds(2)) return;
  else { if (g_scene) leaveScene(); if (w * h < g_largest) return; g_largest = w * h; }
  if (!g_injected && !g_records.empty()) inject();
  if (g_tracedNow && ++g_tracedFrames == 1) rpm::recorder::stage("tracing");
  if (g_tracedNow && g_tracedFrames % 1800 == 0 && g_frame - g_failedAt > 1800) rpm::recorder::steady();
  g_traced = g_tracedNow; g_tracedNow = 0; g_kept = g_keptNow; g_keptNow = false;   // kept: the GPU was busy, and the last picture stays
  g_lastFrame.instanced = g_stats.instanced - g_lastTotals.instanced; g_lastFrame.otherCamera = g_stats.otherCamera - g_lastTotals.otherCamera; g_lastFrame.noShadow = g_stats.noShadow - g_lastTotals.noShadow;
  g_lastFrame.noPosition = g_stats.noPosition - g_lastTotals.noPosition; g_lastFrame.notTriangles = g_stats.notTriangles - g_lastTotals.notTriangles; g_lastFrame.unresolved = g_stats.unresolved - g_lastTotals.unresolved; g_lastTotals = g_stats;
  loadConfig(); drawMenu();
  if (g_frame % 300 == 0 && g_state == kRunning) {
    remixapi_MobileStats s{}; s.structSize = sizeof(s); remixapi_mobile_GetStats(&s);
    logf("frame %llu: %u traced per frame, gpu %.1f ms, wait %.1f ms, %.0f MB, %u meshes, %u textures; per 300 frames: %u other camera, %u instanced, %u no position, %u not triangles, %u no vertex data, %u no camera", static_cast<unsigned long long>(g_frame), g_stats.recorded / 300, s.gpuMilliseconds, s.cpuMilliseconds, double(s.deviceMemoryBytes) / 1048576, s.meshes, s.textures, g_stats.otherCamera, g_stats.instanced, g_stats.noPosition, g_stats.notTriangles, g_stats.noShadow, g_stats.unresolved);
    g_stats = {}; g_lastTotals = {};
  }
  g_lastRecords = g_records.size() + g_lateDraws;
  g_lateDraws = 0;
  // A mesh of a streaming game that was there for one frame only is a pose, and does not come back.
  if (g_state == kRunning && (g_config.streamedMeshes || g_mirror.on)) for (auto it = g_meshes.begin(); it != g_meshes.end();) {
    if (it->second.used == it->second.born && it->second.born && it->second.used + 2 < g_frame) { if (it->second.handle) g_remix.DestroyMesh(it->second.handle); it = g_meshes.erase(it); } else ++it;
  }
  const uint64_t keep = uint64_t(g_config.evictFrames);
  if (g_state == kRunning && g_frame % 30 == 0) {
    for (auto it = g_meshes.begin(); it != g_meshes.end();) if (it->second.used + (it->second.kept ? 3600 : keep) < g_frame) { if (it->second.handle) g_remix.DestroyMesh(it->second.handle); it = g_meshes.erase(it); } else ++it;
    const uint64_t keepLook = g_config.keptTextures.empty() && !g_config.keepObjects ? keep : 3600;   // objects that the game has culled still show them
    for (auto it = g_materials.begin(); it != g_materials.end();) if (it->second.second + keepLook < g_frame) { g_remix.DestroyMaterial(it->second.first); it = g_materials.erase(it); } else ++it;
    for (auto it = g_remixTextures.begin(); it != g_remixTextures.end();) if (it->second.second + std::max(keep * 4, keepLook) < g_frame) { g_remix.DestroyTexture(it->second.first); if (auto t = g_thumbnails.find(it->first); t != g_thumbnails.end() && !g_menuHost.tagged(it->first)) { GLR(glDeleteTextures)(1, &t->second.texture); g_thumbnails.erase(t); } it = g_remixTextures.erase(it); } else ++it;
  }
  ProfilerPlotValueI64("Draws traced", g_traced); ProfilerPlotValueI64("Draws left out", g_lastFrame.instanced + g_lastFrame.otherCamera + g_lastFrame.noShadow + g_lastFrame.noPosition + g_lastFrame.notTriangles + g_lastFrame.unresolved);
  ProfilerPlotValueI64("Meshes", g_meshes.size()); ProfilerPlotValueI64("Textures", g_remixTextures.size());
  g_records.clear(); g_captures.clear(); g_beforeClear = 0; c.captureUsed = 0; c.front = false;
  g_injected = false; ++g_frame;
  ProfilerFrame();
}

// The first line is a word for the app, the rest is for whoever looks into a problem.
std::string reportText() {
  Lock l(g_lock); std::string out; char b[2400];
  auto line = [&](const char* f, auto... v) { std::snprintf(b, sizeof(b), f, v...); out += b; out += '\n'; };
  const char* result = g_state == kOff ? "off" : g_tracedFrames ? "traced" : !g_gameFrames ? "no-opengl" : g_state == kRunning && g_scene ? "nothing-traced" : "no-3d";
  line("%s", result); line("wrapper %s", kWrapperVersion);
  if (!rpm::recorder::lastRun().empty()) line("the last run had trouble with the GPU (%d in a row): %s", rpm::recorder::freezes(), rpm::recorder::lastRun().c_str());
  if (g_state == kOff) line("problem: %s", g_problem.empty() ? "switched off in the settings file" : g_problem.c_str());
  line("frames: %llu by the game, %llu by Android's windows, %llu traced", static_cast<unsigned long long>(g_gameFrames), static_cast<unsigned long long>(g_androidFrames), static_cast<unsigned long long>(g_tracedFrames));
  if (!g_glName.empty()) line("OpenGL: %s", g_glName.c_str());
  if (g_framesBetween) line("frames made in between: %llu", static_cast<unsigned long long>(g_framesBetween));
  if (g_gpuFailures) line("the GPU gave up %d times, the last time: %s", g_gpuFailures, g_gpuFailure.c_str());
  if (const auto steps = rpm::gpuSteps(); !steps.empty()) {
    std::string all;
    for (const auto& [name, ms] : steps) {
      char one[80];
      std::snprintf(one, sizeof(one), "%s%s %.1f", all.empty() ? "" : ", ", name, double(ms));
      all += one;
    }
    line("GPU steps in ms: %s", all.c_str());
  }
  if (g_mirror.on) line("%s", "drawn with Vulkan");
  if (g_fromVulkan) line("%s", "the game asked for Vulkan and was sent to OpenGL ES");
  if (rpm::isTranslated()) line("runs through a translator, %d calls caught", g_caught);
  if (g_state == kRunning) {
    remixapi_MobileStats s{}; s.structSize = sizeof(s); remixapi_mobile_GetStats(&s); remixapi_MobileCaps caps{}; caps.structSize = sizeof(caps); remixapi_mobile_GetCaps(&caps);
    line("Vulkan: %s%s%s", caps.deviceName, caps.rayTracingHardware ? "" : ", software ray tracing: no ", caps.rayTracingHardware ? "" : caps.missing); line("picture: %d x %d, ray tracing %.1f ms, %.0f MB, %u meshes, %u textures", g_surfaceW, g_surfaceH, double(s.gpuMilliseconds), double(s.deviceMemoryBytes) / 1048576, s.meshes, s.textures);
    line("traced at %u x %u; sky: %s%s", s.tracedWidth, s.tracedHeight, s.skyState == 0 ? "simple" : s.skyState == 1 ? "Numos, preparing" : s.skyState == 2 ? "Numos" : "simple, because Numos needs ", s.skyProblem);
    line("triangles with a texture: %llu, without: %llu; textures that failed: %u", static_cast<unsigned long long>(g_texturedTriangles), static_cast<unsigned long long>(g_untexturedTriangles), g_texturesFailed);
    if (remixapi_MobileMods m{ sizeof(m) }; remixapi_mobile_GetMods(&m) == REMIXAPI_ERROR_CODE_SUCCESS && (m.mods || m.problems)) line("mods: %u (%s), %u materials, %u meshes, %u problems: %.200s", m.mods, m.names, m.materials, m.meshes, m.problems, m.firstProblem);
    line("last frame: %u objects traced; left out: %u other camera, %u instanced, %u not triangles, %u no position, %u no vertex data, %u no camera", g_traced, g_lastFrame.otherCamera, g_lastFrame.instanced, g_lastFrame.notTriangles, g_lastFrame.noPosition, g_lastFrame.noShadow, g_lastFrame.unresolved);
  }
  std::vector<std::pair<uint64_t, const Program*>> busy;
  for (auto& [e, c] : g_contexts) for (auto& [id, p] : c.objects->programs) { uint64_t sum = 0; for (uint64_t n : p.outcomes) sum += n; if (sum) busy.push_back({ sum, &p }); }
  std::sort(busy.begin(), busy.end()); busy.erase(std::unique(busy.begin(), busy.end()), busy.end()); std::reverse(busy.begin(), busy.end());
  for (size_t i = 0; i < busy.size() && i < 12; ++i) {
    const Program& p = *busy[i].second; std::string sums; for (int o = 0; o < kOutcomes; ++o) if (p.outcomes[o]) sums += (sums.empty() ? "" : ", ") + std::to_string(p.outcomes[o]) + " " + kOutcomeNames[o];
    out += "shader: " + sums + "\n  " + p.about + (p.skinned ? "; skinned" : "") + (p.cutout && !p.facts.cutoutKnown ? "; cutout" : "") + "\n";
  }
  for (char& c : out) if (static_cast<unsigned char>(c) > 126) c = '?'; // Java's string function wants its own flavor of UTF-8
  if (out.size() > 12000) out.resize(12000);
  return out;
}

// Android finished a frame of one of its own windows. In a game that draws with Vulkan, this is all the wrapper gets to see.
void androidWindowSwap() {
  { Lock l(g_lock); if (g_androidFrames++) return; loadConfig(); }
  rpm_menu::startTouch();
}

bool vaoColorOn(Context& c, const Program& p) { return c.vaos[c.vao].a[p.color].on; }

// One scene is traced at a time. A larger window takes over from a smaller one, and any window from one that stopped drawing.
bool ownsScene(Context& c) {
  if (c.objects == g_scene) return true;
  EGLint w, h; surfaceSize(w, h);
  if (g_scene && w * h <= g_sceneArea && std::chrono::steady_clock::now() - g_sceneSeen < std::chrono::seconds(2)) return false;
  leaveScene(); g_scene = c.objects; g_sceneArea = w * h; g_sceneSeen = std::chrono::steady_clock::now();
  return true;
}

void aimAtPicture(const Context& c) { g_target.fbo = c.drawFbo; std::memcpy(g_target.area, c.viewport, sizeof(g_target.area)); }

// The menu lists every texture that the game draws with, also those of its display and those that no object shows.
void noteTextures(Context& c) {
  const auto p = programs().find(c.program); if (p == programs().end()) return;
  for (int s : p->second.samplers) if (auto u = p->second.units.find(s); u != p->second.units.end() && u->second >= 0 && u->second < GLint(kUnits)) if (const GLuint id = c.tex2D[u->second]) if (auto t = allTextures().find(id); t != allTextures().end()) {
    t->second.usedFrame = g_frame;
    if (c.drawFbo || !g_config.pictureInScene) {
      t->second.sceneFrame = g_frame;
    }
  }
}

// Such vertices say nothing about the lens, so the field of view is a setting.
void assumedCamera(const Context& c, Record& r) {
  const float up = 1 / std::tan(float(g_config.fieldOfView) * 0.00872664626f), aspect = c.viewport[2] > 0 && c.viewport[3] > 0 ? float(c.viewport[2]) / float(c.viewport[3]) : 4.0f / 3, n = 0.1f, f = 10000;
  static const float I[16] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 }; std::memcpy(r.view, I, 64);
  const float proj[16] = { up / aspect, 0, 0, 0, 0, up, 0, 0, 0, 0, -(f + n) / (f - n), -1, 0, 0, -2 * f * n / (f - n), 0 };
  for (float* m : { r.proj, r.viewProj, r.clip }) std::memcpy(m, proj, 64);
  r.hasViewProj = r.hasViewAndProj = true; r.hasWorld = r.hasModelView = false;
}

// The camera that the game draws one of its own pictures with. Rays then show what it sees, on the object with that picture.
void noteScreen(uint64_t picture, const Record& r) {
  float view[16], proj[16]; if (r.hasViewAndProj && isAffine(r.view) && isProjection(r.proj)) { std::memcpy(view, r.view, 64); std::memcpy(proj, r.proj, 64); } else if (!r.hasViewProj || !decompose(r.viewProj, view, proj)) return;
  double back[16]; if (!invert(view, back)) return;
  const double way = proj[11] < 0 ? -1 : 1; float camera[12]; for (int k = 0; k < 3; ++k) { camera[k] = float(back[12 + k]); camera[3 + k] = float(back[k] / double(proj[0])); camera[6 + k] = float(back[4 + k] / double(proj[5])); camera[9 + k] = float(way * back[8 + k]); }
  rpm::setScreenCamera(picture, camera);
}

// With mobile.gameLights: the lights that the game gives its shaders. The names are those of PPSSPP, of Unity, and common ones.
void noteLights(GLuint id, Program& p) {
  if (!p.lightsKnown) {
    p.lightsKnown = true; auto has_ = [&](const std::string& n) { return p.uniformByName.count(n) != 0; };
    for (int i = 0; i < 4; ++i) { const std::string n = std::to_string(i); if (has_("u_lightpos" + n) && has_("u_lightdiffuse" + n)) p.lights.push_back({ "u_lightpos" + n, "u_lightdiffuse" + n, has_("u_lightatt" + n) ? "u_lightatt" + n : "" }); }
    static const char* const pairs[][2] = { { "_WorldSpaceLightPos0", "_LightColor0" }, { "_MainLightPosition", "_MainLightColor" }, { "u_lightPos", "u_lightColor" }, { "u_LightPos", "u_LightColor" }, { "lightPosition", "lightColor" }, { "uLightPosition", "uLightColor" } };
    for (auto& [place, color] : pairs) if (has_(place) && has_(color)) p.lights.push_back({ place, color, "" });
  }
  for (const auto& l : p.lights) {
    std::array<float, 10> a{}; const auto it = p.uniformByName.find(l.place); const bool four = it != p.uniformByName.end() && p.uniforms[size_t(it->second)].type == GL_FLOAT_VEC4; const auto c = p.uniformByName.find(l.color);
    if (!uniformValue(id, p, l.place, a.data(), four ? 4 : 3) || c == p.uniformByName.end() || !uniformValue(id, p, l.color, a.data() + 4, 3)) continue;
    a[7] = 1; if (!l.falloff.empty()) { if (!uniformValue(id, p, l.falloff, a.data() + 7, 3)) continue; a[3] = 1; } else if (!four) a[3] = l.place.compare(0, 10, "u_lightpos") ? 1.0f : 0.0f;
    if (a[4] + a[5] + a[6] < 0.004f || std::fabs(a[0]) + std::fabs(a[1]) + std::fabs(a[2]) < 1e-6f || g_lights.size() >= 32) continue;
    if (a[3] == 0) { const float n = std::sqrt(a[0] * a[0] + a[1] * a[1] + a[2] * a[2]); for (int k = 0; k < 3; ++k) a[size_t(k)] /= n; }
    int32_t name[10]; for (size_t k = 0; k < 10; ++k) name[k] = int32_t(std::lround(std::clamp(double(a[k]) * 256, -2e9, 2e9))); g_lights.emplace(hashBytes(name, sizeof(name), 0x6c69676874ull), a);
  }
}

void repeat(const DrawCall& d) {
  if (!d.indexType) {
    if (d.instances > 1) {
      next_glDrawArraysInstanced(d.mode, d.first, d.count, d.instances);
    } else {
      next_glDrawArrays(d.mode, d.first, d.count);
    }
  } else if (d.baseVertex) {
    next_glDrawElementsBaseVertex(d.mode, d.count, d.indexType, d.indices, d.baseVertex);
  } else {
    next_glDrawElements(d.mode, d.count, d.indexType, d.indices);
  }
}

const char* const kPlaceFs = "precision highp float; varying highp vec2 uv; void main() { gl_FragColor = vec4(uv.x, 1.0 - uv.y, 0.5, 1.0); }";

// Finds the place in the scene that shows up under the finger, when the game puts the image with the scene onto the screen. The draw runs once
// with colors that stand for places, and the pixel under the finger is read. Then the image gets its content back and the game draws as usual.
void placePick(Context& c, const DrawCall& d) {
  const auto program = programs().find(c.program);
  if (program == programs().end()) {
    return;
  }
  const Program& p = program->second;
  const GLint* area = g_target.area;
  GLuint image = 0;
  for (int s : p.samplers) {
    const auto unit = p.units.find(s);
    if (unit == p.units.end() || unit->second < 0 || unit->second >= GLint(kUnits)) {
      continue;
    }
    const GLuint id = c.tex2D[unit->second];
    const auto t = allTextures().find(id);
    if (t != allTextures().end() && t->second.renderedFrame && t->second.renderedFrame + 3 >= g_frame && GLint(t->second.width) >= area[0] + area[2] && GLint(t->second.height) >= area[1] + area[3]) {
      image = id;
      break;
    }
  }
  EGLint w = 0, h = 0;
  surfaceSize(w, h);
  if (!image || area[2] <= 0 || area[3] <= 0 || w <= 0 || h <= 0) {
    return;
  }
  static std::map<Context*, std::pair<GLuint, GLuint>> programsOf;    // the one with the places, and the one that copies
  auto& [places, copies] = programsOf[&c];
  GLuint target = 0, kept = 0;
  bool ready = false;
  {
    StateGuard guard(c);
    if (!places) {
      places = buildProgram(kPlaceFs);
      copies = buildProgram(kCopyFs);
    }
    while (GLR(glGetError)() != GL_NO_ERROR) {}
    GLR(glGenFramebuffers)(1, &target);
    GLR(glGenTextures)(1, &kept);
    next_glBindFramebuffer(GL_FRAMEBUFFER, target);
    next_glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, image, 0);
    next_glBindTexture(GL_TEXTURE_2D, kept);
    next_glCopyTexImage2D(GL_TEXTURE_2D, 0, GL_RGB, area[0], area[1], area[2], area[3], 0);
    for (auto [k, v] : { std::pair{ GL_TEXTURE_MIN_FILTER, GL_NEAREST }, { GL_TEXTURE_MAG_FILTER, GL_NEAREST }, { GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE }, { GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE } }) {
      next_glTexParameteri(GL_TEXTURE_2D, GLenum(k), v);
    }
    ready = GLR(glGetError)() == GL_NO_ERROR;
    if (ready) {
      next_glViewport(area[0], area[1], area[2], area[3]);
      next_glUseProgram(places);
      guard.quad();
    }
  }
  if (ready) {
    g_pick.shown = true;
    repeat(d);
    StateGuard guard(c);
    uint8_t seen[4] = {};
    next_glBindFramebuffer(GL_FRAMEBUFFER, 0);
    GLR(glReadPixels)(std::clamp(GLint(g_pick.x * float(w)), 0, w - 1), std::clamp(GLint((1 - g_pick.y) * float(h)), 0, h - 1), 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, seen);
    next_glBindFramebuffer(GL_FRAMEBUFFER, target);
    next_glViewport(area[0], area[1], area[2], area[3]);
    next_glUseProgram(copies);
    next_glBindTexture(GL_TEXTURE_2D, kept);
    guard.quad();
    if (seen[2] > 96 && seen[2] < 160) {                             // else something other than the scene is there
      g_pick.waits = false;
      rpm::pickAt(float(seen[0]) / 255, float(seen[1]) / 255);
    }
  }
  GLR(glDeleteFramebuffers)(1, &target);
  GLR(glDeleteTextures)(1, &kept);
}

// Looks at one draw before it runs. Returns false when the game's own draw should be skipped.
bool onDraw(const DrawCall& d) {
  ScopedCpuProfileZoneN("Read a draw");
  Lock l(g_lock); Context& c = ctx();
  if (c.drawFbo) if (auto f = c.fbos.find(c.drawFbo); f != c.fbos.end() && f->second.texture) allTextures()[f->second.texture].renderedFrame = g_frame;
  if (g_listOpen + 2 > g_frame) noteTextures(c);
  if (g_pick.waits && !c.drawFbo && !g_mirror.on && c.version >= 3 && d.count > 0 && d.instances) placePick(c, d);
  if (g_injected && c.objects == g_scene && !g_config.uiTextures.empty() && c.depthTest && c.colorMask && d.count > 0) {
    if (const auto late = programs().find(c.program); late != programs().end() && late->second.linked) {
      Record q;
      g_lateDraws += readMatrices(late->second, q);
    }
  }
  if ((g_injected && c.objects == g_scene) || d.count <= 0 || d.instances == 0 || !c.program || !startRuntime() || !g_config.rayTracing) return true;
  auto found = programs().find(c.program); if (found == programs().end() || !found->second.linked) return true;
  Program& p = found->second;
  auto textureAt = [&](int sampler) -> GLuint { auto u = p.units.find(sampler); return u != p.units.end() && u->second >= 0 && u->second < GLint(kUnits) ? (p.uniforms[size_t(sampler)].type == GL_SAMPLER_2D_ARRAY ? c.texArray : c.tex2D)[u->second] : 0; };
  auto left = [&](Outcome o) { p.outcomes[o] += uint64_t(d.count) / 3 * uint64_t(std::max(d.instances, 1)); };
  Record r; r.program = c.program; r.fbo = c.drawFbo; r.texture = p.sampler >= 0 ? textureAt(p.sampler) : 0;
  auto tex = allTextures().find(r.texture); 
  if (!p.mark) {
    p.mark = hashBytes(p.fragmentSource.data(), p.fragmentSource.size(), hashBytes(p.vertexSource.data(), p.vertexSource.size(), hashBytes(p.about.data(), p.about.size(), 0x756e74657874ull))) | 1;
    if (g_config.logDraws) logf("program %u: its objects without a texture are 0x%016llX", c.program, static_cast<unsigned long long>(p.mark));
  }
  const bool uiTagged = tex != allTextures().end() ? tex->second.layers[0].hash && g_config.uiTextures.count(tex->second.layers[0].hash) : g_config.uiTextures.count(p.mark) != 0;
  if (findsMatrices()) learnMatrices(c.program, p);
  bool perspective = readMatrices(p, r) && !(!c.depthTest && c.blend);
  if (uiTagged && perspective) {
    // The game's display comes after its scene, and stays on top. What is tagged as UI in the middle of the scene would vanish behind the traced
    // picture, so it is traced with its own colors.
    r.worldUi = c.depthTest && g_records.size() * 10 < g_lastRecords * 9;
    perspective = r.worldUi;
  }
  const bool projected = !perspective && !uiTagged && g_config.projectedVertices && p.capture && c.depthTest && r.texture != 0 && seemsProjected(c, p, r);   // what shows the picture has no depth test
  if (projected) { assumedCamera(c, r); perspective = true; }
  g_mirror.seen = perspective ? rpm::mirror::Seen::kScene : rpm::mirror::Seen::kFlat;
  if (!perspective) {
    left(kFlat);
    if (g_mirror.on) for (int s : p.samplers) if (auto t = allTextures().find(textureAt(s)); t != allTextures().end() && t->second.renderedFrame + 1 >= g_frame) g_mirror.seen = rpm::mirror::Seen::kPostProcess;
    if (g_config.pictureInScene && c.objects == g_scene && !g_records.empty()) {
      // The game draws its display into the same image, after the scene. A flat draw between two 3D ones is not the display yet.
      // A draw into another image shows that the scene is complete too, because it takes the picture from there.
      if (c.drawFbo != g_target.fbo || g_records.size() * 10 >= g_lastRecords * 9) inject();
      return true;
    }
    if (c.drawFbo || c.objects != g_scene || g_records.empty()) return true;
    for (int s : p.samplers) if (auto t = allTextures().find(textureAt(s)); t != allTextures().end() && t->second.renderedFrame + 1 >= g_frame) return true; // the game's post-processing: its output goes below ours
    inject();                                                         // first UI draw: the scene is complete
    return true;
  }
  if (!c.colorMask || !ownsScene(c)) return true;                     // depth prepass, or another window's 3D
  if (c.cull && c.cullFace == GL_FRONT_AND_BACK) return true;         // draws nothing: some games hide the player's own body this way
  if (c.drawFbo) { auto f = c.fbos.find(c.drawFbo); if (f != c.fbos.end() && !f->second.color) return true; } // shadow map
  if (g_config.logDraws && c.drawFbo) if (auto f = c.fbos.find(c.drawFbo); f != c.fbos.end() && f->second.texture) { static std::set<uint64_t> told; const TextureObj& t = allTextures()[f->second.texture]; if (const uint64_t name = pictureName(f->second.texture, t); told.insert(name).second) logf("picture 0x%016llX %ux%u, drawn by the game", static_cast<unsigned long long>(name), t.width, t.height); }
  if (!g_config.screenTextures.empty() && c.drawFbo) if (auto f = c.fbos.find(c.drawFbo); f != c.fbos.end() && f->second.texture) if (auto t = allTextures().find(f->second.texture); t != allTextures().end())
    if (const uint64_t name = pictureName(t->first, t->second); g_config.screenTextures.count(name)) { noteScreen(name, r); return true; }
  if (g_config.gameLights && !(tex != allTextures().end() ? g_config.unlightingTextures.count(tex->second.layers[0].hash) : g_config.unlightingTextures.count(p.mark))) noteLights(c.program, p);
  if (d.mode != GL_TRIANGLES && d.mode != GL_TRIANGLE_STRIP && d.mode != GL_TRIANGLE_FAN) { ++g_stats.notTriangles; left(kNotTriangles); return true; }
  if (d.instances > 1) { ++g_stats.instanced; left(kInstanced); return true; }
  if (p.position < 0) { ++g_stats.noPosition; left(kNoPosition); return true; }

  understand(c.program, p); if (g_mirror.on) learnTint(c.program, p); if (g_config.movingOrigin) followOrigin(c.program, p, r);
  // A lightmap is no paint. Another texture of the same shader has the color, and when there is none, the draw only adds light to one before it.
  auto isLightmap = [&](GLuint id) { auto t = allTextures().find(id); return t != allTextures().end() && t->second.layers[0].hash && g_config.lightmapTextures.count(t->second.layers[0].hash); };
  for (size_t tries = 0; !g_config.lightmapTextures.empty() && p.sampler >= 0 && isLightmap(textureAt(p.sampler)) && tries < 8; ++tries) {
    if (p.notColor.empty()) { p.firstSampler = p.sampler; p.firstArray = p.arraySampler; }
    auto nameOf = [&](int i) { const std::string& n = p.uniforms[size_t(i)].name; return n.substr(0, n.find('[')); };
    p.notColor.insert(nameOf(p.sampler)); int other = -1; for (int i : p.samplers) if (other < 0 && textureAt(i) && !isLightmap(textureAt(i)) && !p.notColor.count(nameOf(i))) other = i;
    if (other < 0 && c.blend) { p.sampler = p.firstSampler; p.notColor.clear(); left(kFlat); return true; }
    p.sampler = other; p.arraySampler = other >= 0 && p.uniforms[size_t(other)].type == GL_SAMPLER_2D_ARRAY; p.factsKey = 0; p.readBefore.clear(); if (other >= 0) understand(c.program, p);
  }
  r.texture = p.sampler >= 0 ? textureAt(p.sampler) : 0; r.mark = p.mark;
  r.blend = c.blend && !(c.src == GL_ONE && c.dst == GL_ZERO); r.src = c.src; r.dst = c.dst; r.cutout = p.facts.cutoutKnown ? p.facts.cutout : p.cutout; r.alphaRef = p.facts.cutout ? p.facts.alphaRef : 0.5f; r.doubleSided = !c.cull; r.sky = g_config.autoSky && !c.depthMask && !r.blend;
  if (r.blend && c.dst == GL_ZERO) r.blend = false;
  r.front = c.front && c.clearedFbo == c.drawFbo;
  const float one[4] = { 1, 1, 1, 1 };
  std::memcpy(r.tint, one, 16); const int tint = p.tint < 0 && g_config.materialColors ? p.materialColor : p.tint; if (tint >= 0) { int n = p.uniforms[tint].type == GL_FLOAT_VEC3 ? 3 : 4; readFloats(p, tint, n, r.tint); if (!p.tintAlpha) r.tint[3] = 1; }
  float st[4] = { 1, 1, 0, 0 }; if (p.st >= 0) readFloats(p, p.st, 4, st);
  const float named[6] = { st[0], 0, st[2], 0, st[1], st[3] }; std::memcpy(r.uv, p.facts.mapped ? p.facts.uv : named, sizeof(r.uv));
  if (p.color >= 0 && g_config.vertexColors && !vaoColorOn(c, p)) { const float* k = c.current[p.color]; if (k[0] + k[1] + k[2] > 0) for (int i = 0; i < 4; ++i) if (i < 3 ? p.facts.vertexColor : p.facts.vertexAlpha) r.tint[i] *= k[i]; } // a constant color attribute is a tint
  if (r.texture && p.facts.keyed) { TextureObj& t = allTextures()[r.texture]; t.keyed = true; std::memcpy(t.key, p.facts.key, 3); }
  if (r.texture) { // a sampler object overrules the texture's own settings
    r.sampling = allTextures()[r.texture].sampling; const GLint unit = p.units[p.sampler];
    if (const GLuint s = unit >= 0 && unit < GLint(kUnits) ? c.sampler[unit] : 0) if (auto o = c.objects->samplers.find(s); o != c.objects->samplers.end()) r.sampling = o->second;
  }
  // Android decides the front of a triangle on the screen, and a ray in the mesh's own space.
  const bool clockwise = (c.frontFace == GL_CW) != (c.cull && c.cullFace == GL_FRONT), flip = clockwise != isMirrored(r.clip); const Vao& vao = c.vaos[c.vao];

  if ((p.skinned || projected) && p.capture) {
    Capture cap; uint32_t first = 0; cap.projected = projected; if (projected) cap.look = lookOf(c, p, r);
    const bool flipPosed = clockwise != isMirrored(r.hasViewProj ? r.viewProj : r.clip); // the posed vertices come back in world space
    if (!readGeometry(c, p, d, flipPosed, cap.vertices, cap.indices, first)) { ++g_stats.noShadow; left(kNoData); return true; }
    cap.count = uint32_t(cap.vertices.size());
    if (captureSkinned(c, first, cap.count, cap.buffer)) {
      if (g_config.pictureInScene) aimAtPicture(c);
      r.capture = int(g_captures.size()); r.triangles = uint32_t(cap.indices.size() / 3); g_captures.push_back(std::move(cap)); g_records.push_back(r); return !g_config.skipRaster; }
  }

  // A mesh is known by the buffers behind it and their version, so an unchanged draw costs a hash and no vertex reads.
  uint64_t key = hashValue(d.mode, flip); bool client = (d.indexType && !vao.elements) || g_config.streamedMeshes;
  // A game that sends its whole scene again in new buffers for every frame has other buffers and places in them each time, so only the content counts.
  if (!g_config.streamedMeshes) { const int64_t range[4] = { d.count, d.first, int64_t(d.indexType), d.baseVertex }; key = hashBytes(range, sizeof(range), key); }
  if (d.indexType && vao.elements && !g_config.streamedMeshes) { const uint64_t e[3] = { vao.elements, buffers()[vao.elements].version, reinterpret_cast<uint64_t>(d.indices) }; key = hashBytes(e, sizeof(e), key); }
  const bool listed = g_config.perVertex && p.matrixIndex >= 0 && vao.a[p.matrixIndex].on && matrixList(p) >= 0;
  TextureObj* const sheet = [&]() -> TextureObj* {
    const int n = g_config.blockTextures; if (n < 2 || listed || p.arraySampler || !r.texture || (g_config.movingOrigin && !p.moves)) return nullptr;
    static const float whole[6] = { 1, 0, 0, 0, 1, 0 }; for (int i = 0; i < 6; ++i) if (std::fabs(r.uv[i] - whole[i]) > 1e-4f) return nullptr;
    TextureObj& t = allTextures()[r.texture]; if (t.width < uint32_t(n) * 4 || t.width % uint32_t(n) || t.height % uint32_t(n)) return nullptr;
    if (!t.sheet) { t.sheet = std::make_shared<Sheet>(); t.sheet->across = n; } return &t;
  }();
  if (const uint64_t cut = sheet ? findMarked(*sheet, r.blend).signature : 0) key = hashValue(cut, key);
  if (sheet) key = hashValue(sheet->sheet->across, hashValue(r.sampling.nearest, hashBytes(r.tint, sizeof(r.tint), key)));
  const bool layered = !listed && p.arraySampler && r.texture; const int partAt = listed ? p.matrixIndex : layered ? p.layer : -1; const int meaning[6] = { p.uvAt[0], p.uvAt[1], p.facts.vertexColor, p.facts.vertexAlpha, p.facts.bakedLight, g_config.shaderOpacity ? int(p.facts.opacity[0] * 100) << 8 | int(p.facts.opacity[1] * 100) : 0 }; key = hashBytes(meaning, sizeof(meaning), key);
  for (int loc : { p.position, p.normal, p.texcoord, p.color, partAt }) {
    if (loc < 0) { key = hashValue(loc, key); continue; }
    const Attrib& a = vao.a[loc]; client |= a.on && !a.buffer;
    if (g_config.streamedMeshes) continue;
    const uint64_t e[9] = { a.on, a.buffer, a.buffer ? buffers()[a.buffer].version : 0, uint64_t(a.size), a.type, a.norm, uint64_t(a.stride), a.buffer ? reinterpret_cast<uint64_t>(a.ptr) : 0, a.divisor }; key = hashBytes(e, sizeof(e), key);
  }
  std::vector<remixapi_HardcodedVertex> vertices; std::vector<uint32_t> indices, layers; uint32_t first = 0; auto* const wantLayers = layered || listed ? &layers : nullptr;
  if (client) { // client arrays carry no version, so the content is the key
    if (!readGeometry(c, p, d, flip, vertices, indices, first, wantLayers, listed ? partAt : -1)) { ++g_stats.noShadow; left(kNoData); return true; }
    key = hashBytes(indices.data(), indices.size() * 4, hashBytes(vertices.data(), vertices.size() * sizeof(vertices[0]), hashBytes(layers.data(), layers.size() * 4, key)));
  }
  const uint64_t shown = r.texture ? allTextures()[r.texture].layers[0].hash : p.mark; const bool smooth = !sheet && !layered && g_config.smoothTextures.count(shown) != 0; if (layered && !g_config.smoothTextures.empty()) key = hashValue(g_tagVersion, key); if (smooth) key = hashValue(0x736d6f6f7468ull, key);
  auto [it, fresh] = g_meshes.try_emplace(key);
  if (fresh) {
    it->second.born = g_frame;
    if (!client && !readGeometry(c, p, d, flip, vertices, indices, first, wantLayers, listed ? partAt : -1)) { ++g_stats.noShadow; left(kNoData); }
    else if (smooth && !indices.empty()) { smoothNormals(vertices, indices); addMesh(it->second, key, vertices, indices); }
    else if ((layered || listed) && !indices.empty()) addLayers(key, vertices, indices, layers, layered ? &allTextures()[r.texture] : nullptr);
    else if (sheet && !indices.empty()) addTiles(it->second, key, vertices, indices, r, *sheet);
    else addMesh(it->second, key, vertices, indices);
  }
  if (g_config.pictureInScene) aimAtPicture(c);
  SceneMesh& mesh = g_meshes[key]; mesh.used = g_frame; mesh.kept = g_config.keepObjects || g_config.keptTextures.count(shown) != 0; auto record = [&](uint64_t k, const SceneMesh& m) { if (!m.handle || (listed && !pickMatrix(c.program, p, m.layer, r))) return; r.mesh = k; r.triangles = m.triangles; r.layer = listed ? 0 : m.layer; g_records.push_back(r); };
  if (mesh.parts.empty()) { if (!mesh.handle) return true; record(key, mesh); }
  for (uint64_t part : mesh.parts) if (auto m = g_meshes.find(part); m != g_meshes.end()) {
    SceneMesh& own = m->second;
    own.used = g_frame;
    own.kept = g_config.keepObjects;
    if (!g_config.keepObjects && !g_config.keptTextures.empty() && r.texture) {
      const TextureObj& t = allTextures()[r.texture];
      own.kept = g_config.keptTextures.count(sheet ? own.tiles.size() == 1 ? tileName(t, own.tiles[0]) : 0 : t.layers[std::min<size_t>(own.layer, t.layers.size() - 1)].hash) != 0;
    }
    record(part, own);
  }
  return !g_config.skipRaster || !g_havePicture;
}

// ---------------------------------------------------------------- hooks

BufferObj* boundBuffer(GLenum target) { Context& c = ctx(); GLuint id = target == GL_ELEMENT_ARRAY_BUFFER ? c.vaos[c.vao].elements : c.bound[target]; return id ? &buffers()[id] : nullptr; }

EGLBoolean hook_eglMakeCurrent(EGLDisplay d, EGLSurface dr, EGLSurface rd, EGLContext c) {
  EGLBoolean ok = next_eglMakeCurrent(d, dr, rd, c);
  if (ok) { Lock l(g_lock); for (const RemixHook& h : kHooks) if (!*h.next) *h.next = reinterpret_cast<RemixProc>(driverFunction(h.name)); if (rpm::isTranslated()) catchGameCalls(); loadConfig(); t_ctx = c == EGL_NO_CONTEXT ? nullptr : &g_contexts[c]; }
  return ok;
}
EGLContext hook_eglCreateContext(EGLDisplay d, EGLConfig config, EGLContext share, const EGLint* attributes) {
  EGLContext made = next_eglCreateContext(d, config, share, attributes); if (made == EGL_NO_CONTEXT) return made;
  Lock l(g_lock); Context fresh; if (auto it = g_contexts.find(share); share != EGL_NO_CONTEXT && it != g_contexts.end()) fresh.objects = it->second.objects;
  g_contexts[made] = std::move(fresh); return made;
}
EGLBoolean hook_eglDestroyContext(EGLDisplay d, EGLContext c) { EGLBoolean ok = next_eglDestroyContext(d, c); if (ok) { Lock l(g_lock); auto it = g_contexts.find(c); if (it != g_contexts.end() && t_ctx != &it->second) g_contexts.erase(it); } return ok; }
// Frame generation. Between two frames of the game, one more is made that shows everything half way. The path tracer knows how far each surface has
// moved. What did not change at all, like most of a game's buttons, stays where it is.
const char* const kPlainFs = "precision mediump float; varying highp vec2 uv; uniform sampler2D t; void main() { gl_FragColor = vec4(texture2D(t, uv).rgb, 1.0); }";
const char* const kBetweenFs = R"(precision highp float;
varying highp vec2 uv;
uniform sampler2D t, before, motion;
uniform vec4 menu;                                       // stays as it is: left, bottom, right, top
uniform vec2 step_;                                      // between two places of the motion
vec2 moved(vec2 at) {
  vec4 m = floor(texture2D(motion, vec2(at.x, 1.0 - at.y)) * 255.0 + 0.5);
  vec2 v = m.xz + m.yw * 256.0;
  v -= step(32768.0, v) * 65536.0;
  return v / 32767.0 * vec2(1.0, -1.0);
}
bool rests(vec2 at) { vec3 d = abs(texture2D(t, at).rgb - texture2D(before, at).rgb); return max(d.r, max(d.g, d.b)) < 0.006; }
void main() {
  vec3 now = texture2D(t, uv).rgb;
  gl_FragColor = vec4(now, 1.0);
  if (rests(uv) || (all(greaterThan(uv, menu.xy)) && all(lessThan(uv, menu.zw)))) return;
  vec2 at = uv;
  for (int i = 0; i < 3; ++i) at = uv - moved(at) * 0.5;
  // At the edge of an object, the motion of a neighbor can fit better.
  float best = 9.0;
  vec2 from = at;
  for (int i = 0; i < 5; ++i) {
    vec2 side = i == 0 ? vec2(0.0) : vec2(i == 1 || i == 2 ? 1.0 : -1.0, i == 1 || i == 3 ? 1.0 : -1.0);
    vec2 m = moved(from + side * step_), here = uv - m * 0.5;
    vec3 off = abs(texture2D(t, here).rgb - texture2D(before, here + m).rgb);
    float bad = off.r + off.g + off.b + (i == 0 ? 0.0 : 0.02);
    if (bad < best) { best = bad; at = here; }
  }
  vec2 middle = (at - uv) * -2.0;
  vec2 way = middle, then_ = at + way;
  if (max(abs(way.x), abs(way.y)) > 0.3 || then_.x < 0.0 || then_.y < 0.0 || then_.x > 1.0 || then_.y > 1.0) return;
  vec3 a = texture2D(t, at).rgb, b = texture2D(before, then_).rgb, d = abs(a - b);
  float apart = max(d.r, max(d.g, d.b));
  if (length(way) > 0.002 && rests(at)) a = b;           // a button that stands still would leave a trail
  gl_FragColor = vec4(mix(mix(a, b, 0.5), a, smoothstep(0.15, 0.4, apart)), 1.0);
}
)";

// Returns whether the frame in the middle is in the back buffer. The game's own frame is kept to be shown after it.
bool drawBetween(Context& c) {
  uint32_t mw = 0, mh = 0;
  uint64_t picture = 0;
  const uint32_t* words = rpm::motionOfPicture(mw, mh, picture);
  EGLint w = 0, h = 0;
  surfaceSize(w, h);
  if (!words || !mw || !mh || w < 64 || h < 64 || c.noBetween || g_mirror.on || c.version < 3) return false;
  StateGuard guard(c);
  auto smooth = [](GLint filter) {
    for (auto [k, v] : { std::pair{ GL_TEXTURE_MIN_FILTER, filter }, { GL_TEXTURE_MAG_FILTER, filter }, { GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE }, { GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE } }) GLR(glTexParameteri)(GL_TEXTURE_2D, GLenum(k), v);
  };
  if (!c.betweenProgram) {
    c.betweenProgram = buildProgram(kBetweenFs);
    GLint linked = 0;
    GLR(glGetProgramiv)(c.betweenProgram, GL_LINK_STATUS, &linked);
    c.noBetween = !linked;
    next_glUniform1i(GLR(glGetUniformLocation)(c.betweenProgram, "before"), 1);
    next_glUniform1i(GLR(glGetUniformLocation)(c.betweenProgram, "motion"), 2);
    c.plainProgram = buildProgram(kPlainFs);
    GLR(glGenTextures)(2, c.frames);
    GLR(glGenTextures)(1, &c.motion);
    if (c.noBetween) return false;
  }
  const bool sized = c.framesW == w && c.framesH == h;
  if (!sized) {
    for (GLuint t : c.frames) {
      next_glBindTexture(GL_TEXTURE_2D, t);
      next_glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
      smooth(GL_LINEAR);
    }
    c.framesW = w;
    c.framesH = h;
  }
  next_glBindFramebuffer(GL_FRAMEBUFFER, 0);
  c.frame ^= 1;
  next_glBindTexture(GL_TEXTURE_2D, c.frames[c.frame]);
  GLR(glCopyTexSubImage2D)(GL_TEXTURE_2D, 0, 0, 0, 0, 0, w, h);
  const bool follows = sized && picture == c.betweenPicture + 1;        // both frames show pictures that belong together
  c.betweenPicture = picture;
  if (!follows) return false;
  static std::vector<uint32_t> two;
  two.resize(size_t(mw) * mh);
  for (size_t i = 0; i < two.size(); ++i) two[i] = words[i * 3 + 2];
  // The game's textures at the units 1 and 2 come back after the drawing.
  GLint kept[2] = {}, samplers[2] = {};
  for (int k = 0; k < 2; ++k) {
    next_glActiveTexture(GLenum(GL_TEXTURE1 + k));
    GLR(glGetIntegerv)(GL_TEXTURE_BINDING_2D, &kept[k]);
    GLR(glGetIntegerv)(GL_SAMPLER_BINDING, &samplers[k]);
    GLR(glBindSampler)(GLuint(1 + k), 0);
  }
  next_glBindTexture(GL_TEXTURE_2D, c.motion);
  if (c.motionW != int(mw) || c.motionH != int(mh)) {
    next_glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, GLsizei(mw), GLsizei(mh), 0, GL_RGBA, GL_UNSIGNED_BYTE, two.data());
    smooth(GL_NEAREST);
    c.motionW = int(mw);
    c.motionH = int(mh);
  } else {
    next_glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, GLsizei(mw), GLsizei(mh), GL_RGBA, GL_UNSIGNED_BYTE, two.data());
  }
  next_glActiveTexture(GL_TEXTURE1);
  next_glBindTexture(GL_TEXTURE_2D, c.frames[c.frame ^ 1]);
  next_glActiveTexture(GL_TEXTURE0);
  next_glBindTexture(GL_TEXTURE_2D, c.frames[c.frame]);
  next_glViewport(0, 0, w, h);
  next_glUseProgram(c.betweenProgram);
  const rpm_menu::Region menu = rpm_menu::region();
  GLR(glUniform4f)(GLR(glGetUniformLocation)(c.betweenProgram, "menu"), menu.visible ? menu.x0 - 0.01f : 2, 1 - menu.y1 - 0.02f, menu.x1 + 0.01f, 1 - menu.y0 + 0.02f);
  GLR(glUniform2f)(GLR(glGetUniformLocation)(c.betweenProgram, "step_"), 1.0f / float(mw), 1.0f / float(mh));
  guard.quad();
  for (int k = 0; k < 2; ++k) {
    next_glActiveTexture(GLenum(GL_TEXTURE1 + k));
    next_glBindTexture(GL_TEXTURE_2D, GLuint(kept[k]));
    GLR(glBindSampler)(GLuint(1 + k), GLuint(samplers[k]));
  }
  next_glActiveTexture(GL_TEXTURE0);
  return true;
}
void drawKept(Context& c) {
  StateGuard guard(c);
  next_glBindFramebuffer(GL_FRAMEBUFFER, 0);
  next_glBindTexture(GL_TEXTURE_2D, c.frames[c.frame]);
  next_glViewport(0, 0, c.framesW, c.framesH);
  next_glUseProgram(c.plainProgram);
  guard.quad();
}

// Shows the frame when it is its turn. With low latency, the game may only be one frame ahead of the GPU, where drivers let it be two or three.
template <typename Swap> EGLBoolean pacedSwap(Swap swap) {
  using Clock = std::chrono::steady_clock;
  static rpm::FrameLimiter limiter;
  static thread_local GLsync last = nullptr;
  static Clock::time_point shown{};
  static float interval = 0;                                            // the usual time between two frames of the game, in seconds
  static const auto fence = reinterpret_cast<GLsync (*)(GLenum, GLbitfield)>(driverFunction("glFenceSync"));
  static const auto wait = reinterpret_cast<GLenum (*)(GLsync, GLbitfield, GLuint64)>(driverFunction("glClientWaitSync"));
  static const auto remove = reinterpret_cast<void (*)(GLsync)>(driverFunction("glDeleteSync"));
  const rpm::Pacing p = rpm::pacing();
  limiter.wait(p.frameRateLimit);
  const auto now = Clock::now();
  const float took = std::chrono::duration<float>(now - shown).count();
  shown = now;
  interval += (std::clamp(took, 0.0f, 0.25f) - interval) * 0.2f;
  if (p.frameGeneration && interval > 0.012f) {
    Context* c = nullptr;
    {
      Lock l(g_lock);
      if (g_state == kRunning && ctx().objects == g_scene && drawBetween(ctx())) c = &ctx();
    }
    if (c) {
      swap();
      // The game's own frame follows in the middle of the time until the next one.
      std::this_thread::sleep_until(now + std::chrono::duration_cast<Clock::duration>(std::chrono::duration<float>(std::min(interval, 0.1f) * 0.5f)));
      Lock l(g_lock);
      drawKept(*c);
      ++g_framesBetween;
    }
  }
  const EGLBoolean ok = swap();
  if (last) {
    wait(last, GL_SYNC_FLUSH_COMMANDS_BIT, 100000000);
    remove(last);
    last = nullptr;
  }
  if (p.lowLatency && fence && wait && remove) last = fence(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
  return ok;
}
EGLBoolean hook_eglSwapBuffers(EGLDisplay d, EGLSurface s) { { Lock l(g_lock); endFrame(); } return pacedSwap([&] { return next_eglSwapBuffers(d, s); }); }
EGLBoolean hook_eglSwapBuffersWithDamageKHR(EGLDisplay d, EGLSurface s, const EGLint* r, EGLint n) { { Lock l(g_lock); endFrame(); } return pacedSwap([&] { return g_state == kRunning ? next_eglSwapBuffersWithDamageKHR(d, s, nullptr, 0) : next_eglSwapBuffersWithDamageKHR(d, s, r, n); }); }

void hook_glBindBuffer(GLenum t, GLuint b) { next_glBindBuffer(t, b); Lock l(g_lock); Context& c = ctx(); if (t == GL_ELEMENT_ARRAY_BUFFER) c.vaos[c.vao].elements = b; else c.bound[t] = b; }
void hook_glBindBufferBase(GLenum t, GLuint i, GLuint b) { next_glBindBufferBase(t, i, b); Lock l(g_lock); Context& c = ctx(); c.bound[t] = b; if (t == GL_UNIFORM_BUFFER) c.uniformBuffers[i] = { GLintptr(b), 0, 0 }; }
void hook_glBindBufferRange(GLenum t, GLuint i, GLuint b, GLintptr o, GLsizeiptr s) { next_glBindBufferRange(t, i, b, o, s); Lock l(g_lock); Context& c = ctx(); c.bound[t] = b; if (t == GL_UNIFORM_BUFFER) c.uniformBuffers[i] = { GLintptr(b), o, GLintptr(s) }; }
void hook_glBufferData(GLenum t, GLsizeiptr s, const void* d, GLenum u) { next_glBufferData(t, s, d, u); Lock l(g_lock); if (auto* b = boundBuffer(t); b && s >= 0) { if (d) b->data.assign(static_cast<const uint8_t*>(d), static_cast<const uint8_t*>(d) + s); else b->data.assign(size_t(s), 0); ++b->version; } }
void hook_glBufferSubData(GLenum t, GLintptr o, GLsizeiptr s, const void* d) { next_glBufferSubData(t, o, s, d); Lock l(g_lock); if (auto* b = boundBuffer(t); b && d && o >= 0 && s >= 0 && size_t(o + s) <= b->data.size()) { std::memcpy(b->data.data() + o, d, size_t(s)); ++b->version; } }
void hook_glCopyBufferSubData(GLenum rt, GLenum wt, GLintptr ro, GLintptr wo, GLsizeiptr s) {
  next_glCopyBufferSubData(rt, wt, ro, wo, s); Lock l(g_lock); auto *r = boundBuffer(rt), *w = boundBuffer(wt);
  if (r && w && ro >= 0 && wo >= 0 && s >= 0 && size_t(ro + s) <= r->data.size() && size_t(wo + s) <= w->data.size()) { std::memmove(w->data.data() + wo, r->data.data() + ro, size_t(s)); ++w->version; }
}
// Mapped memory may be write-only, so the game writes into our copy, and unmapping copies it to the driver's memory.
void* mapped(GLenum t, void* real, GLintptr o, GLsizeiptr s, GLbitfield a) {
  constexpr GLbitfield persistent = 0x0040;
  Lock l(g_lock); auto* b = boundBuffer(t);
  if (!real || !b || !(a & GL_MAP_WRITE_BIT) || (a & (GL_MAP_READ_BIT | persistent)) || size_t(o + s) > b->data.size()) return real;
  b->mapped = real; b->mapOffset = size_t(o); b->mapSize = size_t(s); b->access = a; return b->data.data() + o;
}
void* hook_glMapBufferRange(GLenum t, GLintptr o, GLsizeiptr s, GLbitfield a) { return mapped(t, next_glMapBufferRange(t, o, s, a), o, s, a); }
void* hook_glMapBufferOES(GLenum t, GLenum a) { void* real = next_glMapBufferOES(t, a); size_t size = 0; { Lock l(g_lock); if (auto* b = boundBuffer(t)) size = b->data.size(); } return mapped(t, real, 0, GLsizeiptr(size), GL_MAP_WRITE_BIT); }
void hook_glFlushMappedBufferRange(GLenum t, GLintptr o, GLsizeiptr s) { { Lock l(g_lock); if (auto* b = boundBuffer(t); b && b->mapped && o >= 0 && size_t(o + s) <= b->mapSize) std::memcpy(static_cast<uint8_t*>(b->mapped) + o, b->data.data() + b->mapOffset + o, size_t(s)); } next_glFlushMappedBufferRange(t, o, s); }
void unmapping(GLenum t) { Lock l(g_lock); if (auto* b = boundBuffer(t); b && b->mapped) { if (!(b->access & GL_MAP_FLUSH_EXPLICIT_BIT)) std::memcpy(b->mapped, b->data.data() + b->mapOffset, b->mapSize); b->mapped = nullptr; ++b->version; } }
GLboolean hook_glUnmapBuffer(GLenum t) { unmapping(t); return next_glUnmapBuffer(t); }
GLboolean hook_glUnmapBufferOES(GLenum t) { unmapping(t); return next_glUnmapBufferOES(t); }
void hook_glDeleteBuffers(GLsizei n, const GLuint* b) {
  next_glDeleteBuffers(n, b); Lock l(g_lock); Context& c = ctx();
  for (GLsizei i = 0; i < n; ++i) if (b[i]) { if (auto it = buffers().find(b[i]); it != buffers().end()) { uint32_t v = it->second.version + 1; it->second = {}; it->second.version = v; } for (auto& [t, id] : c.bound) if (id == b[i]) id = 0; Vao& v = c.vaos[c.vao]; if (v.elements == b[i]) v.elements = 0; }
}
void bindVao(GLuint a) { Lock l(g_lock); Context& c = ctx(); c.vao = a; c.vaos[a]; }
void hook_glBindVertexArray(GLuint a) { next_glBindVertexArray(a); bindVao(a); }
void hook_glBindVertexArrayOES(GLuint a) { next_glBindVertexArrayOES(a); bindVao(a); }
void hook_glDeleteVertexArrays(GLsizei n, const GLuint* a) { next_glDeleteVertexArrays(n, a); Lock l(g_lock); Context& c = ctx(); for (GLsizei i = 0; i < n; ++i) if (a[i]) { c.vaos.erase(a[i]); if (c.vao == a[i]) { c.vao = 0; c.vaos[0]; } } }
Attrib* attrib(GLuint i) { Context& c = ctx(); return i < kAttribs ? &c.vaos[c.vao].a[i] : nullptr; }
void hook_glEnableVertexAttribArray(GLuint i) { next_glEnableVertexAttribArray(i); Lock l(g_lock); if (auto* a = attrib(i)) a->on = true; }
void hook_glDisableVertexAttribArray(GLuint i) { next_glDisableVertexAttribArray(i); Lock l(g_lock); if (auto* a = attrib(i)) a->on = false; }
// OpenGL ES 3.1 describes the buffers and the format of an attribute apart from each other. The older call sets both.
void resolve(Vao& v) { for (Attrib& a : v.a) if (a.binding < kAttribs) { const VertexBinding& b = v.bindings[a.binding]; a.buffer = b.buffer; a.stride = b.stride; a.divisor = b.divisor; a.ptr = reinterpret_cast<const void*>(b.offset + GLintptr(a.relative)); } }
void setPointer(GLuint i, GLint n, GLenum t, GLboolean nm, bool integer, GLsizei s, const void* p) {
  auto* a = attrib(i); if (!a) return; VertexBinding& b = ctx().vaos[ctx().vao].bindings[i];
  a->size = n; a->type = t; a->norm = nm; a->integer = integer; a->relative = 0; a->binding = i; a->stride = b.stride = s ? s : GLsizei(attribBytes(*a)); a->ptr = p; b.offset = reinterpret_cast<GLintptr>(p); a->buffer = b.buffer = ctx().bound[GL_ARRAY_BUFFER]; a->divisor = b.divisor;
}
void hook_glVertexAttribPointer(GLuint i, GLint n, GLenum t, GLboolean nm, GLsizei s, const void* p) { next_glVertexAttribPointer(i, n, t, nm, s, p); Lock l(g_lock); setPointer(i, n, t, nm, false, s, p); }
void hook_glVertexAttribIPointer(GLuint i, GLint n, GLenum t, GLsizei s, const void* p) { next_glVertexAttribIPointer(i, n, t, s, p); Lock l(g_lock); setPointer(i, n, t, GL_FALSE, true, s, p); }
void hook_glVertexAttribDivisor(GLuint i, GLuint d) { next_glVertexAttribDivisor(i, d); Lock l(g_lock); if (auto* a = attrib(i)) { a->binding = i; Vao& v = ctx().vaos[ctx().vao]; v.bindings[i].divisor = d; resolve(v); } }
void setFormat(GLuint i, GLint n, GLenum t, GLboolean nm, bool integer, GLuint offset) { if (auto* a = attrib(i)) { a->size = n; a->type = t; a->norm = nm; a->integer = integer; a->relative = offset; resolve(ctx().vaos[ctx().vao]); } }
void hook_glVertexAttribFormat(GLuint i, GLint n, GLenum t, GLboolean nm, GLuint o) { next_glVertexAttribFormat(i, n, t, nm, o); Lock l(g_lock); setFormat(i, n, t, nm, false, o); }
void hook_glVertexAttribIFormat(GLuint i, GLint n, GLenum t, GLuint o) { next_glVertexAttribIFormat(i, n, t, o); Lock l(g_lock); setFormat(i, n, t, GL_FALSE, true, o); }
void hook_glVertexAttribBinding(GLuint i, GLuint b) { next_glVertexAttribBinding(i, b); Lock l(g_lock); if (auto* a = attrib(i); a && b < kAttribs) { a->binding = b; resolve(ctx().vaos[ctx().vao]); } }
void hook_glBindVertexBuffer(GLuint b, GLuint buffer, GLintptr o, GLsizei s) { next_glBindVertexBuffer(b, buffer, o, s); Lock l(g_lock); if (b < kAttribs) { Vao& v = ctx().vaos[ctx().vao]; v.bindings[b].buffer = buffer; v.bindings[b].offset = o; v.bindings[b].stride = s; resolve(v); } }
void hook_glVertexBindingDivisor(GLuint b, GLuint d) { next_glVertexBindingDivisor(b, d); Lock l(g_lock); if (b < kAttribs) { Vao& v = ctx().vaos[ctx().vao]; v.bindings[b].divisor = d; resolve(v); } }
void hook_glVertexAttrib4f(GLuint i, GLfloat x, GLfloat y, GLfloat z, GLfloat w) { next_glVertexAttrib4f(i, x, y, z, w); Lock l(g_lock); if (i < kAttribs) { float* c = ctx().current[i]; c[0] = x; c[1] = y; c[2] = z; c[3] = w; } }
void hook_glVertexAttrib4fv(GLuint i, const GLfloat* v) { next_glVertexAttrib4fv(i, v); Lock l(g_lock); if (i < kAttribs) std::memcpy(ctx().current[i], v, 16); }

void hook_glShaderSource(GLuint s, GLsizei n, const GLchar* const* src, const GLint* len) {
  next_glShaderSource(s, n, src, len); std::string text;
  for (GLsizei i = 0; i < n; ++i) text.append(src[i], len && len[i] >= 0 ? size_t(len[i]) : std::strlen(src[i]));
  Lock l(g_lock); sources()[s] = std::move(text);
}
void hook_glAttachShader(GLuint p, GLuint s) { next_glAttachShader(p, s); Lock l(g_lock); programs()[p].shaders.push_back(s); }
void hook_glTransformFeedbackVaryings(GLuint p, GLsizei n, const GLchar* const* v, GLenum m) { next_glTransformFeedbackVaryings(p, n, v, m); Lock l(g_lock); programs()[p].appFeedback = n > 0; }
void hook_glLinkProgram(GLuint id) {
  next_glLinkProgram(id); Lock l(g_lock); Program& p = programs()[id]; p.capture = false; reflect(id, p);
  if (p.linked && ((p.skinned && g_config.captureSkinned) || g_config.projectedVertices) && !p.appFeedback && ctx().version >= 3) { // relink so gl_Position can be read back
    const char* out = "gl_Position"; next_glTransformFeedbackVaryings(id, 1, &out, GL_INTERLEAVED_ATTRIBS); next_glLinkProgram(id);
    GLint ok = 0; GLR(glGetProgramiv)(id, GL_LINK_STATUS, &ok);
    if (ok) p.capture = true; else { next_glTransformFeedbackVaryings(id, 0, nullptr, GL_INTERLEAVED_ATTRIBS); next_glLinkProgram(id); }
    reflect(id, p);
  }
}
void hook_glProgramBinary(GLuint p, GLenum f, const void* b, GLsizei n) { next_glProgramBinary(p, f, b, n); Lock l(g_lock); reflect(p, programs()[p]); }
void hook_glUseProgram(GLuint p) { next_glUseProgram(p); Lock l(g_lock); ctx().program = p; }
void hook_glDeleteProgram(GLuint p) { next_glDeleteProgram(p); Lock l(g_lock); if (ctx().program != p) programs().erase(p); }
void hook_glUniformBlockBinding(GLuint p, GLuint i, GLuint b) { next_glUniformBlockBinding(p, i, b); Lock l(g_lock); auto& v = programs()[p].blockBinding; if (i < v.size()) v[i] = b; }

void storeUniform(GLuint program, GLint location, GLsizei n, const float* v, int components, bool transpose = false) {
  if (location < 0 || !v) return;
  Lock l(g_lock); auto it = programs().find(program); if (it == programs().end()) return;
  auto loc = it->second.locations.find(location); if (loc == it->second.locations.end()) return;
  Uniform& u = it->second.uniforms[size_t(loc->second.first)]; const size_t slot = components == 16 ? 16 : 4;
  for (GLsizei i = 0; i < n; ++i) { size_t at = size_t(loc->second.second + i) * slot; if (at + slot > u.value.size()) break; for (int k = 0; k < components; ++k) u.value[at + size_t(k)] = v[i * components + (transpose ? k % 4 * 4 + k / 4 : k)]; }
}
void storeSampler(GLint location, GLint v) { Lock l(g_lock); auto it = programs().find(ctx().program); if (it == programs().end()) return; auto loc = it->second.locations.find(location); if (loc != it->second.locations.end() && loc->second.second == 0) it->second.units[loc->second.first] = v; }
GLuint currentProgram() { return ctx().program; }
void hook_glProgramUniform1i(GLuint p, GLint l, GLint v) { next_glProgramUniform1i(p, l, v); Lock k(g_lock); auto it = programs().find(p); if (it == programs().end()) return; auto loc = it->second.locations.find(l); if (loc != it->second.locations.end() && loc->second.second == 0) it->second.units[loc->second.first] = v; }
void hook_glUniform1i(GLint l, GLint v) { next_glUniform1i(l, v); storeSampler(l, v); }
void hook_glUniform1iv(GLint l, GLsizei n, const GLint* v) { next_glUniform1iv(l, n, v); if (n > 0 && v) storeSampler(l, v[0]); }
void hook_glUniform3f(GLint l, GLfloat x, GLfloat y, GLfloat z) { next_glUniform3f(l, x, y, z); const float v[3] = { x, y, z }; storeUniform(currentProgram(), l, 1, v, 3); }
void hook_glUniform3fv(GLint l, GLsizei n, const GLfloat* v) { next_glUniform3fv(l, n, v); storeUniform(currentProgram(), l, n, v, 3); }
void hook_glUniform4f(GLint l, GLfloat x, GLfloat y, GLfloat z, GLfloat w) { next_glUniform4f(l, x, y, z, w); const float v[4] = { x, y, z, w }; storeUniform(currentProgram(), l, 1, v, 4); }
void hook_glUniform4fv(GLint l, GLsizei n, const GLfloat* v) { next_glUniform4fv(l, n, v); storeUniform(currentProgram(), l, n, v, 4); }
void hook_glUniformMatrix4fv(GLint l, GLsizei n, GLboolean t, const GLfloat* v) { next_glUniformMatrix4fv(l, n, t, v); storeUniform(currentProgram(), l, n, v, 16, t); }
void hook_glProgramUniform4fv(GLuint p, GLint l, GLsizei n, const GLfloat* v) { next_glProgramUniform4fv(p, l, n, v); storeUniform(p, l, n, v, 4); }
void hook_glProgramUniformMatrix4fv(GLuint p, GLint l, GLsizei n, GLboolean t, const GLfloat* v) { next_glProgramUniformMatrix4fv(p, l, n, t, v); storeUniform(p, l, n, v, 16, t); }

void hook_glActiveTexture(GLenum t) { next_glActiveTexture(t); Lock l(g_lock); ctx().unit = t - GL_TEXTURE0; }
GLuint* boundTexture(GLenum target) { Context& c = ctx(); return c.unit >= kUnits ? nullptr : target == GL_TEXTURE_2D ? &c.tex2D[c.unit] : target == GL_TEXTURE_2D_ARRAY ? &c.texArray[c.unit] : nullptr; }
TextureObj* currentTexture(GLenum target) { GLuint* id = boundTexture(target); return id && *id ? &allTextures()[*id] : nullptr; }
void hook_glBindTexture(GLenum t, GLuint x) { next_glBindTexture(t, x); Lock l(g_lock); if (GLuint* id = boundTexture(t)) { *id = x; if (x) allTextures()[x].target = t; } }
void setSampling(Sampling& s, GLenum name, GLint v) { if (name == GL_TEXTURE_MAG_FILTER) s.nearest = v == GL_NEAREST; else if (name == GL_TEXTURE_WRAP_S) s.clampU = v == GL_CLAMP_TO_EDGE; else if (name == GL_TEXTURE_WRAP_T) s.clampV = v == GL_CLAMP_TO_EDGE; }
void texParameter(GLenum t, GLenum n, GLint v) { Lock l(g_lock); if (auto* o = currentTexture(t)) setSampling(o->sampling, n, v); }
void hook_glTexParameteri(GLenum t, GLenum n, GLint v) { next_glTexParameteri(t, n, v); texParameter(t, n, v); }
void hook_glTexParameterf(GLenum t, GLenum n, GLfloat v) { next_glTexParameterf(t, n, v); texParameter(t, n, GLint(v)); }
void hook_glTexParameteriv(GLenum t, GLenum n, const GLint* v) { next_glTexParameteriv(t, n, v); if (v) texParameter(t, n, v[0]); }
void hook_glBindSampler(GLuint u, GLuint s) { next_glBindSampler(u, s); Lock l(g_lock); if (u < kUnits) ctx().sampler[u] = s; }
void hook_glSamplerParameteri(GLuint s, GLenum n, GLint v) { next_glSamplerParameteri(s, n, v); Lock l(g_lock); setSampling(ctx().objects->samplers[s], n, v); }
void hook_glDeleteTextures(GLsizei n, const GLuint* t) { next_glDeleteTextures(n, t); Lock l(g_lock); Context& c = ctx(); for (GLsizei i = 0; i < n; ++i) if (t[i]) { allTextures().erase(t[i]); for (GLuint& b : c.tex2D) if (b == t[i]) b = 0; for (GLuint& b : c.texArray) if (b == t[i]) b = 0; } }

size_t pixelBytes(GLenum f, GLenum t) {
  int n = 4; switch (f) { case GL_RED: case GL_ALPHA: case GL_LUMINANCE: case GL_DEPTH_COMPONENT: n = 1; break; case GL_RG: case GL_LUMINANCE_ALPHA: n = 2; break; case GL_RGB: n = 3; break; default: break; }
  switch (t) { case GL_UNSIGNED_SHORT_5_6_5: case GL_UNSIGNED_SHORT_4_4_4_4: case GL_UNSIGNED_SHORT_5_5_5_1: return 2; case GL_UNSIGNED_INT_2_10_10_10_REV: case GL_UNSIGNED_INT_10F_11F_11F_REV: case GL_UNSIGNED_INT_5_9_9_9_REV: case GL_UNSIGNED_INT_24_8: return 4; default: return size_t(n) * typeSize(t); }
}
// How one upload lies in the game's memory.
struct Upload { GLint x = 0, y = 0; GLsizei w = 0, h = 0, layers = 1; GLenum format = 0, type = 0; size_t row = 0, line = 0, skip = 0, bytes = 0; }; // format 0: compressed blocks
Upload pixelUpload(GLint x, GLint y, GLsizei w, GLsizei h, GLenum f, GLenum ty, GLsizei layers = 1) {
  Upload u; u.x = x; u.y = y; u.w = w; u.h = h; u.layers = layers; u.format = f; u.type = ty; if (w < 1 || h < 1 || layers < 1) return u;
  GLint align = 4, row = 0, rows = 0, skipRows = 0, skipPixels = 0, skipLayers = 0; auto get = GLR(glGetIntegerv); get(GL_UNPACK_ALIGNMENT, &align);
  if (ctx().version >= 3) { get(GL_UNPACK_ROW_LENGTH, &row); get(GL_UNPACK_SKIP_ROWS, &skipRows); get(GL_UNPACK_SKIP_PIXELS, &skipPixels); if (layers > 1) { get(GL_UNPACK_IMAGE_HEIGHT, &rows); get(GL_UNPACK_SKIP_IMAGES, &skipLayers); } }
  if (rows > h || skipLayers) return u;                               // rare, and the layers would not be where they are expected
  const size_t pixel = pixelBytes(f, ty); u.row = size_t(w) * pixel; u.line = (size_t(row > 0 ? row : w) * pixel + size_t(align) - 1) / size_t(align) * size_t(align);
  u.skip = size_t(skipRows) * u.line + size_t(skipPixels) * pixel; u.bytes = u.skip + u.line * (size_t(h) * size_t(layers) - 1) + u.row; return u;
}
Upload blockUpload(GLint x, GLint y, GLsizei w, GLsizei h, GLsizei size, GLsizei layers = 1) { Upload u; u.x = x; u.y = y; u.w = w; u.h = h; u.layers = layers; u.bytes = size_t(std::max(size, 0)); return u; }

// Remix names a texture by the XXH3 hash of its largest level, as Direct3D 9 has it in memory: rows in steps of four bytes, blue first.
// The same picture gets the same name here, so that a list of textures can be shared with the desktop.
uint64_t textureName(const Upload& u, const uint8_t* p, uint64_t seed) {
  if (!u.format) return XXH3_64bits_withSeed(p, u.bytes / size_t(u.layers), seed);
  const bool bytes = u.type == GL_UNSIGNED_BYTE, rgba = bytes && (u.format == GL_RGBA || u.format == GL_RGBA_INTEGER), rgb = bytes && u.format == GL_RGB, s4444 = u.type == GL_UNSIGNED_SHORT_4_4_4_4, s5551 = u.type == GL_UNSIGNED_SHORT_5_5_5_1;
  const size_t row = rgb ? size_t(u.w) * 4 : u.row, line = (row + 3) & ~size_t(3); std::vector<uint8_t> out(line * size_t(u.h), 0);
  for (size_t y = 0; y < size_t(u.h); ++y) {
    const uint8_t* from = p + y * u.line; uint8_t* to = out.data() + y * line;
    if (rgba) for (size_t x = 0; x < row; x += 4) { to[x] = from[x + 2]; to[x + 1] = from[x + 1]; to[x + 2] = from[x]; to[x + 3] = from[x + 3]; }
    else if (rgb) for (size_t x = 0; x < size_t(u.w); ++x) { to[x * 4] = from[x * 3 + 2]; to[x * 4 + 1] = from[x * 3 + 1]; to[x * 4 + 2] = from[x * 3]; to[x * 4 + 3] = 255; }
    else if (s4444 || s5551) for (size_t x = 0; x < row; x += 2) { uint16_t v; std::memcpy(&v, from + x, 2); const int n = s5551 ? 1 : 4; v = uint16_t(v >> n | v << (16 - n)); std::memcpy(to + x, &v, 2); } // alpha comes first there
    else std::memcpy(to, from, row);
  }
  return XXH3_64bits_withSeed(out.data(), out.size(), seed);
}
// A texture that arrives in pieces is named by all of them, in their order.
void touchTexture(GLenum target, GLint level, const void* p, const Upload& u, GLint firstLayer = 0) {
  Context& c = ctx(); TextureObj* t = level == 0 ? currentTexture(target) : nullptr; if (!t || !u.bytes || u.layers < 1 || firstLayer < 0) return;
  if (GLuint unpack = c.version >= 3 ? c.bound[GL_PIXEL_UNPACK_BUFFER] : 0) { auto& b = buffers()[unpack]; size_t at = reinterpret_cast<size_t>(p); if (at + u.bytes > b.data.size()) { t->renderedFrame = std::max<uint64_t>(g_frame, 1); return; } p = b.data.data() + at; }
  else if (!p) return;
  const size_t each = u.format ? u.line * size_t(u.h) : u.bytes / size_t(u.layers); const bool whole = !u.x && !u.y && uint32_t(u.w) == t->width && uint32_t(u.h) == t->height; t->renderedFrame = 0;
  for (GLsizei i = 0; i < u.layers && size_t(firstLayer + i) < t->layers.size(); ++i) {
    auto& l = t->layers[size_t(firstLayer + i)]; const GLint at[4] = { u.x, u.y, u.w, u.h };
    l.hash = textureName(u, static_cast<const uint8_t*>(p) + u.skip + size_t(i) * each, whole ? 0 : hashBytes(at, sizeof(at), l.hash)); l.failed = false;
  }
}
void defineTexture(GLenum target, GLint level, GLenum internal, GLsizei w, GLsizei h, GLsizei layers = 1) {
  TextureObj* t = level == 0 ? currentTexture(target) : nullptr; if (!t) return;
  t->width = uint32_t(w); t->height = uint32_t(h); t->internal = internal; t->renderedFrame = 0; t->target = target; t->layers.resize(size_t(std::clamp(layers, 1, 4096))); for (auto& l : t->layers) { l.hash = 0; l.failed = false; }
}
// The game filled the texture on the GPU, so there are no bytes to name it by.
void filledOnGpu(GLuint id) { if (auto t = allTextures().find(id); id && t != allTextures().end()) t->second.renderedFrame = std::max<uint64_t>(g_frame, 1); }
void hook_glTexImage2D(GLenum t, GLint l, GLint i, GLsizei w, GLsizei h, GLint b, GLenum f, GLenum ty, const void* p) { next_glTexImage2D(t, l, i, w, h, b, f, ty, p); Lock k(g_lock); defineTexture(t, l, GLenum(i), w, h); touchTexture(t, l, p, pixelUpload(0, 0, w, h, f, ty)); }
void hook_glTexSubImage2D(GLenum t, GLint l, GLint x, GLint y, GLsizei w, GLsizei h, GLenum f, GLenum ty, const void* p) { next_glTexSubImage2D(t, l, x, y, w, h, f, ty, p); Lock k(g_lock); touchTexture(t, l, p, pixelUpload(x, y, w, h, f, ty)); }
void hook_glTexStorage2D(GLenum t, GLsizei l, GLenum i, GLsizei w, GLsizei h) { next_glTexStorage2D(t, l, i, w, h); Lock k(g_lock); defineTexture(t, 0, i, w, h); }
void hook_glCompressedTexImage2D(GLenum t, GLint l, GLenum i, GLsizei w, GLsizei h, GLint b, GLsizei s, const void* p) { next_glCompressedTexImage2D(t, l, i, w, h, b, s, p); Lock k(g_lock); defineTexture(t, l, i, w, h); touchTexture(t, l, p, blockUpload(0, 0, w, h, s)); }
void hook_glCompressedTexSubImage2D(GLenum t, GLint l, GLint x, GLint y, GLsizei w, GLsizei h, GLenum f, GLsizei s, const void* p) { next_glCompressedTexSubImage2D(t, l, x, y, w, h, f, s, p); Lock k(g_lock); touchTexture(t, l, p, blockUpload(x, y, w, h, s)); }
void hook_glTexImage3D(GLenum t, GLint l, GLint i, GLsizei w, GLsizei h, GLsizei d, GLint b, GLenum f, GLenum ty, const void* p) { next_glTexImage3D(t, l, i, w, h, d, b, f, ty, p); Lock k(g_lock); if (t != GL_TEXTURE_2D_ARRAY) return; defineTexture(t, l, GLenum(i), w, h, d); touchTexture(t, l, p, pixelUpload(0, 0, w, h, f, ty, d)); }
void hook_glTexSubImage3D(GLenum t, GLint l, GLint x, GLint y, GLint z, GLsizei w, GLsizei h, GLsizei d, GLenum f, GLenum ty, const void* p) { next_glTexSubImage3D(t, l, x, y, z, w, h, d, f, ty, p); Lock k(g_lock); if (t == GL_TEXTURE_2D_ARRAY) touchTexture(t, l, p, pixelUpload(x, y, w, h, f, ty, d), z); }
void hook_glTexStorage3D(GLenum t, GLsizei l, GLenum i, GLsizei w, GLsizei h, GLsizei d) { next_glTexStorage3D(t, l, i, w, h, d); Lock k(g_lock); if (t == GL_TEXTURE_2D_ARRAY) defineTexture(t, 0, i, w, h, d); }
void hook_glCompressedTexImage3D(GLenum t, GLint l, GLenum i, GLsizei w, GLsizei h, GLsizei d, GLint b, GLsizei s, const void* p) { next_glCompressedTexImage3D(t, l, i, w, h, d, b, s, p); Lock k(g_lock); if (t != GL_TEXTURE_2D_ARRAY) return; defineTexture(t, l, i, w, h, d); touchTexture(t, l, p, blockUpload(0, 0, w, h, s, d)); }
void hook_glCompressedTexSubImage3D(GLenum t, GLint l, GLint x, GLint y, GLint z, GLsizei w, GLsizei h, GLsizei d, GLenum f, GLsizei s, const void* p) { next_glCompressedTexSubImage3D(t, l, x, y, z, w, h, d, f, s, p); Lock k(g_lock); if (t == GL_TEXTURE_2D_ARRAY) touchTexture(t, l, p, blockUpload(x, y, w, h, s, d), z); }
void hook_glCopyTexImage2D(GLenum t, GLint l, GLenum i, GLint x, GLint y, GLsizei w, GLsizei h, GLint b) { next_glCopyTexImage2D(t, l, i, x, y, w, h, b); Lock k(g_lock); defineTexture(t, l, i, w, h); if (GLuint* id = l == 0 ? boundTexture(t) : nullptr) filledOnGpu(*id); }
void hook_glCopyTexSubImage2D(GLenum t, GLint l, GLint xo, GLint yo, GLint x, GLint y, GLsizei w, GLsizei h) { next_glCopyTexSubImage2D(t, l, xo, yo, x, y, w, h); Lock k(g_lock); if (GLuint* id = l == 0 ? boundTexture(t) : nullptr) filledOnGpu(*id); }
void hook_glCopyImageSubData(GLuint s, GLenum st, GLint sl, GLint sx, GLint sy, GLint sz, GLuint n, GLenum nt, GLint nl, GLint nx, GLint ny, GLint nz, GLsizei w, GLsizei h, GLsizei d) { next_glCopyImageSubData(s, st, sl, sx, sy, sz, n, nt, nl, nx, ny, nz, w, h, d); Lock k(g_lock); if (nl == 0 && nt != GL_RENDERBUFFER) filledOnGpu(n); }
void hook_glEGLImageTargetTexture2DOES(GLenum t, void* image) {
  next_glEGLImageTargetTexture2DOES(t, image); GLint w = 0, h = 0; static const auto size = GLR(glGetTexLevelParameteriv);
  if (t == GL_TEXTURE_2D && size) { size(t, 0, GL_TEXTURE_WIDTH, &w); size(t, 0, GL_TEXTURE_HEIGHT, &h); }
  Lock k(g_lock); if (w > 0 && h > 0) { defineTexture(t, 0, GL_RGBA8, w, h); if (GLuint* id = boundTexture(t)) filledOnGpu(*id); }
}

void hook_glBindFramebuffer(GLenum t, GLuint f) { next_glBindFramebuffer(t, f); Lock l(g_lock); Context& c = ctx(); if (t != GL_READ_FRAMEBUFFER) c.drawFbo = f; if (t != GL_DRAW_FRAMEBUFFER) c.readFbo = f; }
void hook_glDeleteFramebuffers(GLsizei n, const GLuint* f) { next_glDeleteFramebuffers(n, f); Lock l(g_lock); Context& c = ctx(); for (GLsizei i = 0; i < n; ++i) if (f[i]) { c.fbos.erase(f[i]); if (c.drawFbo == f[i]) c.drawFbo = 0; if (c.readFbo == f[i]) c.readFbo = 0; } }
void attach(GLenum t, GLenum a, bool on, GLuint texture) { Lock l(g_lock); Context& c = ctx(); if (a == GL_COLOR_ATTACHMENT0) c.fbos[t == GL_READ_FRAMEBUFFER ? c.readFbo : c.drawFbo] = { on, texture }; }
void hook_glFramebufferTexture2D(GLenum t, GLenum a, GLenum tt, GLuint x, GLint lv) { next_glFramebufferTexture2D(t, a, tt, x, lv); attach(t, a, x != 0, tt == GL_TEXTURE_2D ? x : 0); }
void hook_glFramebufferRenderbuffer(GLenum t, GLenum a, GLenum rt, GLuint r) { next_glFramebufferRenderbuffer(t, a, rt, r); attach(t, a, r != 0, 0); }
void hook_glClear(GLbitfield m) { next_glClear(m); Lock l(g_lock); Context& c = ctx(); if ((m & GL_COLOR_BUFFER_BIT) && c.drawFbo) if (auto f = c.fbos.find(c.drawFbo); f != c.fbos.end()) filledOnGpu(f->second.texture); if ((m & GL_DEPTH_BUFFER_BIT) && !(m & GL_COLOR_BUFFER_BIT) && c.objects == g_scene && !g_records.empty()) { if (!c.front) g_beforeClear = g_records.size(); c.front = true; c.clearedFbo = c.drawFbo; } }
void hook_glViewport(GLint x, GLint y, GLsizei w, GLsizei h) { next_glViewport(x, y, w, h); Lock l(g_lock); Context& c = ctx(); c.viewport[0] = x; c.viewport[1] = y; c.viewport[2] = w; c.viewport[3] = h; }
void setCap(GLenum cap, bool on) { Lock l(g_lock); Context& c = ctx(); if (cap == GL_BLEND) c.blend = on; else if (cap == GL_DEPTH_TEST) c.depthTest = on; else if (cap == GL_CULL_FACE) c.cull = on; }
void hook_glEnable(GLenum c) { next_glEnable(c); setCap(c, true); }
void hook_glDisable(GLenum c) { next_glDisable(c); setCap(c, false); }
void hook_glBlendFunc(GLenum s, GLenum d) { next_glBlendFunc(s, d); Lock l(g_lock); ctx().src = s; ctx().dst = d; }
void hook_glBlendFuncSeparate(GLenum s, GLenum d, GLenum sa, GLenum da) { next_glBlendFuncSeparate(s, d, sa, da); Lock l(g_lock); ctx().src = s; ctx().dst = d; }
void hook_glCullFace(GLenum m) { next_glCullFace(m); Lock l(g_lock); ctx().cullFace = m; }
void hook_glFrontFace(GLenum m) { next_glFrontFace(m); Lock l(g_lock); ctx().frontFace = m; }
void hook_glDepthMask(GLboolean f) { next_glDepthMask(f); Lock l(g_lock); ctx().depthMask = f; }
void hook_glColorMask(GLboolean r, GLboolean g, GLboolean b, GLboolean a) { next_glColorMask(r, g, b, a); Lock l(g_lock); ctx().colorMask = r || g || b; }

void hook_glDrawArrays(GLenum m, GLint f, GLsizei n) { if (onDraw({ m, n, f, 0, nullptr, 0, 1 })) next_glDrawArrays(m, f, n); }
void hook_glDrawElements(GLenum m, GLsizei n, GLenum t, const void* i) { if (onDraw({ m, n, 0, t, i, 0, 1 })) next_glDrawElements(m, n, t, i); }
void hook_glDrawRangeElements(GLenum m, GLuint s, GLuint e, GLsizei n, GLenum t, const void* i) { if (onDraw({ m, n, 0, t, i, 0, 1 })) next_glDrawRangeElements(m, s, e, n, t, i); }
void hook_glDrawElementsBaseVertex(GLenum m, GLsizei n, GLenum t, const void* i, GLint b) { if (onDraw({ m, n, 0, t, i, b, 1 })) next_glDrawElementsBaseVertex(m, n, t, i, b); }
void hook_glDrawArraysInstanced(GLenum m, GLint f, GLsizei n, GLsizei c) { if (onDraw({ m, n, f, 0, nullptr, 0, c })) next_glDrawArraysInstanced(m, f, n, c); }
void hook_glDrawElementsInstanced(GLenum m, GLsizei n, GLenum t, const void* i, GLsizei c) { if (onDraw({ m, n, 0, t, i, 0, c })) next_glDrawElementsInstanced(m, n, t, i, c); }

} // namespace

// ---------------------------------------------------------------- Vulkan games

namespace rpm::mirror {

bool start() {
  static void* const egl = [] { void* p = dlopen("libEGL.so", RTLD_NOW); return p ? p : dlopen("libEGL.so.1", RTLD_NOW); }();
  // The public functions, so that Android puts the wrapper's own layer in front of them.
  auto of = [](const char* name) { void* p = dlsym(RTLD_DEFAULT, name); return p ? p : egl ? dlsym(egl, name) : nullptr; };
#define RPM_EGL(name) auto* const name##_ = reinterpret_cast<decltype(&::name)>(of(#name))
  RPM_EGL(eglGetDisplay); RPM_EGL(eglInitialize); RPM_EGL(eglChooseConfig); RPM_EGL(eglCreateContext); RPM_EGL(eglCreatePbufferSurface); RPM_EGL(eglMakeCurrent); RPM_EGL(eglBindAPI);
#undef RPM_EGL
  if (!eglGetDisplay_ || !eglInitialize_ || !eglChooseConfig_ || !eglCreateContext_ || !eglCreatePbufferSurface_ || !eglMakeCurrent_ || !eglBindAPI_) { logf("Vulkan: there is no EGL to read the game with"); return false; }
  const EGLDisplay d = eglGetDisplay_(EGL_DEFAULT_DISPLAY); EGLConfig config = nullptr; EGLint n = 0;
  const EGLint want[] = { EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT, EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_NONE }, version[] = { EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE }, small[] = { EGL_WIDTH, 16, EGL_HEIGHT, 16, EGL_NONE };
  if (!eglInitialize_(d, nullptr, nullptr) || !eglBindAPI_(EGL_OPENGL_ES_API) || !eglChooseConfig_(d, want, &config, 1, &n) || n < 1) { logf("Vulkan: EGL has no OpenGL ES 3"); return false; }
  const EGLContext context = eglCreateContext_(d, config, EGL_NO_CONTEXT, version); const EGLSurface surface = eglCreatePbufferSurface_(d, config, small);
  if (context == EGL_NO_CONTEXT || !eglMakeCurrent_(d, surface, surface, context)) { logf("Vulkan: no OpenGL ES context to read the game with"); return false; }
  rpm::detailWithoutPicture();
  Lock l(g_lock);
  if (!g_resolve) g_resolve = [](void*, const char* name) -> void* {
    static void* const libraries[] = { egl, [] { void* p = dlopen("libGLESv3.so", RTLD_NOW); return p ? p : dlopen("libGLESv2.so.2", RTLD_NOW); }() };
    for (void* library : libraries) if (void* p = library ? dlsym(library, name) : nullptr) return p;
    static auto more = reinterpret_cast<void* (*)(const char*)>(dlsym(egl, "eglGetProcAddress")); return more ? more(name) : nullptr;
  };
  for (const RemixHook& h : kHooks) if (!*h.next) *h.next = reinterpret_cast<RemixProc>(driverFunction(h.name));
  t_ctx = &g_contexts[context]; g_mirror.on = true; loadConfig(); ctx();
  logf("Vulkan: reading the game through %s", reinterpret_cast<const char*>(GLR(glGetString)(GL_RENDERER)));
  return true;
}

uint32_t makeProgram(const std::string& vertex, const std::string& fragment, std::string& problem) {
  Lock l(g_lock); const GLuint id = GLR(glCreateProgram)(); GLint ok = 0; char log[600] = {};
  for (auto [kind, text] : { std::pair{ GL_VERTEX_SHADER, &vertex }, { GL_FRAGMENT_SHADER, &fragment } }) {
    const GLuint s = GLR(glCreateShader)(GLenum(kind)); const char* p = text->c_str(); hook_glShaderSource(s, 1, &p, nullptr); GLR(glCompileShader)(s); GLR(glGetShaderiv)(s, GL_COMPILE_STATUS, &ok);
    if (!ok) { GLR(glGetShaderInfoLog)(s, sizeof(log), nullptr, log); problem = log; GLR(glDeleteProgram)(id); return 0; }
    hook_glAttachShader(id, s);
  }
  const bool skinned = g_config.captureSkinned; g_config.captureSkinned = false; hook_glLinkProgram(id); g_config.captureSkinned = skinned;
  GLR(glGetProgramiv)(id, GL_LINK_STATUS, &ok); if (!ok) { GLR(glGetProgramInfoLog)(id, sizeof(log), nullptr, log); problem = log; hook_glDeleteProgram(id); return 0; }
  return id;
}
void deleteProgram(uint32_t id) { hook_glDeleteProgram(id); }

uint32_t makeTexture(uint32_t format, uint32_t width, uint32_t height, uint32_t layers) {
  Lock l(g_lock); GLuint id = 0; GLR(glGenTextures)(1, &id); const GLenum target = layers > 1 ? GL_TEXTURE_2D_ARRAY : GL_TEXTURE_2D; while (GLR(glGetError)() != GL_NO_ERROR) {}
  hook_glActiveTexture(GL_TEXTURE0); hook_glBindTexture(target, id);
  if (layers > 1) hook_glTexStorage3D(target, 1, format, GLsizei(width), GLsizei(height), GLsizei(layers)); else hook_glTexStorage2D(target, 1, format, GLsizei(width), GLsizei(height));
  if (GLR(glGetError)() != GL_NO_ERROR) { deleteTexture(id); return 0; }
  return id;
}
void fillTexture(uint32_t id, uint32_t layer, int x, int y, int width, int height, uint32_t format, uint32_t type, int rowLength, size_t size, const void* pixels) {
  Lock l(g_lock); auto t = allTextures().find(id); if (t == allTextures().end()) return; const GLenum target = t->second.target; const GLint z = GLint(layer);
  hook_glActiveTexture(GL_TEXTURE0); hook_glBindTexture(target, id); hook_glBindBuffer(GL_PIXEL_UNPACK_BUFFER, 0); GLR(glPixelStorei)(GL_UNPACK_ALIGNMENT, 1); GLR(glPixelStorei)(GL_UNPACK_ROW_LENGTH, type ? rowLength : 0);
  if (target == GL_TEXTURE_2D_ARRAY) { if (type) hook_glTexSubImage3D(target, 0, x, y, z, width, height, 1, format, type, pixels); else hook_glCompressedTexSubImage3D(target, 0, x, y, z, width, height, 1, format, GLsizei(size), pixels); }
  else if (type) hook_glTexSubImage2D(target, 0, x, y, width, height, format, type, pixels); else hook_glCompressedTexSubImage2D(target, 0, x, y, width, height, format, GLsizei(size), pixels);
  GLR(glPixelStorei)(GL_UNPACK_ROW_LENGTH, 0); GLR(glPixelStorei)(GL_UNPACK_ALIGNMENT, 4);
}
void drawnInto(uint32_t texture) { Lock l(g_lock); filledOnGpu(texture); }
void deleteTexture(uint32_t id) { hook_glDeleteTextures(1, &id); }

void setBuffer(uint32_t id, const uint8_t* bytes, size_t size, uint32_t version) { Lock l(g_lock); BufferObj& b = buffers()[id]; b.data.look(bytes, size); b.version = version; }
void deleteBuffer(uint32_t id) { Lock l(g_lock); buffers().erase(id); }
void depthCleared(uint32_t target) { Lock l(g_lock); Context& c = ctx(); if (!g_records.empty() && !g_injected) { if (!c.front) g_beforeClear = g_records.size(); c.front = true; c.clearedFbo = target; } }
void size(int width, int height) { Lock l(g_lock); g_mirror.width = width; g_mirror.height = height; }
bool pictureInScene() { Lock l(g_lock); return g_config.pictureInScene; }
bool wantsPicture() { Lock l(g_lock); return g_state == kRunning && g_havePicture && g_config.rayTracing && (g_traced || g_kept); }

Seen draw(const Draw& d) {
  Lock l(g_lock); Context& c = ctx(); constexpr GLuint kSamplers = 1u << 20; g_mirror.seen = Seen::kUnknown;
  c.program = d.program; c.vao = 0; Vao& v = c.vaos[0]; v = Vao(); v.elements = d.indexBuffer;
  for (const Attribute& a : d.attributes) if (a.location >= 0 && a.location < int(kAttribs)) {
    Attrib& to = v.a[a.location]; to.on = true; to.buffer = a.buffer; to.size = a.size; to.type = a.type; to.norm = a.normalized; to.integer = a.integer; to.stride = GLsizei(a.stride); to.divisor = a.divisor; to.ptr = reinterpret_cast<const void*>(a.offset);
  }
  for (const Block& b : d.blocks) c.uniformBuffers[b.slot] = { GLintptr(b.buffer), GLintptr(b.offset), GLintptr(b.size) };
  for (const Texture& t : d.textures) if (t.slot < kUnits) { (t.array ? c.texArray : c.tex2D)[t.slot] = t.id; c.sampler[t.slot] = kSamplers + t.slot; Sampling& s = c.objects->samplers[kSamplers + t.slot]; s.nearest = t.nearest; s.clampU = t.clampU; s.clampV = t.clampV; }
  c.blend = d.blend; c.src = d.src; c.dst = d.dst; c.depthTest = d.depthTest; c.depthMask = d.depthWrite; c.cull = d.cull; c.cullFace = d.cullFace; c.frontFace = d.frontFace; c.colorMask = d.colorWrite;
  c.drawFbo = d.target; if (d.target) c.fbos[d.target] = { d.hasColor, d.targetTexture };
  std::copy(d.viewport, d.viewport + 4, c.viewport); g_mirror.flipped = d.flipped; g_mirror.reversedDepth = d.reversedDepth;
  onDraw({ d.mode, d.count, d.first, d.indexType, reinterpret_cast<const void*>(d.indexOffset), d.baseVertex, d.instances });
  return g_mirror.seen;
}

void endFrame(int width, int height, int turn, Menu& menu) {
  Lock l(g_lock); size(width, height); menu = {}; Context& c = ctx(); g_mirror.turn = turn; if (turn & 1) std::swap(width, height);
  if (g_mirror.fboW != width || g_mirror.fboH != height) {
    if (!g_mirror.fbo) { GLR(glGenFramebuffers)(1, &g_mirror.fbo); GLR(glGenTextures)(1, &g_mirror.texture); }
    next_glBindTexture(GL_TEXTURE_2D, g_mirror.texture); next_glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr); GLR(glTexParameteri)(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    next_glBindFramebuffer(GL_FRAMEBUFFER, g_mirror.fbo); next_glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, g_mirror.texture, 0); g_mirror.fboW = width; g_mirror.fboH = height;
  }
  c.drawFbo = 0; next_glBindFramebuffer(GL_FRAMEBUFFER, g_mirror.fbo); next_glDisable(GL_SCISSOR_TEST); next_glColorMask(true, true, true, true); GLR(glClearColor)(0, 0, 0, 0); next_glClear(GL_COLOR_BUFFER_BIT);
  ::endFrame();
  const int* b = g_mirror.box; if (b[2] <= b[0] || b[3] <= b[1]) return;
  menu.x = b[0]; menu.y = b[1]; menu.width = b[2] - b[0]; menu.height = b[3] - b[1]; std::vector<uint8_t> up(size_t(menu.width) * size_t(menu.height) * 4); menu.pixels.resize(up.size());
  next_glBindFramebuffer(GL_FRAMEBUFFER, g_mirror.fbo); GLR(glReadPixels)(menu.x, height - b[3], menu.width, menu.height, GL_RGBA, GL_UNSIGNED_BYTE, up.data());
  const size_t row = size_t(menu.width) * 4; for (size_t y = 0; y < size_t(menu.height); ++y) std::memcpy(menu.pixels.data() + y * row, up.data() + (size_t(menu.height) - 1 - y) * row, row);
}

} // namespace rpm::mirror

extern "C" __attribute__((visibility("default"))) int remixVulkanWanted(void) { Lock l(g_lock); loadConfig(); return g_config.enable && g_config.traceVulkan; }

// Comes from the thread of Android's windows, which must not stand still because the game does.
std::string rpm_menu::report() {
  for (int i = 0; i < 20; ++i) {
    if (g_lock.try_lock()) {
      const Lock l(g_lock, std::adopt_lock);
      return reportText();
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }
  return "busy\nthe game did not answer: " + rpm::recorder::now() + "\n";
}
#ifndef __ANDROID__
extern "C" __attribute__((visibility("default"))) const char* remix_test_report() { static std::string text; text = reportText(); return text.c_str(); } // for preload.cpp
extern "C" __attribute__((visibility("default"))) void remix_test_set(const char* key, const char* value) { Lock l(g_lock); g_remix.SetConfigVariable(key, value); }
#endif

extern "C" {
// Android's GLES layer interface (Android 10 and later). The loader calls Initialize once, then GetProcAddress for each entry point.
remixapi_ErrorCode REMIXAPI_CALL remixapi_mobile_MenuTouch(uint32_t action, float x, float y) {
  if ((action & 255) > 3 || action >> 8 > 31 || !(x >= -1 && x <= 2) || !(y >= -1 && y <= 2)) return REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS;
  rpm_menu::touch(int(action), x, y); return REMIXAPI_ERROR_CODE_SUCCESS;
}
void AndroidGLESLayer_Initialize(void* layer, void* (*next)(void*, const char*)) { g_resolve = next; g_resolveUser = layer; logf("Remix Plus Mobile layer loaded"); rpm::watchVulkan(); }
void* AndroidGLESLayer_GetProcAddress(const char* name, RemixProc next) {
  if (rpm::isTranslated() && !std::strncmp(name, "gl", 2)) return reinterpret_cast<void*>(next);
  for (const RemixHook& h : kHooks) if (!std::strcmp(h.name, name)) { if (!next) return nullptr; *h.next = next; return reinterpret_cast<void*>(h.replacement); }
  return reinterpret_cast<void*>(next);
}
}
