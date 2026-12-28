// The free camera's movement, paths, saved positions and lens. It follows rtx_free_camera.cpp and rtx_camera_path_editor.cpp.
#include "free_camera.h"
#include "float_from_chars.h"
#include "dxvk/rtx_render/rtx_camera_path.h"
#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>

namespace rpm {
void logf(const char* fmt, ...) __attribute__((format(printf, 1, 2)));

using namespace dxvk;
using namespace dxvk::free_camera;
namespace {

constexpr double kDegree = kDegreesToRadians;
// A longer frame, such as a loading hitch, moves the camera no further than this.
constexpr double kMaxStepSeconds = 0.1;
// How many times as fast or as long the speed and the lens get in a second with a held button.
constexpr double kSpeedRate = 2.5, kZoomRate = 1.6;
constexpr double kRecordInterval = 0.1, kMaxRecordSeconds = 600.0, kMaxPathSeconds = 3600.0;
// How far a recorded path may be from the recorded movement.
constexpr double kRecordedDistanceMeters = 0.02, kRecordedAngle = 0.25 * kDegree;
// A larger step to the first view of a path is a cut.
constexpr double kJumpMeters = 2.0, kJumpAngle = 20.0 * kDegree;
constexpr double kPreviewNearMeters = 0.05, kPreviewCameraMeters = 0.25;
constexpr const char* kPositionsFile = "Saved Positions.txt";
constexpr const char* kPathSuffix = ".campath";

std::string format(const char* f, ...) __attribute__((format(printf, 1, 2)));
std::string format(const char* f, ...) {
  char b[512];
  va_list a;
  va_start(a, f);
  std::vsnprintf(b, sizeof(b), f, a);
  va_end(a);
  return b;
}

double lengthOf(const Vector3d& v) { return std::sqrt(dot(v, v)); }

bool readFile(const std::filesystem::path& path, std::string& text) {
  std::error_code error;
  const uintmax_t size = std::filesystem::file_size(path, error);
  if (error || size > 64 * 1024 * 1024) {
    return false;
  }
  std::ifstream file(path, std::ios::binary);
  text.assign(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
  return file.good() || file.eof();
}

// Writes beside the file first, so that a full disk does not cost the old one.
bool writeFile(const std::filesystem::path& path, const std::string& text) {
  std::error_code error;
  std::filesystem::create_directories(path.parent_path(), error);
  std::filesystem::path beside = path;
  beside += ".new";
  {
    std::ofstream file(beside, std::ios::binary | std::ios::trunc);
    file.write(text.data(), std::streamsize(text.size()));
    file.close();
    if (!file) {
      std::filesystem::remove(beside, error);
      return false;
    }
  }
  std::filesystem::rename(beside, path, error);
  if (error) {
    std::filesystem::remove(beside, error);
    return false;
  }
  return true;
}

} // namespace

struct FreeCamera::Impl {
  enum class State { Off, Flying, BlendingBack };
  struct Glide { CameraShot start, end; double seconds, time; };

  FreeCameraOptions o;
  Game game{};
  State state = State::Off;
  CameraPose pose;
  ViewConvention convention;
  Vector3d startUp{ 0, 1, 0 };
  double gameFieldOfView = 1, lastStep = 0;
  TrackedMovement gameMovement;
  bool wasLevel = false, jumps = false, cutsNext = false;

  CameraSteering steering;
  SmoothedSpeed moveRight, moveUp, moveForward;
  SmoothedTurn turnRight, tiltUp, rollRight;
  double speedFactor = 1;
  std::optional<double> fieldOfView;
  bool keepsSize = false, ownFocus = false;
  double subjectMeters = 5, focusMeters = 5, fNumber = 2.8;

  std::optional<Glide> glide;
  CameraPose blendStart;
  double blendStartFieldOfView = 1, blendSeconds = 0, blendTime = 0;
  unsigned shakeFrame = 0, turnFrame = 0;

  std::vector<SavedPosition> positions;
  std::optional<std::pair<size_t, SavedPosition>> deleted;
  std::string loadedFolder;

  CameraPath path;
  CameraPathSampler sampler;
  std::vector<double> passes;
  PathHistory history;
  std::string editing;                                                  // the command whose changes are one step to undo
  double playhead = 0, playbackSpeed = 1;
  bool playing = false, goesToPlayhead = false, startsPlaying = false, saved = true;
  bool recording = false;
  double recorded = 0;
  std::vector<PathKey> recordedKeys;
  std::optional<size_t> selected;
  std::vector<std::string> files;
  std::string message;
  unsigned messages = 0;

