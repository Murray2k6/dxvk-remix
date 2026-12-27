#include "camera_motion.h"

#include <algorithm>
#include <cmath>

namespace rpm {
namespace {

using Point = std::array<float, 3>;

struct Pair {
  Point now;
  Point before;
  double weight;
};

constexpr size_t kPointsPerDraw = 48;
constexpr size_t kCandidates = 16;
constexpr double kTolerance = 0.01;      // of the distance to the camera

Point apply(const Pose& m, const Point& p) {
  Point out;
  for (size_t i = 0; i < 3; ++i) {
    out[i] = float(m.turn[i * 3] * p[0] + m.turn[i * 3 + 1] * p[1] + m.turn[i * 3 + 2] * p[2] + m.shift[i]);
  }
  return out;
}

Pose after(const Pose& a, const Pose& b) {   // first b, then a
  Pose out;
  for (int i = 0; i < 3; ++i) {
    out.shift[i] = a.shift[i];
    for (int k = 0; k < 3; ++k) {
      out.shift[i] += a.turn[i * 3 + k] * b.shift[k];
      out.turn[i * 3 + k] = 0;
      for (int j = 0; j < 3; ++j) {
        out.turn[i * 3 + k] += a.turn[i * 3 + j] * b.turn[j * 3 + k];
      }
    }
  }
  return out;
}

void turnFromQuaternion(const double* q, double* m) {
  const double w = q[0], x = q[1], y = q[2], z = q[3];
  const double out[9] = { 1 - 2 * (y * y + z * z), 2 * (x * y - w * z), 2 * (x * z + w * y),
                          2 * (x * y + w * z), 1 - 2 * (x * x + z * z), 2 * (y * z - w * x),
                          2 * (x * z - w * y), 2 * (y * z + w * x), 1 - 2 * (x * x + y * y) };
  std::copy(out, out + 9, m);
}

double errorOf(const Pose& m, const Pair& p) {
  const Point q = apply(m, p.now);
  const double x = double(q[0] - p.before[0]), y = double(q[1] - p.before[1]), z = double(q[2] - p.before[2]);
  const double near = std::max(1e-6, double(std::min(-p.now[2], -p.before[2])));
  return std::sqrt(x * x + y * y + z * z) / near;
}

// The turn and shift that bring the points onto each other best. After Horn 1987, "Closed-form solution of absolute orientation using unit quaternions".
bool fit(const std::vector<Pair>& pairs, const std::vector<size_t>& use, Pose& out) {
  double a[3] = {}, b[3] = {}, total = 0;
  auto weightOf = [&](const Pair& p) {
    const double depth = std::max(1e-3, double(-p.now[2]));
    return p.weight / (depth * depth);
  };
  for (const size_t i : use) {
    const double w = weightOf(pairs[i]);
    total += w;
    for (size_t k = 0; k < 3; ++k) {
      a[k] += w * double(pairs[i].now[k]);
      b[k] += w * double(pairs[i].before[k]);
    }
  }
  if (use.size() < 3 || !(total > 0)) {
    return false;
  }
  for (size_t k = 0; k < 3; ++k) {
    a[k] /= total;
    b[k] /= total;
  }
  double s[3][3] = {}, spread = 0;
  for (const size_t i : use) {
    const double w = weightOf(pairs[i]) / total;
    for (size_t r = 0; r < 3; ++r) {
      const double from = double(pairs[i].now[r]) - a[r];
      spread += w * from * from;
      for (size_t c = 0; c < 3; ++c) {
        s[r][c] += w * from * (double(pairs[i].before[c]) - b[c]);
      }
    }
  }
  if (!(spread > 0)) {
    return false;
  }
  double n[4][4] = { { s[0][0] + s[1][1] + s[2][2], s[1][2] - s[2][1], s[2][0] - s[0][2], s[0][1] - s[1][0] },
                     { 0, s[0][0] - s[1][1] - s[2][2], s[0][1] + s[1][0], s[2][0] + s[0][2] },
                     { 0, 0, -s[0][0] + s[1][1] - s[2][2], s[1][2] + s[2][1] },
                     { 0, 0, 0, -s[0][0] - s[1][1] + s[2][2] } };
  double v[4][4] = { { 1, 0, 0, 0 }, { 0, 1, 0, 0 }, { 0, 0, 1, 0 }, { 0, 0, 0, 1 } };
  for (int i = 0; i < 4; ++i) {
    for (int j = 0; j < i; ++j) {
      n[i][j] = n[j][i];
    }
  }
  for (int sweep = 0; sweep < 12; ++sweep) {   // Jacobi's method for the eigenvectors
    for (int p = 0; p < 3; ++p) {
      for (int q = p + 1; q < 4; ++q) {
        if (std::fabs(n[p][q]) < 1e-300) {
          continue;
        }
        const double theta = (n[q][q] - n[p][p]) / (2 * n[p][q]);
        const double t = (theta < 0 ? -1.0 : 1.0) / (std::fabs(theta) + std::sqrt(theta * theta + 1)), c = 1 / std::sqrt(t * t + 1), d = t * c;
        for (int k = 0; k < 4; ++k) {
          const double x = n[k][p], y = n[k][q];
          n[k][p] = c * x - d * y;
          n[k][q] = d * x + c * y;
        }
        for (int k = 0; k < 4; ++k) {
          const double x = n[p][k], y = n[q][k];
          n[p][k] = c * x - d * y;
          n[q][k] = d * x + c * y;
          const double e = v[k][p], f = v[k][q];
          v[k][p] = c * e - d * f;
          v[k][q] = d * e + c * f;
        }
      }
    }
  }
  int best = 0, second = 1;
  if (n[1][1] > n[0][0]) {
    std::swap(best, second);
  }
  for (int i = 2; i < 4; ++i) {
    if (n[i][i] > n[best][best]) {
      second = best;
      best = i;
    } else if (n[i][i] > n[second][second]) {
      second = i;
    }
  }
  if (n[best][best] - n[second][second] < 1e-9 * spread) {
    return false;                        // points on a line do not tell the turn
  }
  const double q[4] = { v[0][best], v[1][best], v[2][best], v[3][best] };
  turnFromQuaternion(q, out.turn);
  for (int i = 0; i < 3; ++i) {
    out.shift[i] = b[i] - out.turn[i * 3] * a[0] - out.turn[i * 3 + 1] * a[1] - out.turn[i * 3 + 2] * a[2];
  }
  return std::isfinite(out.shift[0] + out.shift[1] + out.shift[2] + out.turn[0]);
}

double support(const Pose& m, const std::vector<Pair>& pairs) {
  double sum = 0;
  for (const Pair& p : pairs) {
    if (errorOf(m, p) < kTolerance) {
      sum += p.weight;
    }
  }
  return sum;
}

double sizeOf(const CameraMotion::Draw& d) {
  double lowest[3] = { 1e30, 1e30, 1e30 }, highest[3] = { -1e30, -1e30, -1e30 }, sum = 0;
  for (size_t i = 0; i < d.count; ++i) {
    for (size_t k = 0; k < 3; ++k) {
      lowest[k] = std::min(lowest[k], double(d.points[i * 3 + k]));
      highest[k] = std::max(highest[k], double(d.points[i * 3 + k]));
    }
  }
  for (size_t k = 0; k < 3; ++k) {
    sum += (highest[k] - lowest[k]) * (highest[k] - lowest[k]);
  }
  return std::sqrt(sum);
}

// The direction that most of the floors face. A camera that looks along the horizon is the first guess.
void findUp(const std::vector<CameraMotion::Draw>& draws, double* up) {
  double guess[3] = { 0, 1, 0 };
  for (const double cosine : { 0.6, 0.95, 0.99 }) {
    double sum[3] = {};
    for (const CameraMotion::Draw& d : draws) {
      for (size_t i = 0; i + 2 < d.indexCount; i += 3) {
        const float *a = d.points + d.indices[i] * 3, *b = d.points + d.indices[i + 1] * 3, *c = d.points + d.indices[i + 2] * 3;
        double e[3], f[3];
        for (int k = 0; k < 3; ++k) {
          e[k] = double(b[k] - a[k]);
          f[k] = double(c[k] - a[k]);
        }
        double n[3] = { e[1] * f[2] - e[2] * f[1], e[2] * f[0] - e[0] * f[2], e[0] * f[1] - e[1] * f[0] };
        const double length = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
        const double along = n[0] * guess[0] + n[1] * guess[1] + n[2] * guess[2];
        if (std::fabs(along) > cosine * length) {
          for (int k = 0; k < 3; ++k) {
            sum[k] += along < 0 ? -n[k] : n[k];
          }
        }
      }
    }
    const double length = std::sqrt(sum[0] * sum[0] + sum[1] * sum[1] + sum[2] * sum[2]);
    if (!(length > 0)) {
      break;
    }
    for (int k = 0; k < 3; ++k) {
      guess[k] = sum[k] / length;
    }
  }
  std::copy(guess, guess + 3, up);
}

// A world whose floors are level, with the camera in the middle.
Pose levelled(const std::vector<CameraMotion::Draw>& draws, bool zUp) {
  double up[3];
  findUp(draws, up);
  double right[3] = { up[1], -up[0], 0 };   // across the view
  const double length = std::max(1e-9, std::sqrt(right[0] * right[0] + right[1] * right[1]));
  for (double& x : right) {
    x /= length;
  }
  const double back[3] = { right[1] * up[2] - right[2] * up[1], right[2] * up[0] - right[0] * up[2], right[0] * up[1] - right[1] * up[0] };
  Pose out;
  for (int k = 0; k < 3; ++k) {
    out.turn[k] = right[k];
    out.turn[3 + k] = zUp ? -back[k] : up[k];
    out.turn[6 + k] = zUp ? up[k] : back[k];
  }
  return out;
}

} // namespace

Pose CameraMotion::follow(const std::vector<Draw>& draws, bool zUp, bool& cut) {
  std::unordered_map<uint64_t, std::vector<Point>> now;
  std::vector<Pair> pairs;
  struct Candidate {
    double weight;
    size_t first;
    size_t count;
  };
  std::vector<Candidate> candidates;
  double all = 0;
  for (const Draw& d : draws) {
    const size_t step = std::max<size_t>(1, (d.count + kPointsPerDraw - 1) / kPointsPerDraw);
    std::vector<Point> points;
    for (size_t i = 0; i < d.count; i += step) {
      points.push_back({ d.points[i * 3], d.points[i * 3 + 1], d.points[i * 3 + 2] });
    }
    const double weight = sizeOf(d);
    all += weight;
    if (const auto it = m_before.find(d.name); it != m_before.end() && it->second.size() == points.size() && !points.empty()) {
      candidates.push_back({ weight, pairs.size(), points.size() });
      for (size_t i = 0; i < points.size(); ++i) {
        pairs.push_back({ points[i], it->second[i], weight / double(points.size()) });
      }
    }
    now.emplace(d.name, std::move(points));
  }

  // The largest draws are most likely part of the world. The movement that explains most of the scene wins.
  std::sort(candidates.begin(), candidates.end(), [](const Candidate& a, const Candidate& b) { return a.weight > b.weight; });
  Pose best;
  double most = support(best, pairs);
  const double still = most;
  for (size_t c = 0; c < std::min(candidates.size(), kCandidates); ++c) {
    std::vector<size_t> use(candidates[c].count);
    for (size_t i = 0; i < use.size(); ++i) {
      use[i] = candidates[c].first + i;
    }
    Pose m;
    if (const double s = fit(pairs, use, m) ? support(m, pairs) : 0; s > most * 1.02) {
      most = s;
      best = m;
    }
  }
  for (int round = 0; round < 3 && most > still * 1.02; ++round) {
    std::vector<size_t> use;
    for (size_t i = 0; i < pairs.size(); ++i) {
      if (errorOf(best, pairs[i]) < kTolerance) {
        use.push_back(i);
      }
    }
    Pose m;
    if (const double s = fit(pairs, use, m) ? support(m, pairs) : 0; s >= most * 0.98) {
      most = std::max(most, s);
      best = m;
    } else {
      break;
    }
  }
  cut = !(most > 0.2 * all) || draws.empty();
  if (cut) {
    m_camera = levelled(draws, zUp);
  } else if (most > still * 1.02) {
    m_camera = after(m_camera, best);
  }
  m_before = std::move(now);
  return m_camera;
}

} // namespace rpm
