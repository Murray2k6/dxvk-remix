#pragma once
#include <cstdint>

namespace rpm {

// What the menu shows about the shader compiler, in every frame of the game.
struct ShaderWait {
  bool screen = false;                                                  // covers the picture and holds the game's input
  uint32_t done = 0, total = 0;
  double seconds = 0;
  uint32_t inProgress = 0;                                              // for the small notice. 0: none
};
ShaderWait shaderWait();

} // namespace rpm