  void say(const std::string& text) {
    message = text;
    ++messages;
  }

  bool isZUp() const { return o.worldUp == 0 ? game.zUp : o.worldUp == 2; }
  Vector3d worldUp() const { return worldUpFor(isZUp(), startUp); }
  double meter() const { return 100.0 * std::max(double(game.sceneScale), 1e-6); }
  WorldInfo worldInfo() const { return WorldInfo{ isZUp(), convention.mirror, double(game.sceneScale) }; }
  double currentFieldOfView() const { return fieldOfView.value_or(gameFieldOfView); }
  double projectionScale() const { return fieldOfView && gameFieldOfView > 1e-3 ? projectionScaleFor(gameFieldOfView, *fieldOfView) : 1.0; }

  std::filesystem::path folder() const {
    const std::filesystem::path own = o.folder.empty() ? "CameraPaths" : o.folder;
    return own.is_relative() ? std::filesystem::path(game.dataFolder) / own : own;
  }

  // ---- the lens and the view

  void setFieldOfView(double to) {
    const double from = currentFieldOfView();
    to = std::clamp(to, kMinFieldOfView, kMaxFieldOfView);
    if (keepsSize) {
      const double distance = sameSizeDistance(subjectMeters, from, to);
      pose.position += ((subjectMeters - distance) * meter()) * axesOf(pose, convention).forward;
      subjectMeters = distance;
    }
    fieldOfView = to;
  }

  CameraShot shot() const {
    CameraShot s;
    s.pose = pose;
    s.lens.fieldOfView = currentFieldOfView();
    s.lens.hasFocus = ownFocus;
    s.lens.focusMeters = focusMeters;
    s.lens.fNumber = fNumber;
    return s;
  }

  void setShot(const CameraShot& s) {
    pose = s.pose;
    fieldOfView = std::clamp(s.lens.fieldOfView, kMinFieldOfView, kMaxFieldOfView);
    if (s.lens.hasFocus) {
      ownFocus = true;
      focusMeters = s.lens.focusMeters;
      fNumber = s.lens.fNumber;
    }
  }

  void stopMotion() {
    steering = {};
    moveRight = moveUp = moveForward = {};
    turnRight = tiltUp = rollRight = {};
  }

  void goTo(const CameraShot& to, double seconds) {
    stopMotion();
    stopPath();
    glide = Glide{ shot(), to, seconds, 0.0 };
  }

  bool advanceGlide(double seconds) {
    const bool isJump = glide->seconds <= 0;
    if (!isJump && (steering.right != 0 || steering.up != 0 || steering.forward != 0)) {
      // The user takes over.
      glide.reset();
      return false;
    }
    glide->time += seconds;
    const double part = isJump ? 1.0 : std::min(glide->time / glide->seconds, 1.0);
    setShot(blendShot(glide->start, glide->end, easeInOut(part)));
    if (part >= 1) {
      glide.reset();
    }
    stopMotion();
    return isJump;
  }

  void jumpTo(const Matrix4d& gameView) {
    pose = poseFromViewToWorld(gameView, convention);
    startUp = gameView[1].xyz();
    levelHorizon(pose, worldUp(), convention);
    stopMotion();
  }

  void fly(double seconds) {
    if (o.keepLevel && !wasLevel) {
      levelHorizon(pose, worldUp(), convention);
    }
    wasLevel = o.keepLevel;
    if (o.lock) {
      stopMotion();
      return;
    }
    if (steering.faster != 0) {
      speedFactor = std::clamp(speedFactor * std::pow(kSpeedRate, steering.faster * seconds), 0.001, 1000.0);
    }
    if (steering.zoom != 0) {
      setFieldOfView(fieldOfViewOf(focalLengthOf(currentFieldOfView()) * std::pow(kZoomRate, steering.zoom * seconds)));
    }
    const double speed = double(game.sceneScale) * o.speed * speedFactor;
    // A zoomed view turns slower, so the picture moves at about the same speed.
    const double look = o.sensitivity * kDegree / std::max(projectionScale(), 1.0), tiltSign = o.invertY ? -1.0 : 1.0;
    CameraMotion motion;
    motion.moveRight = moveRight.advance(steering.right * speed, seconds, o.moveSmoothing);
    motion.moveUp = moveUp.advance(steering.up * speed, seconds, o.moveSmoothing);
    motion.moveForward = moveForward.advance(steering.forward * speed, seconds, o.moveSmoothing);
    motion.turnRight = turnRight.advance(steering.lookRight * look, 0, seconds, o.turnSmoothing);
    motion.tiltUp = tiltUp.advance(-tiltSign * steering.lookDown * look, 0, seconds, o.turnSmoothing);
    motion.rollRight = rollRight.advance(0, 0.5 * steering.roll * kPi * o.turningSpeed, seconds, o.turnSmoothing);
    // Without a new frame of the menu there is no new input.
    steering = {};
    moveCamera(pose, motion, MoveRules{ o.keepLevel, o.levelForward }, worldUp(), convention);
  }

