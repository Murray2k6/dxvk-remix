// The free camera on its own: how it starts, flies, keeps its places and plays its paths. Exit code 0 = pass.
#include "../src/runtime/free_camera.h"

#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <filesystem>

namespace rpm { void logf(const char*, ...) {} }
using namespace rpm;

static int g_failed = 0;
static void check(bool ok, const char* what) {
  if (!ok) {
    std::printf("FAILED  %s\n", what);
    ++g_failed;
  }
}
static bool near(double a, double b, double by = 1e-3) { return std::abs(a - b) <= by; }

int main() {
  const std::filesystem::path folder = std::filesystem::temp_directory_path() / "remix_free_camera_test";
  std::filesystem::remove_all(folder);
  std::filesystem::create_directories(folder);

  // The game looks along -z of the world with a right-handed projection, from (1, 2, 3), and y is up.
  float place[16] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 1, 2, 3, 1 };
  FreeCamera::Game game{ place, false, 1.0f, false, 0.01f, folder.string() };
  FreeCameraOptions o;
  o.moveSmoothing = 0;
  FreeCamera camera;
  const double step = 0.05;

  check(!camera.update(o, game, step).active, "it is off at first");
  o.enable = true;
  FreeCamera::View v = camera.update(o, game, step);
  check(v.active && !v.cut && near(v.camToWorld[12], 1) && near(v.camToWorld[14], 3) && near(v.camToWorld[10], 1), "it starts where the game's camera is");

  CameraSteering s;
  s.forward = 1;
  camera.steer(s);
  v = camera.update(o, game, step);
  check(near(v.camToWorld[14], 3 - 200 * 0.01 * step), "forward is where the game looks, at the set speed");
  v = camera.update(o, game, step);
  check(near(v.camToWorld[14], 2.9), "it stops without input");

  s = {};
  s.lookRight = 900;
  camera.steer(s);
  v = camera.update(o, game, step);
  check(near(v.camToWorld[8], -1) && near(camera.status().heading, 0), "900 steps to the right are a quarter turn");
  s = {};
  s.lookDown = 450;
  camera.steer(s);
  camera.update(o, game, step);
  check(near(camera.status().tilt, -45, 0.01) && near(camera.status().lean, 0, 0.01), "looking down keeps the horizon level");

  place[12] = 9;
  v = camera.update(o, game, step);
  check(near(v.camToWorld[12], 1), "the game's camera does not move it");
  o.follow = true;
  camera.update(o, game, step);
  place[12] = 10;
  v = camera.update(o, game, step);
  check(near(v.camToWorld[12], 2), "it follows the game's camera when it is told to");
  o.follow = false;

  check(camera.command("lens.mm", "50"), "a lens");
  v = camera.update(o, game, step);
  check(near(camera.status().focalLength, 50, 0.01) && near(v.projectionScale, std::tan(0.5) / (12.0 / 50), 1e-3), "50 mm zoom the projection");

  check(camera.command("position.save", ""), "saves a position");
  const double saved = camera.status().place[0];
  camera.command("jump", "");
  v = camera.update(o, game, step);
  check(v.cut && near(v.camToWorld[12], 10), "jumps to the game's camera");
  camera.command("position.jump", "0");
  v = camera.update(o, game, step);
  check(v.cut && near(v.camToWorld[12], saved), "jumps to a saved position");
  camera.command("position.delete", "0");
  check(camera.status().positions.empty() && camera.command("position.back", "") && camera.status().positions.size() == 1, "brings a position back");
  check(!camera.command("position.jump", "abc") && !camera.command("path.open", "../x") && !camera.command("nonsense", "1"), "refuses what it does not know");

  camera.command("x", "0"); camera.command("y", "0"); camera.command("z", "0");
  camera.command("heading", "0"); camera.command("tilt", "0");
  camera.command("key", "");
  camera.command("x", "10");
  camera.command("key", "");
  CameraStatus now = camera.status();
  check(now.keys.size() == 2 && near(now.end, 3) && now.selected == 1, "a second key comes three seconds after the first");
  check(!camera.pathLines(1.7f).empty(), "the path is drawn");
  camera.command("seek", "1.5");
  v = camera.update(o, game, step);
  check(near(v.camToWorld[12], 5, 0.01), "the middle of the path");
  camera.command("seek", "0");
  camera.update(o, game, step);
  camera.command("play", "");
  int frames = 0;
  while (frames < 200 && (frames == 0 || camera.status().playing)) {
    v = camera.update(o, game, step);
    ++frames;
  }
  check(near(v.camToWorld[12], 10) && frames > 58 && frames < 64, "it plays the path in its time");
  for (int i = 1; i <= 20; ++i) {
    camera.command("key.time", std::to_string(3 + i * 0.1));
  }
  check(near(camera.status().end, 5), "a key moves in time");
  camera.command("undo", "");
  check(near(camera.status().end, 3), "one undo takes back a whole drag");
  camera.command("path.save", "");
  check(camera.status().files.size() == 1 && camera.status().saved, "saves the path");
  camera.command("path.new", "");
  check(camera.status().keys.empty(), "a new path");
  camera.command("path.open", camera.status().files[0]);
  check(camera.status().keys.size() == 2, "opens the path");

  camera.command("record", "");
  for (int i = 0; i < 40; ++i) {
    s = {};
    s.forward = 1;
    camera.steer(s);
    camera.update(o, game, step);
  }
  camera.command("record", "");
  now = camera.status();
  check(now.keys.size() >= 2 && now.keys.size() <= 10 && near(now.end, 2, 0.1), "a straight movement leaves out more than half of its 21 views");

  {
    FreeCamera other;                                                   // as after a restart of the game
    other.update(o, game, step);
    check(other.status().positions.size() == 1 && other.status().files.size() == 1, "positions and paths are still there after a restart");
  }

  o.blendBack = 1;
  o.enable = false;
  frames = 0;
  do {
    v = camera.update(o, game, step);
    ++frames;
  } while (v.active && frames < 100);
  check(frames > 18 && frames < 25 && near(v.camToWorld[12], 10), "it glides back to the game's camera");

  std::filesystem::remove_all(folder);
  if (!g_failed) {
    std::printf("free camera: flies, zooms, keeps places, plays and records paths as it should\n");
  }
  return g_failed != 0;
}
