// The free camera's controls on the picture and its page in the menu. mobile/docs/FreeCamera.md describes both.

struct FlyFinger { int kind = 0; ImVec2 start, pos; };                    // kFlyMove, kFlyLook, or a button
enum : int { kFlyMove = 1, kFlyLook = 2, kFlyUp = 10, kFlyDown, kFlyKey, kFlyPlay, kFlyRecord, kFlyPanel, kFlyGame, kFlyHide, kFlyOff };
struct {
  std::map<int, FlyFinger> fingers;
  bool plays = false;                                                     // the touches go to the game, and the camera stays
  bool hidden = false;                                                    // nothing of Remix is drawn until a double tap
  float sinceTap = 10, pinch = 0;
  float lookRight = 0, lookDown = 0;
  unsigned messages = 0;
  std::string message;
  float messageTime = 0, hintTime = 0;
  int tab = 0;
} g_fly;
rpm::CameraStatus g_camera;                                               // of this frame

struct FlyButton { int kind; const char* name; ImVec4 box; };
std::vector<FlyButton> flyButtons(float W, float H, float left, float right, float top, float bottom) {
  std::vector<FlyButton> out;
  const float h = dp(44), w = dp(62), space = dp(6);
  const std::pair<int, const char*> bar[] = { { kFlyOff, "Exit" }, { kFlyGame, "Game" }, { kFlyHide, "Hide" }, { kFlyKey, "Key" }, { kFlyPlay, g_camera.playing ? "Stop" : "Play" }, { kFlyRecord, g_camera.recording ? "End" : "Record" }, { kFlyPanel, "Menu" } };
  const int count = int(std::size(bar));
  const float wide = std::min(w, (W - left - right - space * float(count + 1)) / float(count));
  float x = (W - (wide + space) * float(count) + space) / 2;
  for (const auto& [kind, name] : bar) {
    out.push_back({ kind, name, { x, top + dp(8), x + wide, top + dp(8) + h } });
    x += wide + space;
  }
  const float r = dp(56), rx = W - right - dp(20) - r, by = H - bottom - dp(20);
  out.push_back({ kFlyDown, "Down", { rx, by - r, rx + r, by } });
  out.push_back({ kFlyUp, "Up", { rx, by - r * 2 - space, rx + r, by - r - space } });
  return out;
}

void cameraCommand(const char* name, const std::string& value = "") { g_host->set((std::string("mobile.camera.") + name).c_str(), value); }
void cameraCommand(const char* name, double value) { cameraCommand(name, format("%.9g", value)); }

void flySay(const std::string& text) {
  g_fly.message = text;
  g_fly.messageTime = 2.5f;
}

void flyTapped(int kind) {
  switch (kind) {
  case kFlyKey: cameraCommand("key"); break;
  case kFlyPlay: cameraCommand("play"); break;
  case kFlyRecord: cameraCommand("record"); break;
  case kFlyPanel: g_open = true; g_page = 6; g_toTop = true; break;
  case kFlyGame: g_fly.plays = true; flySay("You are playing the game, and the camera stays. The Camera page of the menu brings it back."); break;
  case kFlyHide: flySay("Tap twice to bring the buttons back."); g_fly.hidden = true; break;
  case kFlyOff: g_host->set("rtx.camera.enableFreeCamera", "False"); break;
  default: break;
  }
}

// Whether the fingers next to the panel move the camera.
bool flySteers() { return g_camera.active && !g_fly.plays && !flag("rtx.camera.lockFreeCamera") && flag("rtx.camera.enableFreeCamera"); }

