// The Remix menu for touch screens: a tab on the screen edge that slides a panel in. Built with Dear ImGui, like the desktop menu.
// frame() runs on the game's render thread. touch(), region() and display() may be called from any thread.
#pragma once
#include "../runtime/free_camera.h"
#include "../runtime/shader_wait.h"
#include <cstdint>
#include <string>
#include <vector>
struct ImDrawData;

namespace rpm_menu {

enum Tag { kWorld, kUi, kSky, kIgnore };
struct TextureItem { uint64_t hash; uint32_t glTexture, width, height; Tag tag; uint32_t color = 0; bool around = false, traced = false; };   // glTexture 0: an object without a texture, and its color; around: not the game's, but of the emulator around it
struct Stats { std::string gpu; float gpuMs = 0, waitMs = 0, memoryMb = 0; uint32_t traced = 0, meshes = 0, textures = 0, instanced = 0, otherCamera = 0, noData = 0, noMatrix = 0, failed = 0;
  uint32_t width = 0, height = 0; bool hardware = true; int sky = 0; uint32_t skyDone = 0, skyTotal = 0; std::string skyProblem, missing; };   // sky: remixapi_MobileStats::skyState

struct Export { int state = 0; uint32_t meshes = 0, materials = 0, textures = 0, instances = 0; std::string folder, text; };  // remixapi_MobileCapture
struct Mods { bool loading = false; uint32_t mods = 0, materials = 0, meshes = 0, textures = 0, problems = 0; std::string names, firstProblem; };

struct Block { std::string name; std::vector<uint64_t> pictures; };    // what tags act on together: a block of a block game, or a single texture without a name

// What the menu needs from the wrapper. Every call comes from frame().
struct Host {
  virtual ~Host() = default;
  virtual bool preparing() { return false; }                         // whether the shaders are still being built, so that nothing is traced yet
  virtual void pick(float x, float y) = 0;                           // asks which texture the picture shows at this place, from 0 to 1
  virtual bool picked(uint64_t& hash) = 0;                           // true once, when the answer is there; 0: only sky
  virtual bool heldBack() { return false; }                          // ray tracing starts switched off, because the GPU got stuck in the last runs
  virtual rpm::ShaderWait shaders() = 0;                              // asked once per frame
  virtual bool building() { return false; }                          // whether the shaders for a new mark are still being built
  virtual int profiler() { return 0; }                              // rpm::profile::State
  virtual std::string problem() = 0;                                  // why ray tracing cannot run, empty when it can
  virtual bool get(const char* key, std::string& value) = 0;
  virtual void set(const char* key, const std::string& value) = 0;    // applies at once
  virtual bool dirty() = 0;                                           // changes that are not in the settings file
  virtual bool save(std::string& message) = 0;
  virtual void undo() = 0;                                            // back to the last save
  virtual std::vector<TextureItem> textures() = 0;
  virtual const Block& block(uint64_t hash) = 0;                     // what this texture is a part of
  virtual void tag(uint64_t hash, Tag tag) = 0;                       // of the whole block, as put()
  virtual bool in(const char* set, uint64_t hash) = 0;               // the runtime's other texture lists
  virtual void put(const char* set, uint64_t hash, bool on) = 0;
  virtual Stats stats() = 0;
  virtual std::vector<std::pair<const char*, float>> steps() = 0;      // what the GPU does for a frame, and how long each part takes in ms
  virtual std::string dataFolder() = 0;                               // holds rtx-remix, empty when there is none
  virtual void exportScene() = 0;
  virtual Export exported() = 0;
  virtual Mods mods() = 0;
  virtual void reloadMods() = 0;
  virtual rpm::CameraStatus camera() = 0;                             // the free camera. Commands go to mobile.camera.NAME
  virtual void steer(const rpm::CameraSteering& steering) = 0;
  virtual std::vector<rpm::CameraLine> cameraPath(float aspect) = 0;
  virtual std::vector<rpm::LightLine> lights() = 0;                    // the light debug view, empty when it is off
  virtual std::vector<std::string> grades() = 0;                       // the color grades that rtx.tonemap.gradePreset can name
  virtual int uiState() = 0;                                          // remixapi_UIState
  virtual void setUiState(int state) = 0;
};

enum Action { kDown = 0, kUp = 1, kMove = 2, kCancel = 3 };           // Android's MotionEvent numbers, plus 256 for each number of the finger
void touch(int action, float x, float y);                             // 0..1 across the game's picture, top left first
struct Region { bool visible; float x0, y0, x1, y1; };
Region region();                                                      // where touches belong to the menu
struct Display { float dp = 0, left = 0, top = 0, right = 0, bottom = 0; }; // all as fractions of the picture's height (dp, top, bottom) or width
void display(const Display& d);

ImDrawData* frame(Host& host, int width, int height, float seconds);
// RGBA8 font atlas. The version changes when it has to be uploaded again. Its texture id in the draw data is 0.
unsigned fontAtlas(unsigned char** pixels, int* width, int* height);

// Starts passing Android's touches to touch(), and the report to the app. Does nothing useful elsewhere.
void startTouch();
// The game's folders that other apps and a PC can open, the easiest to find first. Empty when Android does not say.
std::vector<std::string> sharedFolders();
bool copyText(const std::string& text);
std::string report();                                                 // what the wrapper sees in this game, by gles_layer.cpp

} // namespace rpm_menu