  // ---- the path

  void rebuild() {
    sampler = CameraPathSampler(path, worldUp(), convention);
    passes.resize(path.keys.size());
    for (size_t i = 0; i < passes.size(); ++i) {
      passes[i] = sampler.getPassTime(i);
    }
    if (selected && *selected >= path.keys.size()) {
      selected.reset();
    }
    playhead = std::clamp(playhead, sampler.getStart(), sampler.getEnd());
  }

  // A slider changes the path many times. Those are one step to undo, until another command comes.
  template <typename Change>
  void change(const std::string& name, Change&& fn) {
    if (name.empty() || name != editing) {
      history.store(path);
    }
    editing = name;
    fn();
    saved = false;
    rebuild();
  }

  void setPath(const CameraPath& to) {
    change("", [&] { path = to; });
    playing = goesToPlayhead = false;
    selected.reset();
    playhead = sampler.getStart();
  }

  void movePlayhead(double time) {
    playing = false;
    playhead = std::clamp(time, sampler.getStart(), sampler.getEnd());
    goesToPlayhead = true;
  }

  void stopPath() {
    playing = goesToPlayhead = false;
    if (recording) {
      finishRecording();
    }
  }

  std::optional<CameraShot> advancePath(double seconds, bool& cut) {
    if (sampler.isEmpty()) {
      playing = goesToPlayhead = false;
      return std::nullopt;
    }
    if (goesToPlayhead || (playing && startsPlaying)) {
      goesToPlayhead = startsPlaying = false;
      const CameraShot to = sampler.at(playhead);
      const Vector3d turn = rotationVectorOf(conjugate(pose.orientation) * to.pose.orientation);
      cut = lengthOf(to.pose.position - pose.position) > kJumpMeters * meter() || lengthOf(turn) > kJumpAngle;
      return to;
    }
    if (!playing) {
      return std::nullopt;
    }
    const double start = sampler.getStart(), end = sampler.getEnd();
    double time = playhead + seconds * playbackSpeed;
    if (time >= end && path.loops && end > start) {
      time = start + std::fmod(time - start, end - start);
      cut = !sampler.isClosed() || sampler.hasCutBetween(playhead, end) || sampler.hasCutBetween(start, time);
    } else {
      time = std::min(time, end);
      cut = sampler.hasCutBetween(playhead, time);
      playing = time < end;
    }
    playhead = time;
    return sampler.at(time);
  }

  void record(double seconds) {
    if (!recording) {
      return;
    }
    recorded += seconds;
    if (recorded >= recordedKeys.back().time + kRecordInterval) {
      PathKey key;
      key.time = recorded;
      key.shot = shot();
      recordedKeys.push_back(key);
    }
    if (recorded >= kMaxRecordSeconds) {
      finishRecording();
    }
  }

  void finishRecording() {
    recording = false;
    if (recorded >= recordedKeys.back().time + kMinKeyGap) {
      PathKey key;
      key.time = recorded;
      key.shot = shot();
      recordedKeys.push_back(key);
    }
    if (recordedKeys.size() < 2) {
      return;
    }
    ThinningLimits limits;
    limits.distance = kRecordedDistanceMeters * meter();
    limits.angle = kRecordedAngle;
    CameraPath made;
    made.name = path.name;
    made.keys = thinKeys(recordedKeys, limits, worldUp(), convention);
    recordedKeys.clear();
    setPath(made);
    say("Your movement is now a camera path.");
  }

  // ---- files