// Takes a touch that belongs to the camera. The free part of the picture is between x0 and x1.
bool flyTouch(const Event& e, ImVec2 p, float x0, float x1, const std::vector<FlyButton>& buttons) {
  const int finger = e.action >> 8, action = e.action & 255;
  auto it = g_fly.fingers.find(finger);
  if (action == kCancel) {
    g_fly.fingers.clear();
    return false;
  }
  if (action == kDown) {
    if (p.x < x0 || p.x > x1) {
      return false;
    }
    FlyFinger f{ p.x < x0 + (x1 - x0) * 0.45f ? kFlyMove : kFlyLook, p, p };
    for (const FlyButton& b : buttons) {
      if (p.x >= b.box.x && p.x <= b.box.z && p.y >= b.box.y && p.y <= b.box.w) {
        f.kind = b.kind;
      }
    }
    if (f.kind == kFlyMove && std::any_of(g_fly.fingers.begin(), g_fly.fingers.end(), [](const auto& o) { return o.second.kind == kFlyMove; })) {
      f.kind = kFlyLook;
    }
    if (g_fly.hidden && g_fly.sinceTap < 0.35f) {
      g_fly.hidden = false;
    }
    g_fly.sinceTap = 0;
    g_fly.fingers[finger] = f;
    return true;
  }
  if (it == g_fly.fingers.end()) {
    return false;
  }
  FlyFinger& f = it->second;
  if (f.kind == kFlyLook) {
    // Two fingers zoom, and one looks around.
    if (std::count_if(g_fly.fingers.begin(), g_fly.fingers.end(), [](const auto& o) { return o.second.kind == kFlyLook; }) == 1) {
      g_fly.lookRight += (p.x - f.pos.x) / g_dp * 2;
      g_fly.lookDown += (p.y - f.pos.y) / g_dp * 2;
    }
  }
  f.pos = p;
  if (action == kUp) {
    const int kind = f.kind;
    const bool inside = std::fabs(p.x - f.start.x) + std::fabs(p.y - f.start.y) < dp(30);
    g_fly.fingers.erase(it);
    if (kind >= kFlyKey && inside) {
      flyTapped(kind);
    }
  }
  return true;
}

// Sends what the fingers do in this frame.
void flySteer(float seconds) {
  g_fly.sinceTap += seconds;
  rpm::CameraSteering s;
  std::vector<ImVec2> looks;
  for (auto& [id, f] : g_fly.fingers) {
    if (f.kind == kFlyMove) {
      // Up to the edge of the circle, the finger sets the speed. Further out, the camera gets up to four times as fast.
      const ImVec2 d = f.pos - f.start;
      const float reach = std::sqrt(d.x * d.x + d.y * d.y) / dp(56);
      if (reach > 0.12f) {
        const float inner = std::min(reach, 1.0f), strength = inner * inner * std::clamp(1 + (reach - 1) * 2, 1.0f, 4.0f) / (reach * dp(56));
        s.right = d.x * strength;
        s.forward = -d.y * strength;
      }
    } else if (f.kind == kFlyLook) {
      looks.push_back(f.pos);
    } else if (f.kind == kFlyUp || f.kind == kFlyDown) {
      s.up += f.kind == kFlyUp ? 1.0f : -1.0f;
    }
  }
  float pinch = 0;
  if (looks.size() == 2) {
    const ImVec2 d = looks[0] - looks[1];
    pinch = std::max(std::sqrt(d.x * d.x + d.y * d.y), dp(20));
    if (g_fly.pinch > 0 && pinch != g_fly.pinch) {
      cameraCommand("lens.mm", double(g_camera.focalLength * pinch / g_fly.pinch));
    }
  }
  g_fly.pinch = pinch;
  s.lookRight = std::exchange(g_fly.lookRight, 0.0f);
  s.lookDown = std::exchange(g_fly.lookDown, 0.0f);
  g_host->steer(s);
}

