// Box trees for ray tracing on GPUs without ray tracing hardware. shaders/soft_trace.glsl walks them and describes the layout.
#pragma once
#include <cstdint>
#include <vector>

namespace rpm {

struct Box {
  float lo[3] = { 1e30f, 1e30f, 1e30f }, hi[3] = { -1e30f, -1e30f, -1e30f };
  void add(const float* p) { for (int i = 0; i < 3; ++i) { lo[i] = p[i] < lo[i] ? p[i] : lo[i]; hi[i] = p[i] > hi[i] ? p[i] : hi[i]; } }
  void add(const Box& b) { add(b.lo); add(b.hi); }
};

struct Tree {
  static constexpr uint32_t kNone = 0xffffffffu, kLeaf = 0x80000000u, kNodeWords = 16;
  std::vector<uint32_t> nodes;           // 16 words each
  std::vector<uint32_t> order;           // the entries as the leaves count them
  uint32_t root = kNone;
};

// Puts boxes into a tree with at most leafSize of them per leaf (1 to 15).
Tree buildTree(const std::vector<Box>& boxes, uint32_t leafSize);

} // namespace rpm
