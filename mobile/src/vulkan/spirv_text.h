// Turns the SPIR-V shaders of a Vulkan game into GLSL ES, which the rest of the wrapper reads.
#pragma once
#include <cstdint>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace rpm {

struct ShaderText {
  std::string text, problem;                                          // an empty text comes with a problem
  struct Resource { uint32_t set = 0, binding = 0, slot = 0; bool array = false; uint32_t samplerSet = ~0u, samplerBinding = 0; };   // slot: the binding in the GLSL. samplerSet: for a sampler of its own
  std::vector<Resource> buffers, textures;
  int pushSlot = -1; uint32_t pushSize = 0;                           // push constants become a uniform block
};

// Both stages of a pipeline share the slots, so that they can be linked.
struct ShaderSlots { std::map<std::pair<uint32_t, uint32_t>, uint32_t> buffers, textures; uint32_t nextBuffer = 0, nextTexture = 0; int push = -1; };

struct ShaderInput {
  const uint32_t* words = nullptr; size_t count = 0; const char* entry = "main"; bool fragment = false;
  std::map<uint32_t, std::vector<uint8_t>> constants;                 // specialization, by its ID
  std::map<uint32_t, std::string> attributes;                         // what an input without a name is called, by its location
};

ShaderText shaderText(const ShaderInput& input, ShaderSlots& slots);

} // namespace rpm