// Draws the guides, the path and the buttons over the picture, below the panel.
void flyDraw(float W, float H, float x0, const std::vector<FlyButton>& buttons, float seconds) {
  auto* d = ImGui::GetBackgroundDrawList();
  drawLights(d, W, H);
  if (g_fly.messages != g_camera.messages) {
    g_fly.messages = g_camera.messages;
    if (!g_camera.message.empty()) {
      flySay(g_camera.message);
    }
  }
  if (g_camera.active && !g_fly.hidden) {
    // The guides follow a frame of another shape.
    static const float shapes[] = { 0, 16 / 9.0f, 1.85f, 2.39f, 4 / 3.0f, 1, 9 / 16.0f };
    const int shape = std::clamp(int(number("rtx.freeCam.guideFrameShape")), 0, 6);
    ImVec2 a = { 0, 0 }, b = { W, H };
    if (shape) {
      const float w = std::min(W, H * shapes[shape]), h = std::min(H, W / shapes[shape]);
      a = { (W - w) / 2, (H - h) / 2 };
      b = { (W + w) / 2, (H + h) / 2 };
      const ImU32 dark = IM_COL32(0, 0, 0, 170);
      d->AddRectFilled({ 0, 0 }, { W, a.y }, dark);
      d->AddRectFilled({ 0, b.y }, { W, H }, dark);
      d->AddRectFilled({ 0, a.y }, { a.x, b.y }, dark);
      d->AddRectFilled({ b.x, a.y }, { W, b.y }, dark);
    }
    const ImVec2 size = b - a;
    const auto line = [&](ImVec2 from, ImVec2 to) {
      d->AddLine(from, to, IM_COL32(0, 0, 0, 120), dp(2.5f));
      d->AddLine(from, to, IM_COL32(255, 255, 255, 170), std::max(1.0f, dp(1)));
    };
    if (flag("rtx.freeCam.guideThirds")) {
      for (int k = 1; k < 3; ++k) {
        const float x = a.x + size.x * float(k) / 3, y = a.y + size.y * float(k) / 3;
        line({ x, a.y }, { x, b.y });
        line({ a.x, y }, { b.x, y });
      }
    }
    if (flag("rtx.freeCam.guideCenter")) {
      const ImVec2 c = { (a.x + b.x) / 2, (a.y + b.y) / 2 };
      line(c - ImVec2(dp(12), 0), c + ImVec2(dp(12), 0));
      line(c - ImVec2(0, dp(12)), c + ImVec2(0, dp(12)));
    }
    if (flag("rtx.freeCam.guideSafeArea")) {
      for (float part : { 0.05f, 0.1f }) {
        const ImVec2 in = { size.x * part, size.y * part };
        d->AddRect(a + in, b - in, IM_COL32(0, 0, 0, 120), 0, 0, dp(2.5f));
        d->AddRect(a + in, b - in, IM_COL32(255, 255, 255, 170), 0, 0, std::max(1.0f, dp(1)));
      }
    }
    if (g_open && g_page == 6) {
      static const ImU32 colors[] = { IM_COL32(90, 200, 255, 220), IM_COL32(255, 255, 255, 230), IM_COL32(255, 190, 70, 255), IM_COL32(255, 90, 90, 255) };
      for (const rpm::CameraLine& l : g_host->cameraPath(W / H)) {
        const ImVec2 from = { l.x0 * W, l.y0 * H }, to = { l.x1 * W, l.y1 * H };
        d->AddLine(from, to, IM_COL32(0, 0, 0, 140), dp(l.kind ? 3.0f : 4.0f));
        d->AddLine(from, to, colors[l.kind & 3], dp(l.kind ? 1.4f : 2.2f));
      }
    }
  }
  if (flySteers() && !g_fly.hidden) {
    for (const FlyButton& b : buttons) {
      bool held = b.kind == kFlyRecord && g_camera.recording;
      for (const auto& [id, f] : g_fly.fingers) {
        held |= f.kind == b.kind;
      }
      const ImVec2 lo = { b.box.x, b.box.y }, hi = { b.box.z, b.box.w }, size = measure(b.name);
      const float round = b.kind == kFlyUp || b.kind == kFlyDown ? dp(28) : dp(10);
      d->AddRectFilled(lo, hi, held ? kAccent : IM_COL32(19, 21, 26, 170), round);
      d->AddRect(lo, hi, IM_COL32(255, 255, 255, 60), round, 0, std::max(1.0f, dp(1)));
      d->AddText(g_body, g_body->FontSize, { (lo.x + hi.x - size.x) / 2, (lo.y + hi.y - size.y) / 2 }, held ? kOnAccent : kText, b.name);
    }
    bool moves = false;
    for (const auto& [id, f] : g_fly.fingers) {
      if (f.kind == kFlyMove) {
        moves = true;
        d->AddCircle(f.start, dp(56), IM_COL32(255, 255, 255, 110), 0, dp(2));
        const ImVec2 by = f.pos - f.start;
        const float reach = std::sqrt(by.x * by.x + by.y * by.y), in = reach > dp(56) ? dp(56) / reach : 1;
        d->AddCircleFilled(f.start + ImVec2(by.x * in, by.y * in), dp(24), reach > dp(56) ? kAccent : IM_COL32(255, 255, 255, 150));
      }
    }
    if (!moves && !g_open) {
      const ImVec2 c = { x0 + dp(96), H - dp(96) };
      d->AddCircle(c, dp(56), IM_COL32(255, 255, 255, 60), 0, dp(2));
      const ImVec2 size = measure("Move");
      d->AddText(g_body, g_body->FontSize, { c.x - size.x / 2, c.y - size.y / 2 }, IM_COL32(255, 255, 255, 130), "Move");
    }
  }
  std::string text;
  if (g_camera.recording && !g_fly.hidden) {
    text = format("Recording your movement: %d seconds", int(g_camera.recorded));
  } else if (g_fly.messageTime > 0) {
    text = g_fly.message;
  }
  g_fly.messageTime -= seconds;
  if (!text.empty()) {
    const ImVec2 size = measure(text), at = { std::max((W - size.x) / 2, dp(8)), H - dp(64) };
    auto* top = ImGui::GetForegroundDrawList();
    top->AddRectFilled(at - ImVec2(dp(14), dp(9)), at + size + ImVec2(dp(14), dp(9)), IM_COL32(19, 21, 26, 215), dp(10));
    top->AddText(g_body, g_body->FontSize, at, kText, text.c_str());
  }
}