  void loadFiles() {
    const std::filesystem::path at = folder();
    if (game.dataFolder.empty() && at.is_relative()) {
      return;
    }
    if (loadedFolder == at.string()) {
      return;
    }
    loadedFolder = at.string();
    positions.clear();
    deleted.reset();
    std::error_code error;
    std::string text;
    if (std::filesystem::exists(at / kPositionsFile, error)) {
      WorldInfo world;
      const std::string problem = readFile(at / kPositionsFile, text) ? readSavedPositions(text, positions, world) : "The file cannot be opened.";
      if (!problem.empty()) {
        logf("the saved positions in %s could not be read: %s", loadedFolder.c_str(), problem.c_str());
        say("The saved positions could not be read. " + problem + " Saving a position replaces the file.");
      }
    }
    listFiles();
  }

  void listFiles() {
    files.clear();
    std::error_code error;
    for (std::filesystem::directory_iterator it(folder(), error), end; !error && it != end; it.increment(error)) {
      if (it->path().extension() == kPathSuffix) {
        files.push_back(it->path().stem().string());
      }
    }
    std::sort(files.begin(), files.end());
  }

  void storePositions() {
    if (!writeFile(folder() / kPositionsFile, writeSavedPositions(positions, worldInfo()))) {
      say("The positions could not be written. They last until the game closes.");
    }
  }

  // Returns "Path 1", or the first number that is free.
  template <typename Taken>
  static std::string freeName(const char* kind, Taken&& taken) {
    for (int n = 1;; ++n) {
      const std::string name = format("%s %d", kind, n);
      if (!taken(name)) {
        return name;
      }
    }
  }

  void savePath() {
    std::string name = path.name;
    if (name.empty()) {
      name = freeName("Path", [&](const std::string& n) { return std::find(files.begin(), files.end(), n) != files.end(); });
    }
    path.name = name;
    if (writeFile(folder() / (name + kPathSuffix), writeCameraPath(path, worldInfo()))) {
      saved = true;
      say("Saved as \"" + name + "\".");
    } else {
      say("The path could not be saved in " + folder().string() + ".");
    }
    listFiles();
  }

  void openPath(const std::string& name) {
    std::string text, problem = "The file cannot be opened.";
    CameraPath read;
    WorldInfo world = worldInfo();
    if (readFile(folder() / (name + kPathSuffix), text)) {
      problem = readCameraPath(text, read, world);
    }
    if (!problem.empty()) {
      say("\"" + name + "\" was not opened. " + problem);
      return;
    }
    read.name = name;
    setPath(read);
    saved = true;
    const WorldInfo here = worldInfo();
    say("\"" + name + "\" is open." + (world.zUp != here.zUp || world.mirror != here.mirror ? " It was saved in a game with other directions, so the view may be tilted or mirrored."
      : std::abs(world.sceneScale / here.sceneScale - 1.0) > 0.01 ? " It was saved with another scene scale, so it may be too large or too small for this game." : ""));
  }

  // ---- a frame

  void start(const Matrix4d& gameView) {
    state = State::Flying;
    jumpTo(gameView);
    jumps = false;
    glide.reset();
    speedFactor = 1;
    fieldOfView.reset();
    keepsSize = ownFocus = false;
    rebuild();
  }

  void stop() {
    stopPath();
    state = State::Off;
    glide.reset();
    stopMotion();
  }

  Matrix4d shaken(const Matrix4d& view) {
    if (!o.shake) {
      shakeFrame = 0;
      return view;
    }
    const unsigned period = unsigned(std::max(o.shakePeriod, 1));
    const double turns = kPi / period, offset = std::sin(double(shakeFrame) * turns);
    double right = 0, forward = 0, yaw = 0, pitch = 0;
    switch (o.shakeMode) {
    case 0: right = o.shakeAmplitude * game.sceneScale * offset; break;
    case 1: forward = o.shakeAmplitude * game.sceneScale * offset; break;
    case 2: yaw = o.shakeAmplitude * 0.05 * offset; break;
    case 3: pitch = o.shakeAmplitude * 0.05 * offset; break;
    default: yaw = o.shakeAmplitude * 0.05 * double(turnFrame) * turns; break;
    }
    ++turnFrame;
    shakeFrame = (shakeFrame + 1) % (2 * period);
    Matrix4d result = view;
    result[3] = Vector4d(0.0);
    result *= yawPitchRotation(yaw, pitch);
    result[3] = view[3] + result[0] * right + result[2] * forward;
    return result;
  }

