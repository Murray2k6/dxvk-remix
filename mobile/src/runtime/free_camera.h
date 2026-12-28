// The free camera of Remix Plus: it flies through the scene, plays camera paths and has a lens of its own.
// The maths, the paths and the file formats are the desktop's own headers. documentation/FreeCamera.md describes them, and
// mobile/docs/FreeCamera.md the touch controls.
#pragma once
#include <memory>
#include <string>
#include <vector>

namespace rpm {

struct FreeCameraOptions {
  bool enable = false, lock = false, invertY = false;
  float startOffset[3] = { 0, 0, 0 }, startYaw = 0, startPitch = 0;
  float speed = 200, turningSpeed = 1;                                  // game units per second, half turns per second
  bool follow = false, keepLevel = true, levelForward = false;
  float moveSmoothing = 0.08f, turnSmoothing = 0, sensitivity = 0.1f, blendBack = 0;
  int worldUp = 0;                                                      // 0: rtx.zUp, 1: Y, 2: Z
  float glideSeconds = 1.5f, secondsBetweenKeys = 3;
  bool showPath = true;
  bool shake = false;
  int shakeMode = 3, shakePeriod = 20;
  float shakeAmplitude = 2;
  std::string folder;                                                   // empty: CameraPaths in the first data folder
};

// What the fingers do. The first ones are held, from -1 to 1. The look adds up, in the desktop's mouse steps.
struct CameraSteering {
  float right = 0, up = 0, forward = 0, roll = 0, zoom = 0, faster = 0;
  float lookRight = 0, lookDown = 0;
};

struct CameraKey {
  double time = 0, passes = 0;                                          // its own time, and when the camera passes it
  int arrival = 0;                                                      // 0 on a curve, 1 in a straight line, 2 with a cut
  float ease = 0, fieldOfView = 60;                                     // degrees
  double place[3] = {};
};
struct CameraLine { float x0, y0, x1, y1; int kind; };                  // 0 the path, 1 a key, 2 the selected key, 3 the playhead

// A piece of the light debug view. 0 a sphere, 1 a spot light, 2 a rectangle, 3 a disk, 4 the direction of a distant light (x1 and y1), 5 its reach.
struct LightLine { float x0, y0, x1, y1; uint32_t kind; float color[3]; };

struct CameraStatus {
  bool active = false;                                                  // the picture is the free camera's
  bool playing = false, recording = false, gliding = false, closed = false, constantSpeed = false, loops = false, canUndo = false, canRedo = false, saved = true, canBringBack = false;
  float eyeHeight = 0;                                                  // of the camera that the picture is made with, along the world's up
  double recorded = 0, playhead = 0, start = 0, end = 0;
  float playbackSpeed = 1, speedFactor = 1;
  int selected = -1;
  std::vector<CameraKey> keys;
  std::vector<std::string> positions, files;
  double place[3] = {};
  float heading = 0, tilt = 0, lean = 0, fieldOfView = 60, focalLength = 35;
  bool ownLens = false, keepsSize = false, ownFocus = false;
  float subjectMeters = 5, focusMeters = 5, fNumber = 2.8f;
  std::string pathName, message;                                        // what happened last
  unsigned messages = 0;                                                // goes up with each message
};

class FreeCamera {
public:
  FreeCamera();
  ~FreeCamera();

  struct Game {
    const float* camToWorld;                                            // rows: right, up, back or forward, place
    bool leftHanded;
    float fieldOfView;                                                  // vertical, in radians
    bool zUp;
    float sceneScale;
    std::string dataFolder;
  };
  struct View {
    bool active = false, cut = false;
    float camToWorld[16];
    float projectionScale = 1;                                          // for the projection's x and y scale
    float shownFieldOfView = 1;
  };
  // Moves the camera by one frame.
  View update(const FreeCameraOptions& options, const Game& game, double seconds);

  bool flying() const;
  void steer(const CameraSteering& steering);
  // Does what a button of the menu says. mobile/docs/FreeCamera.md lists the commands.
  // Returns false for an unknown command or a value that cannot be read.
  bool command(const std::string& name, const std::string& value);
  CameraStatus status() const;
  // The path as lines over the picture, from 0 to 1 across it.
  std::vector<CameraLine> pathLines(float aspect) const;

private:
  struct Impl;
  std::unique_ptr<Impl> m;
};

} // namespace rpm