// A slider for something that the camera itself knows, not a setting.
void cameraSlider(const char* command, const char* name, const std::string& shown, float low, float high, float step, float now, bool wide = false) {
  if (wide ? wideSlider(name, shown, low, high, step, now) : slider(name, shown, low, high, step, now)) {
    cameraCommand(command, double(now));
  }
}
// Two or three buttons beside each other. Returns the tapped one or -1.
int buttonRow(std::initializer_list<std::pair<const char*, bool>> names, int primary) {
  const float space = dp(8), w = std::floor((rowWidth() - space * float(names.size() - 1)) / float(names.size()));
  int tapped = -1, k = 0;
  for (const auto& [name, enabled] : names) {
    if (k) {
      ImGui::SameLine(0, space);
    }
    if (button(name, w, k == primary, enabled)) {
      tapped = k;
    }
    ++k;
  }
  gap(8);
  return tapped;
}
// A number with a button for less and one for more. Holding one moves it by a meter per second, and faster over time.
void cameraStepper(const char* command, const char* name, double now) {
  static float held = 0;
  static const char* which = nullptr;
  ImGui::PushID(command);
  const float w = dp(54);
  const ImVec2 at = ImGui::GetCursorScreenPos();
  label({ at.x, at.y + (dp(48) - g_body->FontSize) / 2 }, kText, format("%s  %.2f", name, now));
  ImGui::SetCursorScreenPos({ at.x + rowWidth() - w * 2 - dp(8), at.y });
  int way = 0;
  for (int side : { -1, 1 }) {
    if (side > 0) {
      ImGui::SameLine(0, dp(8));
    }
    Item i = item(side < 0 ? "less" : "more", w, dp(44));
    auto* d = ImGui::GetWindowDrawList();
    d->AddRectFilled(i.a, i.b, i.held ? kAccent : kRow, dp(10));
    centered(i.a, i.b, i.held ? kOnAccent : kText, side < 0 ? "-" : "+");
    if (i.held) {
      way = side;
    }
  }
  if (way) {
    held = which == command ? held + ImGui::GetIO().DeltaTime : 0;
    which = command;
    const double meter = 100 * double(number("rtx.sceneScale", 0.01f));
    cameraCommand(command, now + double(way) * meter * double(ImGui::GetIO().DeltaTime) * std::pow(3.0, double(std::min(held, 6.0f))));
  } else if (which == command) {
    which = nullptr;
  }
  ImGui::PopID();
  gap(4);
}

