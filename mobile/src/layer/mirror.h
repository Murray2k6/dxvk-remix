// What a Vulkan game draws, handed to the code that reads OpenGL ES games. The shaders and the textures go into an OpenGL ES context of the
// wrapper's own, which draws nothing but the menu. Every call has to come from the thread that called start(). See docs/Vulkan.md.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace rpm::mirror {

struct Attribute { int location = 0; uint32_t buffer = 0; int size = 4; uint32_t type = 0; bool normalized = false, integer = false; uint32_t stride = 0, divisor = 0; size_t offset = 0; };
struct Block { uint32_t slot = 0, buffer = 0; size_t offset = 0, size = 0; };
struct Texture { uint32_t slot = 0, id = 0; bool array = false, nearest = false, clampU = false, clampV = false; };
// The numbers of OpenGL stand for types, factors and faces.
struct Draw {
  uint32_t program = 0, mode = 0, indexType = 0, indexBuffer = 0; int count = 0, first = 0, baseVertex = 0, instances = 1; size_t indexOffset = 0;
  std::vector<Attribute> attributes; std::vector<Block> blocks; std::vector<Texture> textures;
  bool blend = false, depthTest = false, depthWrite = false, cull = false, colorWrite = true, reversedDepth = false, flipped = true; uint32_t src = 1, dst = 0, cullFace = 0x0405, frontFace = 0x0901;
  uint32_t target = 0, targetTexture = 0;                             // 0: the screen, otherwise a number for the image that is drawn into
  bool hasColor = true; int viewport[4] = {};
};
enum class Seen { kUnknown, kScene, kFlat, kPostProcess };

bool start();
uint32_t makeProgram(const std::string& vertex, const std::string& fragment, std::string& problem);
void deleteProgram(uint32_t id);
uint32_t makeTexture(uint32_t format, uint32_t width, uint32_t height, uint32_t layers);
// type 0: compressed blocks, of size bytes
void fillTexture(uint32_t id, uint32_t layer, int x, int y, int width, int height, uint32_t format, uint32_t type, int rowLength, size_t size, const void* pixels);
void drawnInto(uint32_t texture);                                     // the game's GPU fills it, so it is no picture of a surface
void deleteTexture(uint32_t id);
void setBuffer(uint32_t id, const uint8_t* bytes, size_t size, uint32_t version);   // the bytes have to stay until the next call for it
void deleteBuffer(uint32_t id);
void depthCleared(uint32_t target);
Seen draw(const Draw& d);
// The menu as it is now, blended over nothing. Empty when there is none.
struct Menu { int x = 0, y = 0, width = 0, height = 0; std::vector<uint8_t> pixels; };
// turn: how many quarters the game turns its picture clockwise, because the screen shows it turned back. The menu comes as one sees it.
void endFrame(int width, int height, int turn, Menu& menu);
void size(int width, int height);
bool pictureInScene();                                                // the picture belongs into the image with the scene, below what follows there
bool wantsPicture();                                                  // ray tracing runs, so the game's own scene is to be covered

} // namespace rpm::mirror
