#include "bvh.h"
#include <algorithm>
#include <cstring>
#include <numeric>

namespace rpm {
namespace {

float area(const Box& b) {
  const float x = b.hi[0] - b.lo[0], y = b.hi[1] - b.lo[1], z = b.hi[2] - b.lo[2];
  return x < 0 ? 0.0f : x * y + y * z + z * x;
}

struct Builder {
  static constexpr int kBins = 12;
  const std::vector<Box>& boxes; const uint32_t leafSize; Tree& tree; std::vector<float> centers;

  Builder(const std::vector<Box>& b, uint32_t leaf, Tree& t) : boxes(b), leafSize(leaf), tree(t), centers(b.size() * 3) {
    for (size_t i = 0; i < b.size(); ++i) for (int k = 0; k < 3; ++k) centers[i * 3 + size_t(k)] = 0.5f * (b[i].lo[k] + b[i].hi[k]);
  }

  // Where to divide [first, last). The surface area heuristic: rays hit a box in proportion to its surface.
  uint32_t divide(uint32_t first, uint32_t last, const Box& centerBox) {
    int bestAxis = -1, bestBin = 0; float best = 1e38f;
    for (int axis = 0; axis < 3; ++axis) {
      const float lo = centerBox.lo[axis], size = centerBox.hi[axis] - lo; if (!(size > 0)) continue;
      Box bin[kBins]; uint32_t count[kBins] = {}; const float scale = kBins * 0.9999f / size;
      for (uint32_t i = first; i < last; ++i) { const uint32_t e = tree.order[i]; const int b = std::clamp(int((centers[e * 3 + size_t(axis)] - lo) * scale), 0, kBins - 1); bin[b].add(boxes[e]); ++count[b]; }
      float right[kBins]; Box sum; uint32_t n = 0; for (int b = kBins - 1; b > 0; --b) { if (count[b]) { sum.add(bin[b]); } n += count[b]; right[b] = area(sum) * float(n); }
      sum = Box(); n = 0; for (int b = 0; b + 1 < kBins; ++b) { if (count[b]) { sum.add(bin[b]); } n += count[b]; if (!n || n == last - first) continue; const float cost = area(sum) * float(n) + right[b + 1]; if (cost < best) { best = cost; bestAxis = axis; bestBin = b; } }
    }
    if (bestAxis < 0) return (first + last) / 2;                 // everything is at one spot
    const float lo = centerBox.lo[bestAxis], scale = kBins * 0.9999f / (centerBox.hi[bestAxis] - lo);
    const auto middle = std::partition(tree.order.begin() + first, tree.order.begin() + last, [&](uint32_t e) { return std::clamp(int((centers[e * 3 + size_t(bestAxis)] - lo) * scale), 0, kBins - 1) <= bestBin; });
    const uint32_t m = uint32_t(middle - tree.order.begin()); return m == first || m == last ? (first + last) / 2 : m;
  }

  uint32_t build(uint32_t first, uint32_t last, int depth, Box& bounds) {
    Box centerBox; bounds = Box();
    for (uint32_t i = first; i < last; ++i) { const uint32_t e = tree.order[i]; bounds.add(boxes[e]); centerBox.add(&centers[e * 3]); }
    if (last - first <= leafSize) return Tree::kLeaf | (last - first) << 27 | first;
    // The walk's stack holds 48 entries for both trees, so a tree that grows too deep is halved from here on.
    const uint32_t middle = depth < 20 ? divide(first, last, centerBox) : (first + last) / 2, node = uint32_t(tree.nodes.size() / Tree::kNodeWords);
    tree.nodes.resize(tree.nodes.size() + Tree::kNodeWords);
    Box a, b; const uint32_t left = build(first, middle, depth + 1, a), right = build(middle, last, depth + 1, b);
    uint32_t* n = &tree.nodes[size_t(node) * Tree::kNodeWords];
    std::memcpy(n, a.lo, 12); std::memcpy(n + 3, a.hi, 12); std::memcpy(n + 6, b.lo, 12); std::memcpy(n + 9, b.hi, 12); n[12] = left; n[13] = right;
    return node;
  }
};

} // namespace

Tree buildTree(const std::vector<Box>& boxes, uint32_t leafSize) {
  Tree t; if (boxes.empty()) return t;
  t.order.resize(boxes.size()); std::iota(t.order.begin(), t.order.end(), 0u); t.nodes.reserve(boxes.size() / leafSize * 2 * Tree::kNodeWords);
  Builder b(boxes, std::clamp(leafSize, 1u, 15u), t); Box all; t.root = b.build(0, uint32_t(boxes.size()), 0, all);
  return t;
}

} // namespace rpm