void cameraMoveTab() {
  cameraSlider("speed", "Speed", format("%.2f\xC3\x97", double(g_camera.speedFactor)), 0.01f, 100, 0.01f, g_camera.speedFactor, true);
  toggleRow("rtx.camera.lockFreeCamera", "Lock the camera in place");
  toggleRow("rtx.freeCam.keepHorizonLevel", "Keep the horizon level");
  toggleRow("rtx.freeCam.moveForwardLevel", "Stay at the same height");
  note("Moving forward then keeps the height, also when the camera looks up or down.");
  toggleRow("rtx.freeCam.followGameCamera", "Follow the game camera");
  if (section("Saved positions")) {
    const int first = buttonRow({ { "Save this one", g_camera.active }, { "Bring back", g_camera.canBringBack } }, 0);
    if (first >= 0) {
      cameraCommand(first == 0 ? "position.save" : "position.back");
    }
    for (size_t k = 0; k < g_camera.positions.size(); ++k) {
      ImGui::PushID(int(k));
      note(g_camera.positions[k]);
      gap(2);
      const int tapped = buttonRow({ { "Jump", g_camera.active }, { "Glide", g_camera.active }, { "Delete", true } });
      if (tapped >= 0) {
        cameraCommand(tapped == 0 ? "position.jump" : tapped == 1 ? "position.glide" : "position.delete", double(k));
      }
      ImGui::PopID();
    }
    valueRow("rtx.freeCam.glideSeconds", "Glide time", "%.1f s", 0, 60, 0.1f);
    endSection();
  }
  if (section("Exact numbers")) {
    cameraSlider("heading", "Heading", format("%.1f\xC2\xB0", double(g_camera.heading)), -180, 180, 0.5f, g_camera.heading);
    cameraSlider("tilt", "Tilt", format("%.1f\xC2\xB0", double(g_camera.tilt)), -89.5f, 89.5f, 0.5f, g_camera.tilt);
    cameraSlider("lean", "Lean", format("%.1f\xC2\xB0", double(g_camera.lean)), -180, 180, 0.5f, g_camera.lean);
    cameraStepper("x", "X", g_camera.place[0]);
    cameraStepper("y", "Y", g_camera.place[1]);
    cameraStepper("z", "Z", g_camera.place[2]);
    endSection();
  }
  if (section("Feel")) {
    valueRow("rtx.freeCameraSpeed", "Speed at 1\xC3\x97", "%.0f units per second", 1, 5000, 1);
    valueRow("rtx.freeCam.mouseSensitivity", "Look speed", "%.2f", 0.01f, 1, 0.01f);
    toggleRow("rtx.freeCameraInvertY", "Swap looking up and down");
    valueRow("rtx.freeCam.movementSmoothing", "Movement smoothing", "%.2f s", 0, 2, 0.01f);
    valueRow("rtx.freeCam.turnSmoothing", "Turn smoothing", "%.2f s", 0, 2, 0.01f);
    valueRow("rtx.freeCam.blendBackSeconds", "Glide back to the game camera", "%.1f s", 0, 3, 0.1f);
    static const char* const ups[] = { "From the game settings", "Y", "Z" };
    if (int k = options("World up direction", ups, 3, int(number("rtx.freeCam.worldUp"))); k >= 0) {
      set("rtx.freeCam.worldUp", k);
    }
    note("Change it when turning left and right tilts the horizon.");
    endSection();
  }
  if (section("Camera animation")) {
    toggleRow("rtx.shakeCamera", "Animate the camera");
    static const char* const modes[] = { "Left and right", "Forward and back", "Turn left and right", "Tilt up and down", "Turn around" };
    if (int k = options("Movement", modes, 5, int(number("rtx.cameraAnimationMode"))); k >= 0) {
      set("rtx.cameraAnimationMode", k);
    }
    valueRow("rtx.cameraAnimationAmplitude", "Strength", "%.2f", 0, 20, 0.05f);
    valueRow("rtx.cameraShakePeriod", "Period", "%.0f frames", 1, 200, 1);
    note("It also moves the game's own camera.");
    endSection();
  }
}

