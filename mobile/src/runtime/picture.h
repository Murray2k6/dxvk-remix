// What a lens and a color grade need besides their shaders: the focus that follows the picture, and the grades in files.
#pragma once
#include "particles.h"
#include <dxvk/rtx_render/rtx_color_grade_math.h>

#include <string>
#include <utility>
#include <vector>

namespace rpm {

// The settings of the desktop's rtx.dof.*.
struct LensOptions {
  bool on = false, autoFocus = false, keepViewModel = true;
  float focusDistance = 5, focalLength = 100, fNumber = 2.8f, mostBlur = 16, middle = 1;
  float focusX = 0.5f, focusY = 0.5f, focusRadius = 0.02f, focusOffset = 0, focusSeconds = 0.25f, farSeconds = 3, deadZone = 0.03f;
};

// Follows the distance of what the eye sees at a point of the picture, as the desktop's auto focus does.
class AutoFocus {
public:
  float follow(const LensOptions& o, const SeenSurfaces& seen, float seconds);
  void forget() { m_distance = 0; }

private:
  float m_distance = 0, m_target = 0;
};

// The built-in grades and those of the files in rtx.tonemap.gradePresetDirectory, which have the desktop's format.
class Grades {
public:
  // The grade to show now. Changes of the name or the folder take effect in the time given.
  const dxvk::color_grade::Params& step(const std::string& name, const std::string& folder, float blendSeconds, float seconds);
  std::vector<std::string> names(const std::string& folder);

private:
  std::vector<std::pair<std::string, dxvk::color_grade::Params>> m_read;
  std::string m_folder = "\n", m_name;
  dxvk::color_grade::Params m_target;
  dxvk::color_grade::Blend m_blend;
  void read(const std::string& folder);
};

} // namespace rpm
