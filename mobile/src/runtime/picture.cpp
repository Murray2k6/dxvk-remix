#include "picture.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <dirent.h>
#include <fstream>

namespace rpm {
namespace {

std::vector<float> numbersOf(const std::string& text) {
  std::vector<float> out;
  for (const char* at = text.c_str(); *at;) {
    char* end;
    const float v = std::strtof(at, &end);
    if (end == at) {
      ++at;
      continue;
    }
    out.push_back(v);
    at = end;
  }
  return out;
}

dxvk::color_grade::Params readGrade(const std::string& path) {
  dxvk::color_grade::Params p;
  std::ifstream file(path);
  for (std::string line; std::getline(file, line);) {
    line = line.substr(0, line.find('#'));
    const size_t equals = line.find('=');
    if (equals == std::string::npos) {
      continue;
    }
    const std::string key = line.substr(0, equals);
    const std::vector<float> v = numbersOf(line.substr(equals + 1));
    if (key.find("grade.matrix") != std::string::npos && v.size() == 9) {
      for (size_t k = 0; k < 9; ++k) {
        p.matrix[k / 3][k % 3] = v[k];
      }
    } else if (key.find("grade.balance") != std::string::npos && v.size() == 3) {
      std::copy(v.begin(), v.end(), p.balance.begin());
    } else if (v.size() == 1) {
      for (auto [name, field] : { std::pair{ "grade.saturation", &p.saturation }, { "grade.contrast", &p.contrast }, { "grade.anchor", &p.anchor }, { "grade.shoulder", &p.shoulder } }) {
        if (key.find(name) != std::string::npos) {
          *field = v[0];
        }
      }
    }
  }
  return clamped(p);
}

} // namespace

float AutoFocus::follow(const LensOptions& o, const SeenSurfaces& seen, float seconds) {
  if (seen.data && seen.width && seen.height) {
    const float reach = std::max(o.focusRadius * float(std::min(seen.width, seen.height)), 0.0f);
    const float x = o.focusX * float(seen.width), y = o.focusY * float(seen.height);
    std::vector<float> distances;
    for (int row = int(y - reach); row <= int(y + reach); ++row) {
      for (int column = int(x - reach); column <= int(x + reach); ++column) {
        if (row < 0 || column < 0 || row >= int(seen.height) || column >= int(seen.width)) {
          continue;
        }
        float z;
        std::memcpy(&z, &seen.data[(size_t(row) * seen.width + size_t(column)) * 3 + 1], 4);
        distances.push_back(std::isfinite(z) && z != 0 ? std::fabs(z) : 1e6f);
      }
    }
    if (!distances.empty()) {
      std::nth_element(distances.begin(), distances.begin() + long(distances.size() / 2), distances.end());
      const float found = distances[distances.size() / 2];
      if (!(m_target > 0) || std::fabs(1 / found - 1 / m_target) > o.deadZone / std::min(found, m_target)) {
        m_target = found;
      }
    }
  }
  if (!(m_target > 0)) {
    return o.focusDistance;
  }
  if (!(m_distance > 0)) {
    m_distance = m_target;
  }
  // Focus moves evenly in optical power, the inverse of the distance.
  const float tau = std::max(o.focusSeconds * (m_target > m_distance ? std::max(o.farSeconds, 0.0f) : 1), 1e-3f);
  const float share = 1 - std::exp(-std::max(seconds, 0.0f) / tau);
  m_distance = 1 / (1 / m_distance + (1 / m_target - 1 / m_distance) * share);
  return std::max(m_distance + o.focusOffset, 1e-4f);
}

void Grades::read(const std::string& folder) {
  m_folder = folder;
  m_read.clear();
  for (const auto& b : dxvk::color_grade::builtIns()) {
    m_read.push_back({ b.name, b.params });
  }
  if (DIR* d = opendir(folder.c_str())) {
    std::vector<std::string> files;
    while (dirent* e = readdir(d)) {
      const std::string name = e->d_name;
      if (name.size() > 5 && !name.compare(name.size() - 5, 5, ".conf")) {
        files.push_back(name);
      }
    }
    closedir(d);
    std::sort(files.begin(), files.end());
    for (const std::string& f : files) {
      m_read.push_back({ f.substr(0, f.size() - 5), readGrade(folder + "/" + f) });
    }
  }
}

std::vector<std::string> Grades::names(const std::string& folder) {
  read(folder);
  std::vector<std::string> out;
  for (const auto& [name, params] : m_read) {
    out.push_back(name);
  }
  return out;
}

const dxvk::color_grade::Params& Grades::step(const std::string& name, const std::string& folder, float blendSeconds, float seconds) {
  if (folder != m_folder) {
    read(folder);
    m_name = "\n";
  }
  if (name != m_name) {
    m_name = name;
    m_target = {};
    for (const auto& [n, params] : m_read) {
      if (n == name) {
        m_target = params;
      }
    }
    m_blend.retarget(blendSeconds);
  }
  return m_blend.step(m_target, seconds);
}

} // namespace rpm