void cameraLensTab() {
  cameraSlider("lens.fov", "Field of view", format("%.0f\xC2\xB0, %.0f mm", double(g_camera.fieldOfView), double(g_camera.focalLength)), 5, 150, 1, g_camera.fieldOfView);
  if (int k = buttonRow({ { "14", true }, { "24", true }, { "35", true }, { "50", true }, { "85", true }, { "200", true } }); k >= 0) {
    static const double lenses[] = { 14, 24, 35, 50, 85, 200 };
    cameraCommand("lens.mm", lenses[k]);
  }
  if (button("The game's own lens", rowWidth(), false, g_camera.ownLens)) {
    cameraCommand("lens.game");
  }
  gap(8);
  if (toggle("Keep the subject's size", g_camera.keepsSize)) {
    cameraCommand("lens.keepSize", g_camera.keepsSize ? "0" : "1");
  }
  note("The camera then comes closer or moves away while you zoom, so only the background seems to move.");
  dim(!g_camera.keepsSize);
  cameraSlider("lens.subject", "Distance to the subject", format("%.2f m", double(g_camera.subjectMeters)), 0.1f, 1000, 0.01f, g_camera.subjectMeters, true);
  if (g_camera.ownFocus && button("Take over the focus distance", rowWidth())) {
    cameraCommand("lens.subject", double(g_camera.focusMeters));
  }
  undim();
}

// The keys over time. A drag moves the camera along the path, and a drag that begins on a key moves the key.
void cameraTimeline() {
  static int dragged = -1;
  const double end = std::max(g_camera.end * 1.05, 5.0);
  Item i = item("timeline", rowWidth(), dp(76));
  auto* d = ImGui::GetWindowDrawList();
  d->AddRectFilled(i.a, i.b, kRow, dp(10));
  const float x0 = i.a.x + dp(14), x1 = i.b.x - dp(14), y = i.a.y + dp(48);
  const auto xOf = [&](double t) { return x0 + float(t / end) * (x1 - x0); };
  double step = 1;
  for (double s : { 1.0, 2.0, 5.0, 10.0, 30.0, 60.0, 300.0, 600.0 }) {
    step = s;
    if (end / s <= 6) {
      break;
    }
  }
  for (double t = 0; t <= end; t += step) {
    d->AddLine({ xOf(t), i.a.y + dp(4) }, { xOf(t), i.b.y - dp(4) }, kLine);
    label({ xOf(t) + dp(3), i.a.y + dp(3) }, kDim, format("%.0f", t));
  }
  int near = -1;
  float nearest = dp(20);
  for (size_t k = 0; k < g_camera.keys.size(); ++k) {
    const float x = xOf(g_camera.keys[k].passes);
    if (k && g_camera.keys[k].arrival != 2) {
      d->AddLine({ xOf(g_camera.keys[k - 1].passes), y }, { x, y }, IM_COL32(90, 200, 255, 220), dp(2.5f));
    }
    if (std::fabs(g_touch.start.x - x) < nearest) {
      nearest = std::fabs(g_touch.start.x - x);
      near = int(k);
    }
  }
  for (size_t k = 0; k < g_camera.keys.size(); ++k) {
    const ImU32 color = int(k) == g_camera.selected ? kAccent : kText;
    const ImVec2 c = { xOf(g_camera.keys[k].passes), y };
    if (k && g_camera.keys[k].arrival == 2) {
      d->AddRectFilled(c - ImVec2(dp(5), dp(8)), c + ImVec2(dp(5), dp(8)), color);
    } else {
      d->AddNgonFilled(c, dp(9), color, 4);
    }
  }
  if (!g_camera.keys.empty()) {
    const float x = xOf(g_camera.playhead);
    d->AddLine({ x, i.a.y }, { x, i.b.y }, IM_COL32(255, 90, 90, 255), dp(2));
  }
  const double at = std::clamp(double(g_touch.pos.x - x0) / double(x1 - x0), 0.0, 1.0) * end;
  if (i.tapped) {
    if (near >= 0) {
      cameraCommand("select", double(near));
    } else {
      cameraCommand("seek", at);
    }
  } else if (i.held && g_touch.axis == 1) {
    if (dragged == -1) {
      dragged = near >= 0 && !g_camera.constantSpeed ? near : -2;
      if (near >= 0) {
        cameraCommand("select", double(near));
      }
    }
    if (dragged >= 0) {
      cameraCommand("key.time", at);
    } else {
      cameraCommand("seek", at);
    }
  } else if (!i.held) {
    dragged = -1;
  }
  gap(6);
}