  View update(const FreeCameraOptions& options, const Game& now, double seconds) {
    o = options;
    game = now;
    View view;
    std::memcpy(view.camToWorld, now.camToWorld, sizeof(view.camToWorld));
    view.shownFieldOfView = now.fieldOfView;
    Matrix4d gameView;
    for (int r = 0; r < 4; ++r) {
      for (int c = 0; c < 4; ++c) {
        gameView[r][c] = double(now.camToWorld[r * 4 + c]);
      }
    }
    const auto give = [&](const Matrix4d& m) {
      for (int r = 0; r < 4; ++r) {
        for (int c = 0; c < 4; ++c) {
          view.camToWorld[r * 4 + c] = float(m[r][c]);
        }
      }
    };
    if (!o.enable && state == State::Off) {
      if (o.shake) {
        give(shaken(gameView));
        view.active = true;
      }
      return view;
    }

    seconds = std::clamp(seconds, 0.0, kMaxStepSeconds);
    loadFiles();
    if (o.enable && state == State::Flying) {
      record(lastStep);
    }
    lastStep = seconds;
    const ViewConvention before = convention;
    convention = readConvention(gameView, now.leftHanded);
    gameFieldOfView = now.fieldOfView;
    if (convention.mirror != before.mirror || convention.forwardSign != before.forwardSign) {
      rebuild();
    }
    const Vector3d gamePlace = gameView[3].xyz();

    if (o.enable && state == State::Off) {
      start(gameView);
      if (o.startOffset[0] != 0 || o.startOffset[1] != 0 || o.startOffset[2] != 0 || o.startYaw != 0 || o.startPitch != 0) {
        applyStartOffset(pose, Vector3d{ o.startOffset[0], o.startOffset[1], o.startOffset[2] }, o.startYaw, o.startPitch, worldUp(), convention);
        view.cut = true;
      }
    } else if (o.enable && state == State::BlendingBack) {
      // The camera flies on from where the blend is.
      state = State::Flying;
      wasLevel = false;
    } else if (!o.enable && state == State::Flying) {
      if (o.blendBack <= 0) {
        stop();
        view.cut = true;
        return view;
      }
      stopPath();
      state = State::BlendingBack;
      glide.reset();
      blendStart = pose;
      blendStartFieldOfView = currentFieldOfView();
      blendSeconds = std::min(o.blendBack, 3.0f);
      blendTime = 0;
      stopMotion();
    } else if (o.follow) {
      pose.position += gameMovement.movedTo(gamePlace);
    }
    gameMovement.lastPosition = gamePlace;

    if (state == State::BlendingBack) {
      if (blendTime >= blendSeconds) {
        // The last frame already showed the game's view.
        stop();
        return view;
      }
      blendTime += seconds;
      const double part = easeInOut(blendTime / blendSeconds);
      pose = blendPose(blendStart, poseFromViewToWorld(gameView, convention), part);
      if (fieldOfView) {
        fieldOfView = blendStartFieldOfView + part * (gameFieldOfView - blendStartFieldOfView);
      }
    } else {
      if (jumps) {
        // A recording ends at the place before the jump.
        stopPath();
        jumpTo(gameView);
        glide.reset();
        view.cut = true;
      }
      bool cut = false;
      if (glide) {
        view.cut |= advanceGlide(seconds);
      } else if (const std::optional<CameraShot> to = advancePath(seconds, cut)) {
        setShot(*to);
        view.cut |= cut;
        // The fingers do not disturb the path.
        stopMotion();
      } else {
        fly(seconds);
      }
    }
    jumps = false;
    view.cut |= cutsNext;
    cutsNext = false;
    view.active = true;
    give(shaken(viewToWorldFromPose(pose, convention)));
    view.projectionScale = float(projectionScale());
    view.shownFieldOfView = float(currentFieldOfView());
    return view;
  }

