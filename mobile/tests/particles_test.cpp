// The particle system on its own: how particles start, move, end and look. Exit code 0 = pass.
#include "../src/runtime/particles.h"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>

using namespace rpm;

static int g_failed = 0;
static void check(bool ok, const char* what) {
  if (!ok) {
    std::printf("FAILED  %s\n", what);
    ++g_failed;
  }
}

static ParticleStep view() {
  ParticleStep s;
  s.seconds = 1 / 60.0f;
  s.width = s.height = 1000;
  s.fewestPixels = 0;
  const float one[16] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 }, ahead[16] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 1, 0, 0, 0, 0 };
  std::memcpy(s.camToWorld, one, sizeof(one));                         // looks along z
  std::memcpy(s.viewProj, ahead, sizeof(ahead));
  return s;
}

// A small triangle at (0, 0, 10) that faces up.
static std::vector<ParticleSource> floorSource() {
  ParticleSource f{};
  for (int k = 0; k < 3; ++k) {
    f.transform[k][k] = f.previous[k][k] = 1;
  }
  f.transform[2][3] = f.previous[2][3] = 10;
  f.triangles = 1;
  f.triangle = [](uint32_t, ParticleCorner (&c)[3]) {
    const float places[3][3] = { { 0, 0, 0 }, { 0, 0, 0.001f }, { 0.001f, 0, 0 } };
    for (int i = 0; i < 3; ++i) {
      std::memcpy(c[i].place, places[i], 12);
      c[i].uv[0] = i == 1 ? 0.5f : 0.25f;
      c[i].uv[1] = i == 2 ? 1.0f : 0.5f;
      c[i].color = 0xffffffff;
    }
    return true;
  };
  return { f };
}

struct Look {
  std::vector<ParticleVertex> vertices;
  std::vector<uint32_t> indices;
  float middle(int axis) const {
    float sum = 0;
    for (const auto& v : vertices) {
      sum += v.place[axis];
    }
    return sum / float(vertices.size());
  }
};
static Look look(const ParticleSystem& s, const ParticleStep& v) {
  Look l;
  s.draw(v, l.vertices, l.indices);
  return l;
}

// One particle that lives long, and its height after this many steps.
static float heightAfter(ParticlePreset p, int steps, const SeenSurfaces* seen = nullptr) {
  p.most = 1;
  p.perSecond = 1;
  p.minLife = p.maxLife = 100;
  p.minSize = p.maxSize = { { 1, 1 } };
  ParticleSystem s(1);
  s.preset = p;
  ParticleStep v = view();
  if (seen) {
    v.seen = *seen;
  }
  s.step(v, floorSource(), true);
  for (int i = 0; i < steps; ++i) {
    s.step(v, {}, true);
  }
  check(s.count() == 1, "one particle");
  return look(s, v).middle(1);
}