void cameraPathTab() {
  const bool on = g_camera.active, any = !g_camera.keys.empty();
  if (!any) {
    note("A path moves the camera through your keys. Move the camera to where the path starts and tap \"Add a key here\". Then move on and add more keys. Or record your movement.");
    gap(4);
  }
  cameraTimeline();
  if (g_camera.recording) {
    note(format("Your movement is being recorded: %.1f seconds.", g_camera.recorded));
  } else if (any) {
    note(format("%s at %.2f of %.2f seconds.", g_camera.playing ? "Playing" : "Stopped", g_camera.playhead - g_camera.start, g_camera.end - g_camera.start));
  }
  gap(4);
  switch (buttonRow({ { "To the start", on && any }, { g_camera.playing ? "Stop" : "Play", on && any }, { g_camera.recording ? "End" : "Record", on } }, 1)) {
  case 0: cameraCommand("seek", g_camera.start); break;
  case 1: cameraCommand("play"); break;
  case 2: cameraCommand("record"); break;
  default: break;
  }
  switch (buttonRow({ { "Add a key here", on && !g_camera.recording }, { "Undo", g_camera.canUndo }, { "Redo", g_camera.canRedo } }, 0)) {
  case 0: cameraCommand("key"); break;
  case 1: cameraCommand("undo"); break;
  case 2: cameraCommand("redo"); break;
  default: break;
  }
  if (g_camera.selected >= 0 && size_t(g_camera.selected) < g_camera.keys.size()) {
    const rpm::CameraKey& key = g_camera.keys[size_t(g_camera.selected)];
    note(format("Key %d of %zu", g_camera.selected + 1, g_camera.keys.size()));
    gap(2);
    switch (buttonRow({ { "Go there", on }, { "Set to view", on }, { "Delete", true } })) {
    case 0: cameraCommand("key.go"); break;
    case 1: cameraCommand("key.view"); break;
    case 2: cameraCommand("key.delete"); break;
    default: break;
    }
    dim(g_camera.constantSpeed);
    cameraSlider("key.time", "Time", format("%.2f s", key.time), 0, float(std::max(g_camera.end * 1.5, 10.0)), 0.05f, float(key.time));
    cameraSlider("key.timeOfAll", "Time, with all later keys", format("%.2f s", key.time), 0, float(std::max(g_camera.end * 1.5, 10.0)), 0.05f, float(key.time));
    undim();
    if (g_camera.selected > 0) {
      static const char* const ways[] = { "On a smooth curve", "In a straight line", "With a cut" };
      if (int k = options("The camera comes", ways, 3, key.arrival); k >= 0) {
        cameraCommand("key.arrival", double(k));
      }
    }
    cameraSlider("key.ease", "Slow down here", format("%.0f%%", double(key.ease) * 100), 0, 1, 0.05f, key.ease);
    cameraSlider("key.fov", "Field of view of the key", format("%.0f\xC2\xB0", double(key.fieldOfView)), 5, 150, 1, key.fieldOfView);
    if (section("Place of the key")) {
      cameraStepper("key.x", "X", key.place[0]);
      cameraStepper("key.y", "Y", key.place[1]);
      cameraStepper("key.z", "Z", key.place[2]);
      endSection();
    }
  } else if (any) {
    note("Tap a key in the timeline to change it.");
  }
  if (section("Path settings")) {
    valueRow("rtx.freeCam.secondsBetweenKeys", "Seconds between new keys", "%.1f s", 0.1f, 60, 0.1f);
    cameraSlider("path.speed", "Playback speed", format("%.2f\xC3\x97", double(g_camera.playbackSpeed)), 0.1f, 4, 0.05f, g_camera.playbackSpeed);
    dim(g_camera.keys.size() < 2);
    cameraSlider("path.length", "Length", format("%.2f s", g_camera.end - g_camera.start), 0.1f, 600, 0.1f, float(g_camera.end - g_camera.start), true);
    undim();
    if (toggle("Move at one speed", g_camera.constantSpeed)) {
      cameraCommand("path.constant", g_camera.constantSpeed ? "0" : "1");
    }
    if (any) {
      const bool slowStart = g_camera.keys.front().ease >= 1, slowEnd = g_camera.keys.back().ease >= 1;
      if (toggle("Start slowly", slowStart)) {
        cameraCommand("path.start", slowStart ? "0" : "1");
      }
      if (toggle("End slowly", slowEnd)) {
        cameraCommand("path.end", slowEnd ? "0" : "1");
      }
    }
    if (toggle("Repeat", g_camera.loops)) {
      cameraCommand("path.loop", g_camera.loops ? "0" : "1");
    }
    if (g_camera.loops && g_camera.keys.size() > 2 && !g_camera.closed && button("Add a key that closes the round trip", rowWidth())) {
      cameraCommand("path.close");
    }
    toggleRow("rtx.freeCam.showPathInWorld", "Show the path in the picture");
    endSection();
  }
  if (section("Files")) {
    const int tapped = buttonRow({ { "Save", any }, { "New path", any } }, 0);
    if (tapped == 0) {
      cameraCommand("path.save");
    } else if (tapped == 1) {
      cameraCommand("path.new");
    }
    if (!g_camera.saved && any) {
      note("The path has changes that are not saved. They are lost when the game closes.");
    }
    for (const std::string& name : g_camera.files) {
      if (button(("Open " + name).c_str(), rowWidth(), name == g_camera.pathName && g_camera.saved)) {
        cameraCommand("path.open", name);
      }
      gap(6);
    }
    const std::string folder = g_host->dataFolder();
    note(folder.empty() ? "This game has no folder that Remix Plus can write to, so paths last until the game closes." : "Paths and saved positions are in " + friendly(folder) + "/CameraPaths. A PC with Remix Plus can open them, too.");
    endSection();
  }
}

