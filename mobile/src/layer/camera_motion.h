#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <unordered_map>
#include <vector>

namespace rpm {

// A turn and a shift: q[i] = sum of turn[i * 3 + j] * p[j], plus shift[i].
struct Pose {
  double turn[9] = { 1, 0, 0, 0, 1, 0, 0, 0, 1 };
  double shift[3] = {};
};

// Finds out where the camera stands when a game only tells how things lie before it, frame by frame.
// The same draw in two frames has the same texture coordinates, so its points can be compared. The movement that most of the
// scene agrees on is the camera's. See docs/Projected.md.
class CameraMotion {
public:
  struct Draw {
    uint64_t name;                       // the same in every frame
    const float* points;                 // three numbers for each point, relative to the camera, which looks along -z
    size_t count;
    const uint32_t* indices;             // triangles
    size_t indexCount;
  };

  // Returns where the camera stands in the world. The first frame levels the world by its floors.
  // Sets cut when this frame has nothing to do with the one before.
  Pose follow(const std::vector<Draw>& draws, bool zUp, bool& cut);

private:
  Pose m_camera;
  std::unordered_map<uint64_t, std::vector<std::array<float, 3>>> m_before;
};

} // namespace rpm
