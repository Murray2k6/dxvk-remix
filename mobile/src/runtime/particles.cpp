#include "particles.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#include "../../../src/dxvk/shaders/rtx/pass/particles/particle_drag.h"
#define XXH_INLINE_ALL
#include "../../../src/util/xxHash/xxhash.h"

namespace rpm {
namespace {

constexpr float kShortestLife = 1.0f / 30;
constexpr float kPi = 3.14159265f;

struct Vec {
  float x = 0, y = 0, z = 0;
  Vec() = default;
  Vec(float a, float b, float c) : x(a), y(b), z(c) {}
  explicit Vec(const float* p) : x(p[0]), y(p[1]), z(p[2]) {}
  void to(float* p) const { p[0] = x; p[1] = y; p[2] = z; }
};
Vec operator+(Vec a, Vec b) { return { a.x + b.x, a.y + b.y, a.z + b.z }; }
Vec operator-(Vec a, Vec b) { return { a.x - b.x, a.y - b.y, a.z - b.z }; }
Vec operator*(Vec a, float k) { return { a.x * k, a.y * k, a.z * k }; }
float dot(Vec a, Vec b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
Vec cross(Vec a, Vec b) { return { a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x }; }
Vec normalized(Vec a, Vec otherwise) {
  const float l = std::sqrt(dot(a, a));
  return l > 1e-12f ? a * (1 / l) : otherwise;
}
Vec point(const float (&m)[3][4], Vec p, float w) {
  return { m[0][0] * p.x + m[0][1] * p.y + m[0][2] * p.z + m[0][3] * w, m[1][0] * p.x + m[1][1] * p.y + m[1][2] * p.z + m[1][3] * w, m[2][0] * p.x + m[2][1] * p.y + m[2][2] * p.z + m[2][3] * w };
}
// The vectors that the plane with this normal cuts off.
Vec onPlane(Vec v, Vec n, Vec otherwise) { return normalized(v - n * dot(v, n), otherwise); }

// A list's values at a moment of a life, from 0 to 1.
template <size_t N> std::array<float, N> along(const std::vector<std::array<float, N>>& list, float at, float otherwise) {
  std::array<float, N> out;
  if (list.empty()) {
    out.fill(otherwise);
    return out;
  }
  const float place = std::clamp(at, 0.0f, 1.0f) * float(list.size() - 1);
  const size_t a = std::min(size_t(place), list.size() - 1), b = std::min(a + 1, list.size() - 1);
  for (size_t k = 0; k < N; ++k) {
    out[k] = list[a][k] + (list[b][k] - list[a][k]) * (place - float(a));
  }
  return out;
}
float along(const std::vector<float>& list, float at, float otherwise) {
  if (list.empty()) {
    return otherwise;
  }
  const float place = std::clamp(at, 0.0f, 1.0f) * float(list.size() - 1);
  const size_t a = std::min(size_t(place), list.size() - 1), b = std::min(a + 1, list.size() - 1);
  return list[a] + (list[b] - list[a]) * (place - float(a));
}
template <size_t N> std::array<float, N> between(const std::array<float, N>& a, const std::array<float, N>& b, float t) {
  std::array<float, N> out;
  for (size_t k = 0; k < N; ++k) {
    out[k] = a[k] + (b[k] - a[k]) * t;
  }
  return out;
}

// ---------------------------------------------------------------- turbulence

// Four random numbers from -1 to 1 on each corner of a grid that repeats.
struct Noise {
  static constexpr int kSize = 32;
  std::vector<std::array<float, 4>> corners = std::vector<std::array<float, 4>>(kSize * kSize * kSize);
  Noise() {
    std::mt19937 random(20250815);
    std::uniform_real_distribution<float> number(-1, 1);
    for (auto& c : corners) {
      for (float& x : c) {
        x = number(random);
      }
    }
  }
  const std::array<float, 4>& at(int x, int y, int z) const {
    constexpr int m = kSize - 1;
    return corners[size_t(((z & m) * kSize + (y & m)) * kSize + (x & m))];
  }
};

// How the noise changes along x, y and z. The fourth part of the place is the time, and 1 of it is a whole round.
Vec noiseSlope(const Noise& noise, Vec p, float time) {
  const float angle = (time - std::floor(time)) * 2 * kPi, u = std::cos(angle) * 0.5f + 0.5f, v = std::sin(angle) * 0.5f + 0.5f;
  const float weights[4] = { (1 - u) * (1 - v), u * (1 - v), (1 - u) * v, u * v };
  const float fx = std::floor(p.x), fy = std::floor(p.y), fz = std::floor(p.z), x = p.x - fx, y = p.y - fy, z = p.z - fz;
  const int m = Noise::kSize;
  const int ix = int(std::fmod(fx, float(m))), iy = int(std::fmod(fy, float(m))), iz = int(std::fmod(fz, float(m)));
  float c[8];
  for (int k = 0; k < 8; ++k) {
    const auto& n = noise.at(ix + (k & 1), iy + (k >> 1 & 1), iz + (k >> 2));
    c[k] = n[0] * weights[0] + n[1] * weights[1] + n[2] * weights[2] + n[3] * weights[3];
  }
  auto mix = [](float a, float b, float t) { return a + (b - a) * t; };
  return { mix(mix(c[1] - c[0], c[3] - c[2], y), mix(c[5] - c[4], c[7] - c[6], y), z),
           mix(mix(c[2] - c[0], c[3] - c[1], x), mix(c[6] - c[4], c[7] - c[5], x), z),
           mix(mix(c[4] - c[0], c[5] - c[1], x), mix(c[6] - c[2], c[7] - c[3], x), y) };
}

// The curl of three such noises. It swirls, and nowhere pushes the particles together.
Vec swirl(Vec p, float time) {
  static const Noise noise;
  const Vec fx = noiseSlope(noise, p + Vec(37.1f, 17.2f, 19.3f), time + 101.1f);
  const Vec fy = noiseSlope(noise, p + Vec(29.9f, 11.4f, 5.7f), time + 45.6f);
  const Vec fz = noiseSlope(noise, p + Vec(11.0f, 59.5f, 47.8f), time + 13.2f);
  // The desktop's shader takes the same differences, and calls the result the curl with this sign.
  return { fy.z - fz.y, fz.x - fx.z, fx.y - fy.x };
}

uint32_t packed(const std::array<float, 4>& rgba) {
  auto byte = [](float x) { return uint32_t(std::lround(std::clamp(x, 0.0f, 1.0f) * 255)); };
  return byte(rgba[3]) << 24 | byte(rgba[0]) << 16 | byte(rgba[1]) << 8 | byte(rgba[2]);
}
std::array<float, 4> unpacked(uint32_t c) { return { float(c >> 16 & 255) / 255, float(c >> 8 & 255) / 255, float(c & 255) / 255, float(c >> 24) / 255 }; }

} // namespace

uint64_t ParticlePreset::name() const {
  const float numbers[] = { float(most), perSecond, burstSeconds, fromMotion, fromNormal, coneDegrees, rotationDegrees, minLife, maxLife, gravity, drag, attractor[0], attractor[1], attractor[2], attractorRadius, attractorForce,
    float(restricted[0]), float(restricted[1]), float(restricted[2]), float(collides), restitution, thickness, float(turbulent), turbulenceForce, turbulenceFrequency, float(aligned), float(trail), float(spawnTexcoords), float(hideEmitter), trailLength,
    float(billboard), float(sheetMode), float(collision), float(flip), float(sheetRows), float(sheetColumns) };
  uint64_t h = XXH3_64bits(numbers, sizeof(numbers));
  auto add = [&](const auto& list) { h = XXH3_64bits_withSeed(list.data(), list.size() * sizeof(list[0]), h + 1); };
  add(minColor); add(maxColor); add(minSize); add(maxSize); add(minSpin); add(maxSpin); add(maxVelocity);
  return h;
}

// How many particles the time that has passed asks for.
uint32_t ParticleSystem::due(float seconds) {
  if (preset.perSecond >= float(preset.most)) {                        // so many that all of them are always there
    return uint32_t(std::max(preset.most, 0));
  }
  if (preset.burstSeconds > 0) {
    m_sinceBurst = m_sinceBurst < 0 ? preset.burstSeconds : m_sinceBurst + seconds;
    if (m_sinceBurst < preset.burstSeconds) {
      return 0;
    }
    seconds = std::min(m_sinceBurst, preset.burstSeconds * 4);
    m_sinceBurst = 0;
  }
  const float average = preset.perSecond * seconds;
  return average > 0 && average < 1e7f ? std::poisson_distribution<uint32_t>(double(average))(m_random) : 0;
}

bool ParticleSystem::spawn(const ParticleStep& s, const ParticleSource& from) {
  ParticleCorner c[3];
  if (!from.triangles || !from.triangle(std::min(uint32_t(random() * float(from.triangles)), from.triangles - 1), c)) {
    return false;
  }
  float w[3] = { random(), random(), random() };
  const float sum = std::max(w[0] + w[1] + w[2], 1e-6f);
  const Vec corner[3] = { Vec(c[0].place), Vec(c[1].place), Vec(c[2].place) };
  const Vec local = corner[0] * (w[0] / sum) + corner[1] * (w[1] / sum) + corner[2] * (w[2] / sum);
  std::array<float, 4> color = { 0, 0, 0, 0 };
  Particle p{};
  p.uv[2] = p.uv[3] = 1;
  if (preset.spawnTexcoords) {
    for (int k = 0; k < 2; ++k) {
      p.uv[k] = std::min({ c[0].uv[k], c[1].uv[k], c[2].uv[k] });
      p.uv[2 + k] = std::max({ c[0].uv[k], c[1].uv[k], c[2].uv[k] });
    }
  }
  for (int i = 0; i < 3; ++i) {
    const auto rgba = unpacked(c[i].color);
    for (size_t k = 0; k < 4; ++k) {
      color[k] += rgba[k] * w[i] / sum;
    }
  }
  p.seed = random();
  const Vec now = point(from.transform, local, 1), before = point(from.previous, local, 1);
  const Vec normal = normalized(point(from.transform, cross(corner[1] - corner[0], corner[2] - corner[0]), 0), { 0, 0, 1 });
  // A direction within the cone around the normal, with every part of the cone alike.
  const Vec side = normalized(cross(std::fabs(normal.x) < 0.9f ? Vec(1, 0, 0) : Vec(0, 1, 0), normal), { 1, 0, 0 }), other = cross(normal, side);
  const float cosine = 1 - random() * (1 - std::cos(preset.coneDegrees * kPi / 180)), sine = std::sqrt(std::max(1 - cosine * cosine, 0.0f)), angle = random() * 2 * kPi;
  const Vec way = side * (std::cos(angle) * sine) + other * (std::sin(angle) * sine) + normal * cosine;
  const float perSecond = s.seconds > 0 ? 1 / s.seconds : 0;
  ((now - before) * (perSecond * preset.fromMotion) + way * (preset.fromNormal * s.unit)).to(p.speed);
  (now + (before - now) * p.seed).to(p.place);
  p.life = p.left = std::max(preset.minLife + (preset.maxLife - preset.minLife) * p.seed, kShortestLife);
  p.rotation = (p.seed * 2 - 1) * preset.rotationDegrees * kPi / 180;
  p.color = packed(color);
  if (!std::isfinite(p.place[0] + p.place[1] + p.place[2] + p.speed[0] + p.speed[1] + p.speed[2])) {
    return false;
  }
  m_particles.push_back(p);
  return true;
}

// The particle meets what the eye saw at its place in the last frame. Things out of view stop nothing.
bool ParticleSystem::collide(const ParticleStep& s, Particle& p) const {
  const SeenSurfaces& seen = s.seen;
  if (!seen.data) {
    return false;
  }
  const float* m = seen.viewProj;
  const float w = p.place[0] * m[3] + p.place[1] * m[7] + p.place[2] * m[11] + m[15];
  if (!(w > 0)) {
    return false;
  }
  const float x = (p.place[0] * m[0] + p.place[1] * m[4] + p.place[2] * m[8] + m[12]) / w * 0.5f + 0.5f, y = 0.5f - (p.place[0] * m[1] + p.place[1] * m[5] + p.place[2] * m[9] + m[13]) / w * 0.5f;
  if (!(x >= 0 && x < 1 && y >= 0 && y < 1)) {
    return false;
  }
  const uint32_t px = uint32_t(x * float(seen.width)), py = uint32_t(y * float(seen.height));
  const uint32_t* const at = seen.data + (size_t(py) * seen.width + px) * 3;
  float distance;
  std::memcpy(&distance, at + 1, 4);
  if (!(distance > 0)) {
    return false;
  }
  auto part = [&](int k) { return std::max(float(int8_t(at[0] >> (k * 8) & 255)) / 127, -1.0f); };
  const Vec n = normalized({ part(0), part(1), part(2) }, { 0, 1, 0 });
  Vec speed(p.speed);
  if (dot(speed, n) >= 0) {
    return false;
  }
  // The middle of the place, on the surface that was seen there.
  const float u = (float(px) + 0.5f) / float(seen.width) * 2 - 1, v = 1 - (float(py) + 0.5f) / float(seen.height) * 2;
  const Vec ray((u - seen.projXY[2] * seen.forward) / seen.projXY[0], (v - seen.projXY[3] * seen.forward) / seen.projXY[1], seen.forward);
  const float* c = seen.camToWorld;
  const Vec there = Vec(c + 12) + (Vec(c) * ray.x + Vec(c + 4) * ray.y + Vec(c + 8) * ray.z) * distance;
  const float depth = dot(Vec(p.place) - there, n);
  if (!(depth < 0 && depth > -preset.thickness * s.unit)) {
    return false;
  }
  if (preset.collision == ParticlePreset::Bounce) {
    speed = (speed - n * (2 * dot(speed, n))) * std::clamp(preset.restitution, 0.0f, 1.0f);
  } else {
    speed = {};
    if (preset.collision == ParticlePreset::Kill) {
      p.left = 0;
    }
  }
  speed.to(p.speed);
  return true;
}

void ParticleSystem::move(const ParticleStep& s, Particle& p) const {
  const float at = 1 - p.left / p.life, dt = s.seconds;
  const Vec place(p.place), before(p.speed);
  Vec force = Vec(s.up) * (preset.gravity * s.unit);
  if (preset.turbulent) {
    const float frequency = preset.turbulenceFrequency * s.unit;
    force = force + swirl(place * frequency, s.time * frequency) * (preset.turbulenceForce * s.unit);
  }
  if (preset.attractorForce != 0) {
    const Vec to = Vec(preset.attractor) - place;
    const float square = std::max(dot(to, to), 1e-4f), reach = std::max(preset.attractorRadius * s.unit, 1e-3f);
    force = force + to * (preset.attractorForce * s.unit / (std::sqrt(square) * (1 + square / (reach * reach))));
  }
  const dxvk::ParticleDragStep drag = dxvk::particleDragStep(preset.drag, dt);
  (before * drag.velocityScale + force * drag.velocityIntegral).to(p.speed);
  float way[3], start[3], free[3];
  (before * drag.velocityIntegral + force * drag.accelerationIntegral).to(way);
  before.to(start);
  std::memcpy(free, p.speed, sizeof(free));
  const bool hit = preset.collides && collide(s, p);
  const auto limit = along(preset.maxVelocity, at, 0);
  for (int k = 0; k < 3; ++k) {
    const float most = limit[size_t(k)] * s.unit;
    if (preset.restricted[k]) {
      p.speed[k] = 0;
    }
    if (most > 0) {
      p.speed[k] = std::clamp(p.speed[k], -most, most);
    }
    p.place[k] += dxvk::particleDragDisplacement(way[k], start[k], p.speed[k], most, dt, hit || preset.restricted[k] || p.speed[k] != free[k]);
  }
  if (preset.aligned || preset.trail) {
    p.rotation = 0;
  } else {
    const float slow = along(preset.minSpin, at, 0), fast = along(preset.maxSpin, at, 0);
    p.rotation = std::fmod(p.rotation + (slow + (fast - slow) * p.seed) * dt, 2 * kPi);
  }
}

void ParticleSystem::step(const ParticleStep& s, const std::vector<ParticleSource>& sources, bool spawning) {
  for (Particle& p : m_particles) {
    move(s, p);
    p.left -= s.seconds;
  }
  m_particles.erase(std::remove_if(m_particles.begin(), m_particles.end(), [](const Particle& p) { return !(p.left > 0) || !std::isfinite(p.place[0] + p.place[1] + p.place[2]); }), m_particles.end());
  if (sources.empty() || !spawning || preset.most <= 0) {
    return;
  }
  const size_t room = size_t(preset.most) - std::min(m_particles.size(), size_t(preset.most));
  for (size_t n = std::min<size_t>(due(s.seconds), room); n; --n) {
    spawn(s, sources[std::min(size_t(random() * float(sources.size())), sources.size() - 1)]);
  }
}

void ParticleSystem::draw(const ParticleStep& s, std::vector<ParticleVertex>& vertices, std::vector<uint32_t>& indices) const {
  const float* const m = s.camToWorld;
  const Vec right(m), upwards(m + 4), eye(m + 12), up = normalized(Vec(s.up), { 0, 1, 0 });
  const int rows = std::max(preset.sheetRows, 1), columns = std::max(preset.sheetColumns, 1), pictures = rows * columns;
  for (const Particle& p : m_particles) {
    const float at = 1 - p.left / p.life;
    auto size = between(along(preset.minSize, at, 1), along(preset.maxSize, at, 1), p.seed);
    auto color = between(along(preset.minColor, at, 1), along(preset.maxColor, at, 1), p.seed);
    const auto own = unpacked(p.color);
    for (size_t k = 0; k < 4; ++k) {
      color[k] *= own[k];
    }
    if (color[3] < 1.0f / 255 || std::max(size[0], size[1]) < 0.001f) {
      continue;
    }
    size[0] *= s.unit;
    size[1] *= s.unit;
    const Vec place(p.place), speed(p.speed);

    Vec across = right, along_ = upwards;
    if (preset.billboard == ParticlePreset::UpAxisLocked) {
      across = normalized(cross(onPlane(normalized(eye - place, { 0, 0, 1 }), up, { 0, 0, 1 }), up), { 1, 0, 0 });
      along_ = up;
    } else if (preset.billboard == ParticlePreset::FaceCameraPosition) {
      const Vec n = normalized(place - eye, { 0, 0, 1 });
      along_ = onPlane(up, n, { 0, 0, 1 });
      across = normalized(cross(along_, n), { 1, 0, 0 });
    } else if (preset.billboard == ParticlePreset::FaceWorldUp) {
      across = onPlane(std::fabs(up.z) < 0.98f ? Vec(0, 0, 1) : Vec(1, 0, 0), up, { 1, 0, 0 });
      along_ = normalized(cross(up, across), { 0, 0, 1 });
    }

    // How large it is on the screen.
    auto onScreen = [&](Vec v, float (&out)[2]) {
      const float* c = s.viewProj;
      const float w = v.x * c[3] + v.y * c[7] + v.z * c[11] + c[15];
      out[0] = (v.x * c[0] + v.y * c[4] + v.z * c[8] + c[12]) / w * s.width;
      out[1] = (v.x * c[1] + v.y * c[5] + v.z * c[9] + c[13]) / w * s.height;
      return w > 0;
    };
    float a[2], b[2];
    if (onScreen(place, a) && onScreen(place + across * size[0] + along_ * size[1], b) && std::hypot(a[0] - b[0], a[1] - b[1]) <= s.fewestPixels) {
      continue;
    }

    float sine = std::sin(p.rotation), cosine = std::cos(p.rotation);
    if (preset.aligned) {
      sine = -dot(speed, across);
      cosine = dot(speed, along_);
      const float l = std::hypot(sine, cosine);
      sine = l > 1e-6f ? sine / l : 0;
      cosine = l > 1e-6f ? cosine / l : 1;
    }
    int picture = 0;
    if (preset.sheetMode != ParticlePreset::FromMaterial) {
      picture = std::min(int((preset.sheetMode == ParticlePreset::OverLife ? at : p.seed) * float(pictures)), pictures - 1);
    }
    const float cell[2] = { (p.uv[2] - p.uv[0]) / float(columns), (p.uv[3] - p.uv[1]) / float(rows) };
    const float first[2] = { p.uv[0] + float(picture % columns) * cell[0], p.uv[1] + float(picture / columns) * cell[1] };
    float flip[2] = { 1, 1 };
    if (preset.flip == ParticlePreset::Horizontal || preset.flip == ParticlePreset::Vertical) {
      flip[preset.flip == ParticlePreset::Vertical] = p.seed < 0.5f ? -1.0f : 1.0f;
    } else if (preset.flip == ParticlePreset::Both) {
      flip[0] = p.seed < 0.25f || (p.seed >= 0.5f && p.seed < 0.75f) ? -1.0f : 1.0f;
      flip[1] = p.seed < 0.5f ? -1.0f : 1.0f;
    }

    // The trail lies on the plane of the billboard, and is as long as the way of one frame. It is never longer than 1/30 of a second.
    const float moved[2] = { -dot(speed, across), -dot(speed, along_) }, pace = std::hypot(moved[0], moved[1]);
    const float ahead[2] = { pace > 0 ? moved[0] / pace : 0, pace > 0 ? moved[1] / pace : 1 }, stretch = pace * preset.trailLength * std::min(s.seconds, 1.0f / 30);
    static const float kQuad[4][2] = { { -0.5f, 0.5f }, { 0.5f, 0.5f }, { -0.5f, -0.5f }, { 0.5f, -0.5f } };
    static const float kTrail[8][2] = { { -0.5f, -0.5f }, { -0.5f, 0 }, { 0.5f, -0.5f }, { 0.5f, 0 }, { -0.5f, 0 }, { -0.5f, 0.5f }, { 0.5f, 0 }, { 0.5f, 0.5f } };
    static const uint32_t kOrder[18] = { 0, 1, 2, 2, 1, 3, 1, 4, 3, 3, 4, 6, 4, 5, 6, 6, 5, 7 };
    const uint32_t base = uint32_t(vertices.size()), shade = packed(color);
    for (int i = 0; i < (preset.trail ? 8 : 4); ++i) {
      const float* o = preset.trail ? kTrail[i] : kQuad[i];
      const float w = o[0] * size[0], h = o[1] * size[1] + (i >= 4 ? stretch : 0);
      const Vec shift = preset.trail ? across * (h * ahead[0] - w * ahead[1]) + along_ * (h * ahead[1] + w * ahead[0]) : across * (cosine * w - sine * h) + along_ * (sine * w + cosine * h);
      ParticleVertex v{};
      (place + shift).to(v.place);
      v.uv[0] = (o[0] * flip[0] + 0.5f) * cell[0] + first[0];
      v.uv[1] = ((preset.trail ? o[1] : -o[1]) * flip[1] + 0.5f) * cell[1] + first[1];
      v.color = shade;
      vertices.push_back(v);
    }
    for (int i = 0; i < (preset.trail ? 18 : 6); ++i) {
      indices.push_back(base + kOrder[i]);
    }
  }
}

// ---------------------------------------------------------------- dust

void Dust::step(const ParticleStep& s, float tanX, float tanY) {
  const DustPreset& p = preset;
  const size_t most = size_t(std::clamp(p.most, 0, kMost));
  const Vec eye(s.camToWorld + 12), right(s.camToWorld), up(s.camToWorld + 4), ahead = Vec(s.camToWorld + 8) * s.forward;
  if (m_grains.size() > most) {
    m_grains.resize(most);
  }
  const bool first = m_grains.empty();
  while (m_grains.size() < most) {
    m_grains.push_back({});
  }
  const float reach = std::max(p.reach, p.farthest) * s.unit, low = std::pow(std::max(p.nearest, 0.0f) * s.unit, 3.0f), high = std::pow(std::max(p.farthest, p.nearest + 1) * s.unit, 3.0f);
  for (Grain& g : m_grains) {
    const Vec away = Vec(g.place) - eye;
    if (!(g.left > 0) || dot(away, away) > reach * reach) {
      const float depth = std::cbrt(low + (high - low) * random());    // alike in every part of what the camera sees
      (eye + right * ((random() * 2 - 1) * tanX * depth) + up * ((random() * 2 - 1) * tanY * depth) + ahead * depth).to(g.place);
      Vec(random() * 2 - 1, random() * 2 - 1, random() * 2 - 1).to(g.speed);
      g.life = std::max(p.minLife + (p.maxLife - p.minLife) * random(), 0.05f);
      g.left = first ? g.life * random() : g.life;
      const float r = random();
      g.size = p.minSize + (p.maxSize - p.minSize) * r * r;
    }
    Vec speed = Vec(g.speed) + Vec(s.up) * (p.gravity * s.seconds);
    if (p.turbulence > 0) {
      speed = speed + swirl(Vec(g.place) * (p.frequency / s.unit), 0) * (p.turbulence * s.seconds);
    }
    const float pace = std::sqrt(dot(speed, speed));
    if (pace > p.topSpeed) {
      speed = speed * (std::max(p.topSpeed, 0.0f) / pace);
    }
    speed.to(g.speed);
    (Vec(g.place) + speed * (s.unit * s.seconds)).to(g.place);
    g.left -= s.seconds;
  }
}

void Dust::draw(const ParticleStep& s, float tanY, std::vector<ParticleVertex>& vertices, std::vector<uint32_t>& indices) const {
  const Vec eye(s.camToWorld + 12), right(s.camToWorld), up(s.camToWorld + 4), ahead = Vec(s.camToWorld + 8) * s.forward;
  for (const Grain& g : m_grains) {
    const float depth = dot(Vec(g.place) - eye, ahead), size = std::max(g.size, 0.1f);
    if (!(depth > 0) || !(g.left > 0)) {
      continue;
    }
    // It glitters as it turns, and fades in and out.
    float fade = 1 - std::fabs(g.left / g.life * 2 - 1);
    fade = fade * fade * (3 - 2 * fade);
    const float alpha = std::min(fade * preset.opacity * std::max(std::cos(preset.rotation * g.left / size) + 0.5f, 0.0f) / size, 0.97f);
    if (alpha < 1.0f / 255) {
      continue;
    }
    const float half = size / 1080 * tanY * depth;
    const uint32_t base = uint32_t(vertices.size()), color = packed({ 1, 1, 1, alpha });
    for (int i = 0; i < 4; ++i) {
      ParticleVertex v{};
      (Vec(g.place) + right * (i & 1 ? half : -half) + up * (i & 2 ? half : -half)).to(v.place);
      v.color = color;
      vertices.push_back(v);
    }
    for (uint32_t i : { 0u, 1u, 2u, 2u, 1u, 3u }) {
      indices.push_back(base + i);
    }
  }
}

} // namespace rpm