void cameraViewTab() {
  toggleRow("rtx.freeCam.guideThirds", "Lines at the thirds");
  toggleRow("rtx.freeCam.guideCenter", "Mark in the center");
  toggleRow("rtx.freeCam.guideSafeArea", "Safe areas, 90 and 80 percent");
  static const char* const shapes[] = { "Off", "16:9", "1.85:1", "2.39:1", "4:3", "1:1", "9:16" };
  if (int k = options("Shape of the picture", shapes, 7, int(number("rtx.freeCam.guideFrameShape"))); k >= 0) {
    set("rtx.freeCam.guideFrameShape", k);
  }
  gap(4);
  if (button("Hide everything from Remix", rowWidth(), false, g_camera.active)) {
    g_open = false;
    flyTapped(kFlyHide);
  }
  note("Tap the picture twice to bring it back. The game's own buttons stay.");
  toggleRow("rtx.antiCulling.enableWithFreeCamera", "Keep objects the game culls");
  note("Needs Anti-Culling on the Quality page, or textures with the Anti-Culling tag.");
}

void cameraPage() {
  const bool on = flag("rtx.camera.enableFreeCamera");
  if (toggle("Free camera", on)) {
    g_host->set("rtx.camera.enableFreeCamera", on ? "False" : "True");
    g_fly.plays = false;
  }
  if (!on) {
    note("Flies through the scene on its own, while the game keeps running. It starts where the game's camera is.");
    return;
  }
  note(g_fly.plays ? "You are playing the game, and the camera stays where it is." : "Drag beside this panel: on the left to move, on the right to look. Two fingers on the right zoom.");
  gap(4);
  switch (buttonRow({ { g_fly.plays ? "Move the camera" : "Play the game", true }, { "To the game", true }, { "Level", true } }, 0)) {
  case 0:
    g_fly.plays = !g_fly.plays;
    g_open = !g_fly.plays && g_open;
    break;
  case 1: cameraCommand("jump"); break;
  case 2: cameraCommand("level"); break;
  default: break;
  }
  static const char* const tabs[] = { "Move", "Lens", "Path", "View" };
  if (int k = segments("cameraTabs", tabs, 4, g_fly.tab); k >= 0) {
    g_fly.tab = k;
  }
  gap(6);
  switch (g_fly.tab) {
  case 0: cameraMoveTab(); break;
  case 1: cameraLensTab(); break;
  case 2: cameraPathTab(); break;
  default: cameraViewTab(); break;
  }
}
