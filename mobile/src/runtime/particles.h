// The particle system of Remix Plus (src/dxvk/rtx_render/rtx_particle_system.cpp), on the CPU. All lengths of a preset are in centimeters.
#pragma once
#include <array>
#include <cstdint>
#include <functional>
#include <random>
#include <vector>

namespace rpm {

// What rtx.particles.globalPreset.*, remixapi_InstanceInfoParticleSystemEXT and a mod's ParticleSystemAPI describe.
// The lists hold values over the life of a particle, from its birth to its end.
struct ParticlePreset {
  enum Billboard { FaceCamera, UpAxisLocked, FaceCameraPosition, FaceWorldUp };
  enum SheetMode { FromMaterial, OverLife, RandomPicture };
  enum Collision { Bounce, Stop, Kill };
  enum Flip { NoFlip, Horizontal, Vertical, Both };

  int most = 10000;
  float perSecond = 100, burstSeconds = 0;
  float fromMotion = 0, fromNormal = 0, coneDegrees = 0, rotationDegrees = 0;
  float minLife = 1, maxLife = 1;
  std::vector<std::array<float, 4>> minColor, maxColor;
  std::vector<std::array<float, 2>> minSize, maxSize;
  std::vector<float> minSpin, maxSpin;                                 // turns by this many radians per second, as the desktop does
  std::vector<std::array<float, 3>> maxVelocity;                       // 0 and below: no limit
  float gravity = 0, drag = 0;                                         // gravity points up, so a fall needs a negative one
  float attractor[3] = { 0, 0, 0 }, attractorRadius = 0, attractorForce = 0;
  bool restricted[3] = { false, false, false };
  bool collides = false;
  float restitution = 0.5f, thickness = 5;
  bool turbulent = false;
  float turbulenceForce = 5, turbulenceFrequency = 0.05f;
  bool aligned = false, trail = false, spawnTexcoords = false, hideEmitter = false;
  float trailLength = 1;
  int billboard = FaceCamera, sheetMode = FromMaterial, collision = Bounce, flip = NoFlip;
  int sheetRows = 1, sheetColumns = 1;

  uint64_t name() const;                                               // the same for equal presets
};

struct ParticleCorner { float place[3], uv[2]; uint32_t color; };      // of a triangle that emits. color: D3DCOLOR

// An object that emits.
struct ParticleSource {
  float transform[3][4], previous[3][4];
  uint32_t triangles = 0;
  std::function<bool(uint32_t, ParticleCorner (&)[3])> triangle;
};

// What the eye saw in the last frame, at a part of its size, for collisions.
struct SeenSurfaces {
  const uint32_t* data = nullptr;                                      // for each place a packed normal, the distance along the view, and the way to its place in the last frame
  uint32_t width = 0, height = 0;
  float viewProj[16], camToWorld[16], projXY[4], forward = 1;          // as in GpuFrame
};

struct ParticleStep {
  float seconds = 0, time = 0, unit = 1;                               // unit: how much a centimeter is in the game
  float up[3] = { 0, 1, 0 };
  float camToWorld[16], viewProj[16], forward = 1;                      // forward: whether the camera looks along its third axis or against it
  float width = 1, height = 1, fewestPixels = 2;                       // of the picture, to leave out what is too small to see
  SeenSurfaces seen;
};

struct ParticleVertex { float place[3], uv[2]; uint32_t color; };

class ParticleSystem {
public:
  explicit ParticleSystem(uint32_t seed) : m_random(seed) {}
  ParticlePreset preset;                                               // may change at any time

  // Moves the particles, and adds new ones on these objects.
  void step(const ParticleStep& s, const std::vector<ParticleSource>& sources, bool spawning);
  // Makes two triangles of each particle, or six with a trail.
  void draw(const ParticleStep& s, std::vector<ParticleVertex>& vertices, std::vector<uint32_t>& indices) const;
  size_t count() const { return m_particles.size(); }

private:
  struct Particle { float place[3], speed[3], uv[4], seed, rotation, left, life; uint32_t color; };
  float random() { return std::uniform_real_distribution<float>(0, 1)(m_random); }
  uint32_t due(float seconds);
  bool spawn(const ParticleStep& s, const ParticleSource& from);
  bool collide(const ParticleStep& s, Particle& p) const;
  void move(const ParticleStep& s, Particle& p) const;

  std::vector<Particle> m_particles;
  std::mt19937 m_random;
  float m_sinceBurst = -1;                                             // below 0: there was none yet
};

// Dust in the air around the camera (rtx.dust). Its sizes are in pixels of a picture with 1080 lines.
struct DustPreset {
  int most = 1000000;
  float nearest = 20, farthest = 400, reach = 2000;                    // from the camera, in centimeters. Beyond the reach, a grain starts anew
  float minLife = 3, maxLife = 6, minSize = 1, maxSize = 3, opacity = 0.5f;
  float gravity = -0.5f, topSpeed = 3, turbulence = 5, frequency = 0.05f, rotation = 5;   // turbulence: 0 for none
};

class Dust {
public:
  static constexpr int kMost = 8000;                                   // a phone cannot do more
  DustPreset preset;
  void step(const ParticleStep& s, float tanX, float tanY);            // of half the angle that the camera sees
  void draw(const ParticleStep& s, float tanY, std::vector<ParticleVertex>& vertices, std::vector<uint32_t>& indices) const;
  void clear() { m_grains.clear(); }

private:
  struct Grain { float place[3], speed[3], size, left, life; };
  float random() { return std::uniform_real_distribution<float>(0, 1)(m_random); }
  std::vector<Grain> m_grains;
  std::mt19937 m_random{ 1 };
};

} // namespace rpm