int main() {
  ParticlePreset p;
  p.fromNormal = 6;
  check(std::fabs(heightAfter(p, 60) - 6) < 0.05f, "it flies along the normal");
  ParticlePreset fall = p;
  fall.gravity = -10;
  check(std::fabs(heightAfter(fall, 60) - 1) < 0.3f, "gravity below zero pulls it down");
  ParticlePreset drag = p;
  drag.drag = 2;
  check(std::fabs(heightAfter(drag, 60) - 3 * (1 - std::exp(-2.0f))) < 0.05f, "drag slows it");
  ParticlePreset slow = p;
  slow.maxVelocity = { { 100, 2, 100 } };
  check(std::fabs(heightAfter(slow, 60) - 2) < 0.05f, "the top speed holds");
  ParticlePreset still = p;
  still.restricted[1] = true;
  check(std::fabs(heightAfter(still, 60)) < 0.05f, "no motion along an axis");
  ParticlePreset pulled;
  pulled.attractor[1] = 5;
  pulled.attractor[2] = 10;
  pulled.attractorRadius = 100;
  pulled.attractorForce = 2;
  check(heightAfter(pulled, 60) > 0.8f, "the attractor pulls");

  // A floor 2 below, as the eye saw it: the distance along z, and a normal that points up.
  std::vector<uint32_t> table(64 * 64 * 3);
  for (uint32_t y = 0; y < 64; ++y) {
    for (uint32_t x = 0; x < 64; ++x) {
      const float v = 1 - (float(y) + 0.5f) / 64 * 2, z = v < 0 ? -2 / v : 0;
      table[(y * 64 + x) * 3] = 127u << 8;
      std::memcpy(&table[(y * 64 + x) * 3 + 1], &z, 4);
    }
  }
  SeenSurfaces seen;
  seen.data = table.data();
  seen.width = seen.height = 64;
  std::memcpy(seen.viewProj, view().viewProj, sizeof(seen.viewProj));
  std::memcpy(seen.camToWorld, view().camToWorld, sizeof(seen.camToWorld));
  seen.projXY[0] = seen.projXY[1] = 1;
  seen.projXY[2] = seen.projXY[3] = 0;
  ParticlePreset drop;
  drop.gravity = -10;
  drop.thickness = 2;
  const float through = heightAfter(drop, 90, &seen);
  drop.collides = true;
  drop.collision = ParticlePreset::Stop;
  const float stopped = heightAfter(drop, 90, &seen);
  drop.collision = ParticlePreset::Bounce;
  const float bounced = heightAfter(drop, 55, &seen);
  check(through < -9 && stopped > -2.6f && stopped < -1.9f && bounced > -2, "it stops at what is in the picture");

  ParticlePreset life;
  life.minLife = life.maxLife = 0.5f;
  life.perSecond = 600;
  life.minSize = life.maxSize = { { 2, 2 }, { 0, 0 } };
  life.minColor = life.maxColor = { { 1, 0, 0, 1 }, { 0, 0, 1, 1 } };
  ParticleSystem s(7);
  s.preset = life;
  const ParticleStep v = view();
  for (int i = 0; i < 120; ++i) {
    s.step(v, floorSource(), true);
  }
  check(s.count() > 240 && s.count() < 360, "as many as the rate and the life ask for");
  for (int i = 0; i < 27; ++i) {
    s.step(v, floorSource(), false);
  }
  const Look late = look(s, v);
  check(!late.vertices.empty() && std::fabs(late.vertices[0].place[0] - late.vertices[1].place[0]) < 0.3f && (late.vertices[0].color & 255) > 200, "it shrinks and changes its color until its end");
  for (int i = 0; i < 6; ++i) {
    s.step(v, floorSource(), false);
  }
  check(s.count() == 0, "it ends");

  ParticlePreset burst;
  burst.burstSeconds = 0.5f;
  burst.perSecond = 200;
  burst.minLife = burst.maxLife = 10;
  ParticleSystem b(3);
  b.preset = burst;
  b.step(v, floorSource(), true);
  const size_t first = b.count();
  for (int i = 0; i < 25; ++i) {
    b.step(v, floorSource(), true);
  }
  check(first > 60 && first < 140 && b.count() == first, "bursts");
  ParticlePreset full;
  full.most = 50;
  full.perSecond = 50;
  ParticleSystem f(4);
  f.preset = full;
  f.step(v, floorSource(), true);
  check(f.count() == 50, "a rate as high as the limit keeps all of them there");

  ParticlePreset sheet;
  sheet.most = 1;
  sheet.perSecond = 1;
  sheet.spawnTexcoords = true;
  sheet.minSize = sheet.maxSize = { { 1, 1 } };
  ParticleSystem t(5);
  t.preset = sheet;
  t.step(v, floorSource(), true);
  Look l = look(t, v);
  check(l.vertices.size() == 4 && l.indices.size() == 6 && l.vertices[0].uv[0] == 0.25f && l.vertices[1].uv[0] == 0.5f && l.vertices[0].uv[1] == 0.5f && l.vertices[2].uv[1] == 1, "the emitter's texture coordinates");
  t.preset.spawnTexcoords = false;
  t.preset.sheetMode = ParticlePreset::OverLife;
  t.preset.sheetRows = t.preset.sheetColumns = 2;
  t.preset.trail = true;
  l = look(t, v);
  check(l.vertices.size() == 8 && l.indices.size() == 18, "a trail");

  ParticlePreset many;
  many.most = 10000;
  many.perSecond = 10000;
  many.turbulent = true;
  many.minSize = many.maxSize = { { 1, 1 } };
  ParticleSystem m(6);
  m.preset = many;
  m.step(v, floorSource(), true);
  const auto start = std::chrono::steady_clock::now();
  for (int i = 0; i < 20; ++i) {
    m.step(v, floorSource(), true);
    l = {};
    m.draw(v, l.vertices, l.indices);
  }
  std::printf("particles: %s, 10000 of them with turbulence take %.1f ms\n", g_failed ? "WRONG" : "start, move, collide and end as they should", std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count() / 20);
  return g_failed != 0;
}