  bool command(const std::string& name, const std::string& value) {
    char* end = nullptr;
    const double number = std::strtod(value.c_str(), &end);
    const bool isNumber = end != value.c_str() && std::isfinite(number);
    const bool on = value == "1" || value == "True" || value == "true";
    const bool flying = state == State::Flying;
    const auto index = [&](size_t count) { return isNumber && number >= 0 && size_t(number) < count; };
    if (!editing.empty() && name != editing) {
      editing.clear();
    }

    if (name == "jump") { jumps = true; return true; }
    if (name == "level") { levelHorizon(pose, worldUp(), convention); return true; }
    if (name == "stop") { glide.reset(); stopPath(); return true; }
    if (name == "speed" && isNumber) { speedFactor = std::clamp(number, 0.001, 1000.0); return true; }

    // The exact numbers.
    if ((name == "x" || name == "y" || name == "z") && isNumber) { pose.position[size_t(name[0] - 'x')] = number; return true; }
    if ((name == "heading" || name == "tilt" || name == "lean") && isNumber) {
      const CameraAxes axes = axesOf(pose, convention);
      LevelAngles angles = levelAnglesOf(axes, worldUp());
      double roll = rollOf(axes, worldUp(), convention);
      if (name == "heading") { angles.heading = headingFromAngle(number * kDegree, worldUp(), convention); }
      if (name == "tilt") { angles.tilt = number * kDegree; }
      if (name == "lean") { roll = number * kDegree; }
      setLevelAngles(pose, angles, roll, worldUp(), convention);
      return true;
    }

    // The lens.
    if (name == "lens.fov" && isNumber) { setFieldOfView(number * kDegree); return true; }
    if (name == "lens.mm" && isNumber && number > 0) { setFieldOfView(fieldOfViewOf(number)); return true; }
    if (name == "lens.game") { fieldOfView.reset(); return true; }
    if (name == "lens.keepSize") { keepsSize = on; return true; }
    if (name == "lens.subject" && isNumber) { subjectMeters = std::clamp(number, 0.01, 100000.0); return true; }
    if (name == "focus") { ownFocus = on; return true; }
    if (name == "focus.distance" && isNumber) { focusMeters = std::clamp(number, 0.01, 100000.0); return true; }
    if (name == "focus.f" && isNumber) { fNumber = std::clamp(number, 0.1, 64.0); return true; }

    // The saved positions.
    if (name == "position.save") {
      SavedPosition p;
      p.name = !value.empty() ? value : freeName("Position", [&](const std::string& n) { return std::any_of(positions.begin(), positions.end(), [&](const SavedPosition& s) { return s.name == n; }); });
      p.shot = shot();
      positions.push_back(p);
      say("Saved as \"" + p.name + "\".");
      storePositions();
      return true;
    }
    if ((name == "position.jump" || name == "position.glide") && index(positions.size())) {
      if (flying) { goTo(positions[size_t(number)].shot, name == "position.jump" ? 0.0 : std::clamp(double(o.glideSeconds), 0.0, 60.0)); }
      return true;
    }
    if (name == "position.delete" && index(positions.size())) {
      deleted = { size_t(number), positions[size_t(number)] };
      positions.erase(positions.begin() + std::ptrdiff_t(number));
      storePositions();
      return true;
    }
    if (name == "position.back") {
      if (deleted) {
        positions.insert(positions.begin() + std::ptrdiff_t(std::min(deleted->first, positions.size())), deleted->second);
        deleted.reset();
        storePositions();
      }
      return true;
    }

    // The path.
    if (name == "play") {
      if (playing || sampler.isEmpty()) {
        if (sampler.isEmpty()) { say("The camera path has no keys yet."); }
        playing = false;
        return true;
      }
      if (!flying) { return true; }
      stopPath();
      if (playhead >= sampler.getEnd()) { playhead = sampler.getStart(); }
      playing = startsPlaying = true;
      return true;
    }
    if (name == "record") {
      if (recording) { finishRecording(); return true; }
      if (!flying) { return true; }
      stopPath();
      recording = true;
      recorded = 0;
      recordedKeys.clear();
      PathKey key;
      key.shot = shot();
      recordedKeys.push_back(key);
      return true;
    }
    if (name == "key") {
      if (!flying) { return true; }
      if (recording) { say("No key was added, because your movement is being recorded."); return true; }
      PathKey key;
      key.shot = shot();
      key.time = timeForNewKey(path, sampler.getKeyTime(playhead), std::clamp(double(o.secondsBetweenKeys), 0.1, 60.0));
      change("", [&] { selected = insertKey(path, key); });
      playing = goesToPlayhead = false;
      playhead = passes[*selected];
      say(format("Key %zu of %zu added at %.2f seconds.", *selected + 1, path.keys.size(), playhead));
      return true;
    }
    if (name == "seek" && isNumber) { stopPath(); movePlayhead(number); return true; }
    if (name == "select") {
      selected.reset();
      if (index(path.keys.size())) { selected = size_t(number); }
      return true;
    }
    if (name == "undo") { if (history.canUndo()) { history.undo(path); saved = false; rebuild(); } return true; }
    if (name == "redo") { if (history.canRedo()) { history.redo(path); saved = false; rebuild(); } return true; }
    if (name.compare(0, 4, "key.") == 0) {
      if (!selected) { return true; }
      const size_t k = *selected;
      if (name == "key.go") { stopPath(); movePlayhead(passes[k]); return true; }
      if (name == "key.view") { change("", [&] { path.keys[k].shot = shot(); }); return true; }
      if (name == "key.delete") { change("", [&] { path.keys.erase(path.keys.begin() + std::ptrdiff_t(k)); selected.reset(); }); return true; }
      if (!isNumber) { return false; }
      if (name == "key.time") { change(name, [&] { moveKey(path, k, std::min(number, kMaxPathSeconds), false); }); return true; }
      if (name == "key.timeOfAll") { change(name, [&] { moveKey(path, k, std::min(number, kMaxPathSeconds), true); }); return true; }
      if (name == "key.arrival") { change("", [&] { path.keys[k].arrival = Arrival(std::clamp(int(number), 0, 2)); }); return true; }
      if (name == "key.ease") { change(name, [&] { path.keys[k].ease = std::clamp(number, 0.0, 1.0); }); return true; }
      if (name == "key.fov") { change(name, [&] { path.keys[k].shot.lens.fieldOfView = std::clamp(number * kDegree, kMinFieldOfView, kMaxFieldOfView); }); return true; }
      if (name == "key.x" || name == "key.y" || name == "key.z") { change(name, [&] { path.keys[k].shot.pose.position[size_t(name[4] - 'x')] = number; }); return true; }
      return false;
    }
    if (name == "path.speed" && isNumber) { playbackSpeed = std::clamp(number, 0.1, 4.0); return true; }
    if (name == "path.length" && isNumber) { change(name, [&] { setPathLength(path, std::clamp(number, 0.1, kMaxPathSeconds)); }); return true; }
    if (name == "path.constant") { change("", [&] { path.constantSpeed = on; }); return true; }
    if (name == "path.loop") { change("", [&] { path.loops = on; }); return true; }
    if ((name == "path.start" || name == "path.end") && !path.keys.empty()) {
      change("", [&] { (name == "path.start" ? path.keys.front() : path.keys.back()).ease = on ? 1.0 : 0.0; });
      return true;
    }
    if (name == "path.close") {
      if (path.keys.size() > 2) {
        PathKey key = path.keys.front();
        key.arrival = Arrival::Smooth;
        key.name.clear();
        key.time = path.keys.back().time + std::clamp(double(o.secondsBetweenKeys), 0.1, 60.0);
        change("", [&] { path.keys.push_back(key); });
      }
      return true;
    }
    if (name == "path.new") { setPath(CameraPath{}); saved = true; say("Undo brings the last path back."); return true; }
    if (name == "path.save") {
      if (!value.empty()) { path.name = value; }
      if (!path.keys.empty()) { savePath(); }
      return true;
    }
    if (name == "path.open") { openPath(value); return true; }
    if (name == "path.list") { listFiles(); return true; }
    return false;
  }
};

FreeCamera::FreeCamera() : m(std::make_unique<Impl>()) {}
FreeCamera::~FreeCamera() = default;
FreeCamera::View FreeCamera::update(const FreeCameraOptions& options, const Game& game, double seconds) { return m->update(options, game, seconds); }
bool FreeCamera::command(const std::string& name, const std::string& value) {
  // A name of a file that leaves the folder is refused.
  if (value.find('/') != std::string::npos || value.find("..") != std::string::npos) {
    return false;
  }
  return m->command(name, value);
}

void FreeCamera::steer(const CameraSteering& s) {
  // The look adds up, so none is lost when the frames of the menu and the picture do not alternate.
  const float right = m->steering.lookRight + s.lookRight, down = m->steering.lookDown + s.lookDown;
  m->steering = s;
  m->steering.lookRight = right;
  m->steering.lookDown = down;
}

bool FreeCamera::flying() const { return m->state != Impl::State::Off; }

CameraStatus FreeCamera::status() const {
  const Impl& c = *m;
  CameraStatus s;
  s.active = c.state != Impl::State::Off;
  s.playing = c.playing;
  s.recording = c.recording;
  s.gliding = c.glide.has_value();
  s.closed = c.sampler.isClosed();
  s.constantSpeed = c.path.constantSpeed;
  s.loops = c.path.loops;
  s.canUndo = c.history.canUndo();
  s.canRedo = c.history.canRedo();
  s.saved = c.saved;
  s.canBringBack = c.deleted.has_value();
  s.recorded = c.recorded;
  s.playhead = c.playhead;
  s.start = c.sampler.getStart();
  s.end = c.sampler.getEnd();
  s.playbackSpeed = float(c.playbackSpeed);
  s.speedFactor = float(c.speedFactor);
  s.selected = c.selected ? int(*c.selected) : -1;
  for (size_t i = 0; i < c.path.keys.size(); ++i) {
    const PathKey& k = c.path.keys[i];
    const Vector3d& p = k.shot.pose.position;
    s.keys.push_back({ k.time, c.passes[i], int(k.arrival), float(k.ease), float(k.shot.lens.fieldOfView / kDegree), { p.x, p.y, p.z } });
  }
  for (const SavedPosition& p : c.positions) {
    s.positions.push_back(p.name);
  }
  s.files = c.files;
  const CameraAxes axes = axesOf(c.pose, c.convention);
  const Vector3d up = c.worldUp();
  const LevelAngles angles = levelAnglesOf(axes, up);
  for (size_t k = 0; k < 3; ++k) {
    s.place[k] = c.pose.position[k];
  }
  s.heading = float(headingAngleOf(angles.heading, up, c.convention) / kDegree);
  s.tilt = float(angles.tilt / kDegree);
  s.lean = float(rollOf(axes, up, c.convention) / kDegree);
  s.fieldOfView = float(c.currentFieldOfView() / kDegree);
  s.focalLength = float(focalLengthOf(c.currentFieldOfView()));
  s.ownLens = c.fieldOfView.has_value();
  s.keepsSize = c.keepsSize;
  s.subjectMeters = float(c.subjectMeters);
  s.ownFocus = c.ownFocus;
  s.focusMeters = float(c.focusMeters);
  s.fNumber = float(c.fNumber);
  s.pathName = c.path.name;
  s.message = c.message;
  s.messages = c.messages;
  return s;
}

std::vector<CameraLine> FreeCamera::pathLines(float aspect) const {
  std::vector<CameraLine> lines;
  const Impl& c = *m;
  if (c.path.keys.empty() || c.playing || c.recording || c.state == Impl::State::Off) {
    return lines;
  }
  const double meter = c.meter();
  const ScreenProjection projection(c.pose, c.convention, c.currentFieldOfView(), std::max(double(aspect), 0.01), kPreviewNearMeters * meter);
  const auto add = [&](const Vector3d& a, const Vector3d& b, int kind) {
    ScreenProjection::Line l;
    // Far outside of the screen, the numbers are too large to draw.
    if (projection.project(a, b, l) && std::max({ std::abs(l.startX), std::abs(l.startY), std::abs(l.endX), std::abs(l.endY) }) < 20) {
      lines.push_back({ float(l.startX), float(l.startY), float(l.endX), float(l.endY), kind });
    }
  };
  const size_t steps = std::clamp(size_t(1000) / c.path.keys.size(), size_t(2), size_t(24));
  for (size_t i = 1; i < c.path.keys.size(); ++i) {
    if (c.path.keys[i].arrival == Arrival::Cut) {
      continue;
    }
    Vector3d last = c.path.keys[i - 1].shot.pose.position;
    for (size_t n = 1; n <= steps; ++n) {
      const Vector3d next = c.sampler.at(c.passes[i - 1] + double(n) / double(steps) * (c.passes[i] - c.passes[i - 1])).pose.position;
      add(last, next, 0);
      last = next;
    }
  }
  // A small camera shows where each key looks.
  const auto camera = [&](const CameraShot& shot, int kind) {
    const CameraAxes axes = axesOf(shot.pose, c.convention);
    const double depth = kPreviewCameraMeters * meter, half = std::min(std::tan(0.5 * shot.lens.fieldOfView), 1.5) * depth;
    const Vector3d up = half * axes.up, right = (half * 16.0 / 9.0) * axes.right, middle = shot.pose.position + depth * axes.forward;
    const Vector3d corners[] = { middle + up - right, middle + up + right, middle - up + right, middle - up - right };
    for (size_t i = 0; i < 4; ++i) {
      add(shot.pose.position, corners[i], kind);
      add(corners[i], corners[(i + 1) % 4], kind);
    }
    // The mark shows which side is up.
    add(middle + up, middle + 1.4 * up, kind);
  };
  for (size_t i = 0; i < c.path.keys.size(); ++i) {
    camera(c.path.keys[i].shot, c.selected == i ? 2 : 1);
  }
  camera(c.sampler.at(c.playhead), 3);
  return lines;
}

} // namespace rpm
