#include "menu.h"
#include "imgui.h"
#include "numos/settings.h"
#include "numos/weather.h"
#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <mutex>
#include <utility>
#include "roboto.inc"

namespace rpm_menu {
namespace {

struct Event { int action; float x, y; };                               // the finger is in the bits above the lowest 8
std::mutex g_lock; std::vector<Event> g_events; Region g_region{}; Display g_display; // shared with the touch thread

constexpr ImU32 kPanel = IM_COL32(19, 21, 26, 245), kRow = IM_COL32(36, 40, 49, 255), kLine = IM_COL32(58, 64, 77, 255), kText = IM_COL32(240, 242, 246, 255), kDim = IM_COL32(168, 175, 189, 255),
  kAccent = IM_COL32(255, 176, 74, 255), kOnAccent = IM_COL32(30, 20, 6, 255), kPressed = IM_COL32(255, 255, 255, 28);

float g_dp = 1; unsigned g_fontVersion = 0; ImFont *g_body = nullptr, *g_title = nullptr;
bool g_open = false, g_right = true, g_loaded = false; float g_slide = 0, g_tabY = 0.38f, g_panel = 1, g_panelAt = 1; int g_page = 0, g_lastUi = 0;
// g_panel: where the open panel is, from 0 at the left edge to 1 at the right one. g_panelAt follows it.
struct { bool scene = false, tab = false, tabMoved = false, panel = false, header = false, moving = false; float from = 0; int axis = 0, finger = -1; ImVec2 start, pos; float scroll = 0, velocity = 0, time = 0; } g_touch; // axis: 0 a tap so far, 1 sideways, 2 up and down
uint64_t g_picked = 0; std::string g_message; float g_messageTime = 0; const char* g_held = nullptr; float g_heldValue = 0; Host* g_host = nullptr;
float g_segmentHeight = 46; bool g_tapPicks = true, g_toTop = false; int g_picking = 0; ImVec2 g_tapped; float g_tappedTime = 0;   // on the Textures page, a tap on the picture chooses what is there. g_picking: 1 asked, 2 nothing was there
bool g_prompt = false; int g_copied = 0; // the export's prompt is open, and whether its path was copied: 1 yes, 2 no
int g_dimmed = 0; std::vector<ImVec2> g_dimFrom; std::map<ImGuiID, bool> g_sections;

ImVec2 operator+(ImVec2 a, ImVec2 b) { return { a.x + b.x, a.y + b.y }; }
ImVec2 operator-(ImVec2 a, ImVec2 b) { return { a.x - b.x, a.y - b.y }; }
float dp(float v) { return std::round(v * g_dp); }
std::string format(const char* f, ...) __attribute__((format(printf, 1, 2)));
std::string format(const char* f, ...) { char b[256]; va_list a; va_start(a, f); std::vsnprintf(b, sizeof(b), f, a); va_end(a); return b; }

float number(const char* key, float fallback = 0) { std::string v; return g_host->get(key, v) ? std::strtof(v.c_str(), nullptr) : fallback; }
bool flag(const char* key) { std::string v; return g_host->get(key, v) && (v == "True" || v == "true" || v == "1"); }
void set(const char* key, float v) { g_host->set(key, format("%.6g", double(v))); }
void set(const char* key, int v) { g_host->set(key, std::to_string(v)); }
void set(const char* key, bool v) { g_host->set(key, v ? "True" : "False"); }
bool vector3(const char* key, float* v) { std::string s; return g_host->get(key, s) && std::sscanf(s.c_str(), "%f , %f , %f", &v[0], &v[1], &v[2]) == 3; }
void set(const char* key, const float* v) { g_host->set(key, format("%.4g, %.4g, %.4g", double(v[0]), double(v[1]), double(v[2]))); }

// ---------------------------------------------------------------- widgets. A tap counts only when the finger did not travel.

void label(ImVec2 at, ImU32 color, const std::string& s, ImFont* font = nullptr) { if (!font) font = g_body; ImGui::GetWindowDrawList()->AddText(font, font->FontSize, at, color, s.c_str()); }
ImVec2 measure(const std::string& s, ImFont* font = nullptr) { if (!font) font = g_body; return font->CalcTextSizeA(font->FontSize, 1e9f, 0, s.c_str()); }
void centered(ImVec2 a, ImVec2 b, ImU32 color, const std::string& s) { ImVec2 t = measure(s); label({ (a.x + b.x - t.x) / 2, (a.y + b.y - t.y) / 2 }, color, s); }

struct Item { ImVec2 a, b; bool tapped, held; };
Item item(const char* id, float width, float height) {
  Item i; i.a = ImGui::GetCursorScreenPos(); i.b = i.a + ImVec2(width, height); i.tapped = ImGui::InvisibleButton(id, { width, height }) && g_touch.axis == 0 && !g_dimmed; i.held = ImGui::IsItemActive() && g_touch.axis != 2 && !g_dimmed;
  return i;
}
float rowWidth() { return ImGui::GetContentRegionAvail().x; }
void gap(float v) { ImGui::Dummy({ 1, dp(v) }); }
void note(const std::string& s) { ImGui::PushTextWrapPos(0); ImGui::PushStyleColor(ImGuiCol_Text, kDim); ImGui::TextUnformatted(s.c_str()); ImGui::PopStyleColor(); ImGui::PopTextWrapPos(); }

bool button(const char* text, float width, bool primary = false, bool enabled = true) {
  Item i = item(text, width, dp(48)); auto* d = ImGui::GetWindowDrawList();
  d->AddRectFilled(i.a, i.b, primary && enabled ? kAccent : kRow, dp(10)); if (i.held && enabled) d->AddRectFilled(i.a, i.b, kPressed, dp(10));
  centered(i.a, i.b, !enabled ? IM_COL32(120, 126, 138, 255) : primary ? kOnAccent : kText, text);
  return i.tapped && enabled;
}
bool toggle(const char* text, bool on, float width = 0) {
  Item i = item(text, width > 0 ? width : rowWidth(), dp(48)); auto* d = ImGui::GetWindowDrawList(); const float w = dp(46), h = dp(26), y = (i.a.y + i.b.y - h) / 2, x = i.b.x - w;
  if (width <= 0) label({ i.a.x, (i.a.y + i.b.y - g_body->FontSize) / 2 }, kText, text);
  d->AddRectFilled({ x, y }, { x + w, y + h }, on ? kAccent : kLine, h / 2); d->AddCircleFilled({ on ? x + w - h / 2 : x + h / 2, y + h / 2 }, h / 2 - dp(3), on ? kOnAccent : kText);
  return i.tapped;
}
// Everything up to undim() looks faded and cannot be changed.
void dim(bool on) { g_dimFrom.push_back(on ? ImGui::GetCursorScreenPos() : ImVec2(-1, -1)); g_dimmed += on; }
void undim() {
  const ImVec2 from = g_dimFrom.back(); g_dimFrom.pop_back(); if (from.x < 0) return;
  --g_dimmed; const ImVec2 to = ImGui::GetCursorScreenPos(); ImGui::GetWindowDrawList()->AddRectFilled(from, { from.x + rowWidth(), to.y }, (kPanel & 0x00ffffffu) | 0xa0000000u);
}
// A heading that folds its rows away. Call endSection() only when it returns true. With a color, that is shown on the right.
// The ID is for sections whose name changes. They would close otherwise.
bool section(const char* name, const float* color = nullptr, const char* id = nullptr) {
  const int faded = g_dimmed; g_dimmed = g_prompt; ImGui::PushID("section"); Item i = item(id ? id : name, rowWidth(), dp(44)); ImGui::PopID(); g_dimmed = faded;
  bool& open = g_sections[ImGui::GetID(id ? id : name)]; if (i.tapped) open = !open;
  auto* d = ImGui::GetWindowDrawList(); if (i.held) d->AddRectFilled(i.a, i.b, kPressed, dp(8));
  const float y = (i.a.y + i.b.y) / 2, k = dp(4), x = i.a.x + dp(7); const ImVec2 arrow[3] = { open ? ImVec2(x - k, y - k * 0.5f) : ImVec2(x - k * 0.5f, y - k), open ? ImVec2(x, y + k * 0.5f) : ImVec2(x + k * 0.5f, y), open ? ImVec2(x + k, y - k * 0.5f) : ImVec2(x - k * 0.5f, y + k) };
  d->AddPolyline(arrow, 3, kAccent, 0, dp(2)); label({ i.a.x + dp(22), y - g_body->FontSize / 2 }, open ? kAccent : kText, name);
  if (color) { const float high = std::max({ 1.0f, color[0], color[1], color[2] }); d->AddRectFilled({ i.b.x - dp(46), y - dp(11) }, { i.b.x, y + dp(11) }, ImGui::ColorConvertFloat4ToU32({ color[0] / high, color[1] / high, color[2] / high, 1 }), dp(6)); }
  if (open) ImGui::PushID(id ? id : name);
  return open;
}
void endSection() { ImGui::PopID(); gap(4); ImVec2 a = ImGui::GetCursorScreenPos(); ImGui::GetWindowDrawList()->AddLine(a, a + ImVec2(rowWidth(), 0), kLine); gap(4); }
// Returns the tapped index or -1.
int segments(const char* id, const char* const* names, int count, int selected) {
  ImVec2 a = ImGui::GetCursorScreenPos(); const float w = rowWidth(), h = dp(g_segmentHeight); auto* d = ImGui::GetWindowDrawList(); int tapped = -1;
  d->AddRectFilled(a, a + ImVec2(w, h), kRow, dp(10)); ImGui::PushID(id);
  for (int k = 0; k < count; ++k) {
    if (k) ImGui::SameLine(0, 0);
    ImGui::PushID(k); Item i = item("s", std::floor(w / float(count)), h); ImGui::PopID();
    if (k == selected) d->AddRectFilled(i.a + ImVec2(dp(3), dp(3)), i.b - ImVec2(dp(3), dp(3)), kAccent, dp(8)); else if (i.held) d->AddRectFilled(i.a, i.b, kPressed, dp(10));
    centered(i.a, i.b, k == selected ? kOnAccent : kText, names[k]); if (i.tapped) tapped = k;
  }
  ImGui::PopID(); return tapped;
}
// The value follows a sideways drag or a tap on the track. An up-and-down drag scrolls the page instead. With `late`, the value applies on release.
bool slider(const char* text, const std::string& shown, float low, float high, float step, float& value, bool late = false) {
  Item i = item(text, rowWidth(), dp(60)); auto* d = ImGui::GetWindowDrawList(); const float r = dp(11), x0 = i.a.x + r, x1 = i.b.x - r, y = i.b.y - dp(17);
  const bool dragging = i.held && g_touch.axis == 1; bool changed = false; float now = g_held == text ? g_heldValue : value;
  if (dragging || i.tapped) {
    float t = std::clamp((g_touch.pos.x - x0) / (x1 - x0), 0.0f, 1.0f); now = std::clamp(low + std::round(t * (high - low) / step) * step, low, high);
    if (late && dragging) { g_held = text; g_heldValue = now; } else if (now != value) { value = now; changed = true; }
  } else if (g_held == text) { g_held = nullptr; if (now != value) { value = now; changed = true; } }
  const float x = x0 + (x1 - x0) * std::clamp((now - low) / (high - low), 0.0f, 1.0f); ImVec2 size = measure(shown);
  label({ i.a.x, i.a.y + dp(6) }, kText, text); label({ i.b.x - size.x, i.a.y + dp(6) }, g_held == text ? kAccent : kDim, shown);
  d->AddRectFilled({ x0, y - dp(2) }, { x1, y + dp(2) }, kLine, dp(2)); d->AddRectFilled({ x0, y - dp(2) }, { x, y + dp(2) }, kAccent, dp(2)); d->AddCircleFilled({ x, y }, dragging ? r + dp(3) : r, kAccent);
  return changed;
}
// For ranges that span several sizes: the middle of the track is fine-grained near zero, or near the low end.
bool wideSlider(const char* text, const std::string& shown, float low, float high, float step, float& value) {
  if (high - low <= step * 400) return slider(text, shown, low, high, step, value);
  auto bend = [&](float v) { return low < 0 && high > 0 ? std::cbrt(v / std::max(-low, high)) : std::cbrt((v - low) / (high - low)); };
  auto back = [&](float t) { const float v = low < 0 && high > 0 ? t * t * t * std::max(-low, high) : low + t * t * t * (high - low); return std::clamp(v, low, high); };
  float t = bend(value); if (!slider(text, shown, bend(low), bend(high), 0.002f, t)) return false;
  float v = back(t); const float size = std::max(step, std::pow(10.0f, std::floor(std::log10(std::max(std::fabs(v), 1e-9f))) - 1)); value = std::clamp(std::round(v / size) * size, low, high);
  return true;
}
// A row with the choice that is set. It unfolds to a list. Returns the tapped index or -1.
int options(const char* text, const char* const* names, int count, int selected) {
  ImGui::PushID("options"); bool& open = g_sections[ImGui::GetID(text)]; Item i = item(text, rowWidth(), dp(48)); if (i.tapped) open = !open;
  auto* d = ImGui::GetWindowDrawList(); const float y = (i.a.y + i.b.y - g_body->FontSize) / 2; const std::string now = selected >= 0 ? names[selected] : "Other"; const ImVec2 size = measure(now);
  if (i.held) d->AddRectFilled(i.a, i.b, kPressed, dp(8));
  label({ i.a.x, y }, kText, text); d->AddRectFilled({ i.b.x - size.x - dp(20), i.a.y + dp(8) }, { i.b.x, i.b.y - dp(8) }, open ? kAccent : kRow, dp(8)); label({ i.b.x - size.x - dp(10), y }, open ? kOnAccent : kText, now);
  int tapped = -1;
  if (open) {
    ImGui::PushID(text);
    for (int k = 0; k < count; ++k) {
      ImGui::PushID(k); Item o = item("o", rowWidth(), dp(42)); ImGui::PopID(); d->AddRectFilled(o.a, o.b - ImVec2(0, 1), kRow); if (o.held) d->AddRectFilled(o.a, o.b, kPressed);
      label({ o.a.x + dp(16), (o.a.y + o.b.y - g_body->FontSize) / 2 }, k == selected ? kAccent : kText, names[k]); if (o.tapped) { tapped = k; open = false; }
    }
    ImGui::PopID();
  }
  ImGui::PopID(); return tapped;
}
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wformat-nonliteral"
void shownNumber(char* out, size_t size, const char* format, float v) { std::snprintf(out, size, format, double(v)); }
#pragma GCC diagnostic pop
float shownValue(const char* text, float value) { return g_held == text ? g_heldValue : value; }

// ---------------------------------------------------------------- pages

#include "light_pages.inc"
#include "look_pages.inc"
#include "debug_page.inc"

// The preset of rtx.particles.globalPreset, as in the desktop's menu "Particle System".
void particlePreset() {
  auto key = [](const char* name) { return std::string("rtx.particles.globalPreset.") + name; };
  auto value = [&](const char* name, const char* text, const char* shown, float low, float high, float step) {
    float v = number(key(name).c_str());
    char t[48];
    shownNumber(t, sizeof(t), shown, v);
    if (wideSlider(text, t, low, high, step, v)) {
      set(key(name).c_str(), step >= 1 ? std::round(v) : v);
    }
  };
  auto onOff = [&](const char* name, const char* text) {
    const bool on = flag(key(name).c_str());
    if (toggle(text, on)) {
      set(key(name).c_str(), !on);
    }
    return on;
  };
  // A setting with several numbers, one slider for each.
  auto several = [&](const char* name, std::initializer_list<const char*> texts, const char* shown, float low, float high, float step) {
    std::string now;
    g_host->get(key(name).c_str(), now);
    float v[4] = {};
    std::sscanf(now.c_str(), "%f , %f , %f , %f", &v[0], &v[1], &v[2], &v[3]);
    bool changed = false;
    int k = 0;
    for (const char* text : texts) {
      char t[48];
      shownNumber(t, sizeof(t), shown, v[k]);
      changed |= wideSlider(text, t, low, high, step, v[k++]);
    }
    if (changed) {
      std::string all;
      for (int i = 0; i < k; ++i) {
        all += (i ? ", " : "") + format("%.6g", double(v[i]));
      }
      g_host->set(key(name).c_str(), all);
    }
  };
  auto color = [&](const char* name, const char* text) {
    std::string now;
    g_host->get(key(name).c_str(), now);
    float v[4] = { 1, 1, 1, 1 };
    std::sscanf(now.c_str(), "%f , %f , %f , %f", &v[0], &v[1], &v[2], &v[3]);
    if (section(text, v)) {
      several(name, { "Red", "Green", "Blue", "Opacity" }, "%.2f", 0, 1, 0.01f);
      endSection();
    }
  };
  auto choose = [&](const char* name, const char* text, std::initializer_list<const char*> names) {
    if (int k = options(text, names.begin(), int(names.size()), int(number(key(name).c_str()))); k >= 0) {
      set(key(name).c_str(), k);
    }
  };
  value("numberOfParticlesPerMaterial", "Most particles per material", "%.0f", 1, 20000, 1);
  if (section("Spawn")) {
    value("spawnRatePerSecond", "Particles per second", "%.0f", 0, 5000, 1);
    value("spawnBurstDuration", "Time between bursts", "%.2f s", 0, 60, 0.05f);
    onOff("useSpawnTexcoords", "Use the emitter's texture coordinates");
    several("maxSpawnVelocity", { "Top speed X", "Top speed Y", "Top speed Z" }, "%.0f cm/s", -1, 5000, 1);
    value("initialVelocityFromMotion", "Speed from the emitter's motion", "%.2f", -10, 10, 0.01f);
    value("initialVelocityFromNormal", "Speed away from the surface", "%.0f cm/s", -5000, 5000, 1);
    value("initialVelocityConeAngleDegrees", "Spread", "%.0f\xC2\xB0", 0, 180, 1);
    value("initialRotationDeviationDegrees", "Random turn", "%.0f\xC2\xB0", 0, 180, 1);
    value("minParticleLife", "Shortest life", "%.2f s", 0.05f, 60, 0.05f);
    value("maxParticleLife", "Longest life", "%.2f s", 0.05f, 60, 0.05f);
    several("minSpawnSize", { "Smallest width", "Smallest height" }, "%.1f cm", 0.1f, 1000, 0.1f);
    several("maxSpawnSize", { "Largest width", "Largest height" }, "%.1f cm", 0.1f, 1000, 0.1f);
    value("minSpawnRotationSpeed", "Slowest rotation", "%.2f", -100, 100, 0.05f);
    value("maxSpawnRotationSpeed", "Fastest rotation", "%.2f", -100, 100, 0.05f);
    color("minSpawnColor", "Color, from");
    color("maxSpawnColor", "Color, to");
    endSection();
  }
  if (section("At the end of its life")) {
    several("maxTargetVelocity", { "Top speed X", "Top speed Y", "Top speed Z" }, "%.0f cm/s", -1, 5000, 1);
    several("minTargetSize", { "Smallest width", "Smallest height" }, "%.1f cm", 0, 1000, 0.1f);
    several("maxTargetSize", { "Largest width", "Largest height" }, "%.1f cm", 0, 1000, 0.1f);
    value("minTargetRotationSpeed", "Slowest rotation", "%.2f", -100, 100, 0.05f);
    value("maxTargetRotationSpeed", "Fastest rotation", "%.2f", -100, 100, 0.05f);
    color("minTargetColor", "Color, from");
    color("maxTargetColor", "Color, to");
    endSection();
  }
  if (section("Motion")) {
    value("gravityForce", "Gravity", "%.0f cm/s\xC2\xB2", -1000, 1000, 1);
    note("Below zero, the particles fall. Above zero, they rise.");
    value("dragCoefficient", "Air drag", "%.2f", 0, 100, 0.01f);
    if (section("Attractor")) {
      several("attractorPosition", { "Position X", "Position Y", "Position Z" }, "%.1f", -100000, 100000, 0.1f);
      value("attractorRadius", "Radius", "%.0f cm", 0, 100000, 1);
      value("attractorForce", "Force", "%.0f cm/s\xC2\xB2", -10000, 10000, 1);
      endSection();
    }
    onOff("restrictVelocityX", "No motion along X");
    onOff("restrictVelocityY", "No motion along Y");
    onOff("restrictVelocityZ", "No motion along Z");
    dim(!onOff("enableCollisionDetection", "Collide with the scene"));
    choose("collisionMode", "On a hit", { "Bounce", "Stop", "Disappear" });
    value("collisionRestitution", "Bounce strength", "%.2f", 0, 1, 0.01f);
    value("collisionThickness", "Thickness of surfaces", "%.0f cm", 0, 10000, 1);
    note("Particles hit what is in the picture. Things out of view do not stop them.");
    undim();
    dim(!onOff("useTurbulence", "Turbulence"));
    value("turbulenceForce", "Turbulence force", "%.0f cm/s\xC2\xB2", 0, 1000, 1);
    value("turbulenceFrequency", "Turbulence frequency", "%.3f", 0, 10, 0.001f);
    undim();
    endSection();
  }
  if (section("Look")) {
    onOff("alignParticlesToVelocity", "Point along the motion");
    dim(!onOff("enableMotionTrail", "Motion trail"));
    value("motionTrailMultiplier", "Trail length", "%.2f", 0.01f, 100, 0.01f);
    undim();
    choose("billboardType", "Facing", { "The camera", "The camera, upright", "The camera's place", "Up" });
    choose("spriteSheetMode", "Pictures of a sprite sheet", { "As the material says", "One after another", "A random one" });
    choose("randomFlipAxis", "Random mirroring", { "None", "Sideways", "Upside down", "Both" });
    endSection();
  }
}

void qualityPage() {
  struct Preset { float scale; int bounces, samples, passes; }; static const Preset kAll[2][3] = { { { 0.35f, 0, 1, 4 }, { 0.5f, 1, 1, 4 }, { 0.75f, 2, 1, 5 } }, { { 0.25f, 0, 1, 4 }, { 0.35f, 1, 1, 4 }, { 0.6f, 2, 1, 5 } } };
  const Preset* const presets = kAll[g_host->stats().hardware ? 1 : 0];   // with ray tracing hardware, full detail makes up for the lower resolution
  static const char* const names[3] = { "Fast", "Balanced", "High" };
  auto value = [](const char* key, const char* name, const char* shown, float low, float high, float step) { float v = number(key); char text[48]; shownNumber(text, sizeof(text), shown, v); if (wideSlider(name, text, low, high, step, v)) set(key, step >= 1 ? std::round(v) : v); };
  auto onOff = [](const char* key, const char* name) { const bool on = flag(key); if (toggle(name, on)) set(key, !on); return on; };
  float scale = number("rtx.resolutionScale"); float bounces = number("rtx.pathMaxBounces"), samples = number("mobile.samplesPerPixel"), passes = number("mobile.denoisePasses"), history = number("mobile.maxHistory");
  int now = -1; for (int k = 0; k < 3; ++k) if (std::fabs(presets[k].scale - scale) < 0.005f && presets[k].bounces == int(bounces) && presets[k].samples == int(samples) && presets[k].passes == int(passes)) now = k;
  if (int k = segments("preset", names, 3, now); k >= 0) { set("rtx.resolutionScale", presets[k].scale); set("rtx.pathMaxBounces", presets[k].bounces); set("mobile.samplesPerPixel", presets[k].samples); set("mobile.denoisePasses", presets[k].passes); set("mobile.fullDetail", true); g_host->set("rtx.atmosphere.qualityLevel", std::to_string(2 - k)); return; }
  gap(6);
  // The looks set what makes traced light easy to see. Each of them is a handful of settings that are also elsewhere in the menu.
  struct Look { float materials, bounces; bool numos, haze, bloom; };
  static const Look looks[3] = { { 0, 1, false, false, false }, { 0.6f, 2, false, false, true }, { 0.8f, 3, true, true, true } };
  static const char* const lookNames[3] = { "Natural", "Strong", "Cinematic" };
  int look = -1;
  for (int k = 0; k < 3; ++k) {
    const Look& l = looks[k];
    if (std::fabs(number("mobile.materialsFromTextures") - l.materials) < 0.01f && int(bounces) == int(l.bounces) && (number("rtx.skyMode") == 1) == l.numos && flag("rtx.volumetrics.enable") == l.haze && flag("rtx.bloom.enable") == l.bloom) look = k;
  }
  if (int k = segments("look", lookNames, 3, look); k >= 0) {
    const Look& l = looks[k];
    set("mobile.materialsFromTextures", l.materials);
    set("rtx.pathMaxBounces", int(l.bounces));
    set("rtx.skyMode", l.numos ? 1 : 0);
    set("rtx.volumetrics.enable", l.haze);
    set("rtx.bloom.enable", l.bloom);
    if (l.haze) {
      set("rtx.volumetrics.transmittanceMeasurementDistanceMeters", 120.0f);
    }
    return;
  }
  note("How strongly the path tracing shows. Strong adds shine and bumps to the game's textures. Cinematic adds the Numos sky and light in the air, for fast phones.");
  gap(6);
  if (slider("Resolution", format("%.0f%%", double(shownValue("Resolution", scale) * 100)), 0.1f, 1, 0.05f, scale, true)) set("rtx.resolutionScale", scale);
  if (const Stats s = g_host->stats(); scale < 0.99f && std::min(s.width, s.height) == 240) note("This game draws a small picture. It is traced with 240 lines while the GPU keeps up.");
  const int upscaler = int(number("mobile.upscaler"));
  if (toggle("Full detail at low resolution", flag("mobile.fullDetail"))) set("mobile.fullDetail", !flag("mobile.fullDetail"));
  note(g_host->stats().hardware || !flag("mobile.skipRaster") ? "Only the light has the low resolution. Textures and edges stay sharp." : "Has no effect while the game's own 3D draw is skipped, because the details come from there."); gap(4);
  static const char* const upscalers[4] = { "Automatic", "Snapdragon GSR 1", "Snapdragon GSR 2", "Remix Plus SR" };
  if (int k = options("Upscaler", upscalers, 4, upscaler); k >= 0) set("mobile.upscaler", k);
  static const char* const about[4] = { "Rays or the game's own picture give the details that a low resolution leaves out.", "One pass that enlarges the picture and sharpens its edges. Without full detail it looks painted at a low resolution.",
    "Collects the picture over several frames, which smooths edges and fine textures. Needs more memory. Without full detail it is soft at a low resolution.",
    "Our own. Collects sharp detail over several frames, with textures as fine as in 4K, and keeps edges smooth and crisp." };
  note(about[std::clamp(upscaler, 0, 3)]); gap(4);
  if (upscaler >= 2) {
    // In the order of the names, the numbers of rtx.qualityDLSS.
    static const int numbers[] = { 4, 5, 3, 2, 1, 0 };
    static const char* const qualities[] = { "Auto", "Full resolution", "Quality", "Balanced", "Performance", "Ultra performance" };
    int quality = 0;
    for (int k = 0; k < 6; ++k) {
      if (numbers[k] == int(number("rtx.qualityDLSS"))) quality = k;
    }
    if (int k = options("Upscaler quality", qualities, 6, quality); k >= 0) set("rtx.qualityDLSS", numbers[k]);
  }
  if (upscaler == 3) {
    static const int lines[] = { 0, 1440, 2160 };
    static const char* const lineNames[] = { "Of the screen", "1440 lines", "2160 lines, 4K" };
    const int now = int(number("mobile.superResolution.lines"));
    if (int k = options("Picture", lineNames, 3, now == 2160 ? 2 : now == 1440 ? 1 : 0); k >= 0) set("mobile.superResolution.lines", lines[k]);
    value("mobile.superResolution.sharpness", "Sharpness", "%.2f", 0, 1, 0.01f);
  }
  if (slider("Light bounces", format("%.0f", double(bounces)), 0, 4, 1, bounces)) set("rtx.pathMaxBounces", int(bounces));
  if (slider("Rays per pixel", format("%.0f", double(samples)), 1, 8, 1, samples)) set("mobile.samplesPerPixel", int(samples));
  if (slider("Noise filter", passes < 1 ? "Off" : format("%.0f", double(passes)), 0, 5, 1, passes)) set("mobile.denoisePasses", int(passes));
  if (slider("Light smoothing", format("%.0f frames", double(history)), 1, 64, 1, history)) set("mobile.maxHistory", int(history));
  if (toggle("Skip the game's own 3D draw", flag("mobile.skipRaster"))) set("mobile.skipRaster", !flag("mobile.skipRaster"));
  note("Faster. Turn it off if effects or menus go missing.");
  if (!g_host->stats().hardware) note("This phone has no ray tracing hardware, so its ordinary shader cores trace the rays. A low resolution helps the most.");
  static const char* const automatic[3] = { "Never", "Without ray tracing hardware", "Always" }; const int lower = int(number("mobile.autoResolution"));
  if (int k = options("Adapt when slow", automatic, 3, lower); k >= 0) set("mobile.autoResolution", k);
  if (lower) { float ms = number("mobile.autoResolutionMs"); if (slider("Longest ray tracing time", format("%.0f ms", double(ms)), 10, 200, 5, ms)) set("mobile.autoResolutionMs", ms); }
  if (section("Path tracer")) {
    dim(!onOff("rtx.sharc.indirectFromCache", "Light cache"));
    note("Remembers the light of surfaces, so one bounce shows the light of many. Needs ray tracing hardware.");
    value("rtx.sharc.gridScale", "Fineness of the cache", "%.0f", 10, 200, 1);
    value("rtx.sharc.accumulationFrames", "Frames it collects", "%.0f", 1, 64, 1);
    value("rtx.sharc.minSampleCount", "Fewest samples before use", "%.0f", 0, 32, 1);
    value("rtx.sharc.staleFrames", "Forgets after", "%.0f frames", 8, 128, 1);
    undim();
    onOff("rtx.enableDirectLighting", "Direct light"); onOff("rtx.enableSecondaryBounces", "Bounced light");
    dim(!onOff("rtx.enableRussianRoulette", "End dim paths early")); value("rtx.pathMinBounces", "Bounces before that", "%.0f", 0, 4, 1); value("rtx.russianRouletteMaxContinueProbability", "Most likely to go on", "%.2f", 0.1f, 1, 0.01f); undim();
    value("rtx.fireflyFilteringLuminanceThreshold", "Firefly limit", "%.0f", 1, 1000, 1); endSection();
  }
  if (section("Bloom")) {
    dim(!onOff("rtx.bloom.enable", "Bloom")); value("rtx.bloom.burnIntensity", "Strength", "%.2f", 0, 5, 0.05f); value("rtx.bloom.luminanceThreshold", "Threshold", "%.2f", 0, 4, 0.01f); value("rtx.bloom.steps", "Reach", "%.0f", 1, 8, 1); undim(); endSection();
  }
  if (section("Particle system")) {
    dim(!onOff("rtx.particles.enable", "Particles"));
    note("Mark a texture as Particle Emitters on the Textures page, and particles rise from it.");
    onOff("rtx.particles.enableSpawning", "New particles");
    value("rtx.particles.timeScale", "Speed of time", "%.2f", 0, 1, 0.01f);
    value("rtx.particles.minScreenSize", "Smallest size on the screen", "%.1f px", 0, 16, 0.1f);
    if (section("Jump guard")) {
      dim(!onOff("rtx.particles.enableDiscontinuityGuard", "Ignore jumps of the emitter"));
      value("rtx.particles.discontinuityFactor", "Tolerance", "%.1f", 1, 100, 0.1f);
      value("rtx.particles.discontinuityFloor", "Smallest jump", "%.1f cm", 0, 100, 0.1f);
      undim();
      endSection();
    }
    if (section("Settings of tagged emitters")) {
      particlePreset();
      endSection();
    }
    value("rtx.particleSoftnessFactor", "Soft edges at surfaces", "%.2f", 0, 1, 0.01f);
    undim();
    endSection();
  }
  dustSection();
  waterSection();
  focusSection();
  if (section("Lens effects")) {
    dim(!onOff("rtx.postfx.enable", "Lens effects"));
    onOff("rtx.postfx.enableVignette", "Dark corners"); value("rtx.postfx.vignetteIntensity", "Darkness", "%.2f", 0, 5, 0.05f); value("rtx.postfx.vignetteRadius", "Radius", "%.2f", 0, 1.4f, 0.01f); value("rtx.postfx.vignetteSoftness", "Softness", "%.2f", 0, 1, 0.01f);
    onOff("rtx.postfx.enableMotionBlur", "Motion blur"); value("rtx.postfx.exposureFraction", "Blur length", "%.2f", 0, 1, 0.01f);
    onOff("rtx.postfx.enableChromaticAberration", "Color fringes"); value("rtx.postfx.chromaticAberrationAmount", "Fringe width", "%.3f", 0, 0.1f, 0.001f); value("rtx.postfx.chromaticCenterAttenuationAmount", "Sharp middle", "%.2f", 0, 1, 0.01f);
    undim(); endSection();
  }
  if (section("Materials")) {
    value("mobile.materialsFromTextures", "Materials from textures", "%.2f", 0, 1, 0.01f);
    note("Gives textures without maps of their own a shine and bumps.");
    onOff("rtx.useWhiteMaterialMode", "White materials");
    value("rtx.opaqueMaterial.albedoScale", "Color scale", "%.2f", 0, 2, 0.01f); value("rtx.opaqueMaterial.albedoBias", "Color offset", "%+.2f", -1, 1, 0.01f);
    value("rtx.opaqueMaterial.roughnessScale", "Roughness scale", "%.2f", 0, 2, 0.01f); value("rtx.opaqueMaterial.roughnessBias", "Roughness offset", "%+.2f", -1, 1, 0.01f);
    value("rtx.opaqueMaterial.metallicScale", "Metal scale", "%.2f", 0, 2, 0.01f); value("rtx.opaqueMaterial.metallicBias", "Metal offset", "%+.2f", -1, 1, 0.01f); endSection();
  }
  gameMaterialSection();
  modelSection();
  cullingSection();
  pacingSection();
  if (section("View distance")) {
    const bool on = number("rtx.viewDistance.distanceMode") > 0; if (toggle("Leave out what is far away", on)) set("rtx.viewDistance.distanceMode", on ? 0 : 1);
    dim(!on); value("rtx.viewDistance.distanceThreshold", "Distance", "%.0f", 1, 10000, 1); undim(); endSection();
  }
  debugSection();
}

void simpleSky() {
  static const char* const names[3] = { "No sun", "Auto", "Always" }; const int mode = int(number("rtx.fallbackLightMode"));
  gap(4); if (int k = segments("sun", names, 3, mode); k >= 0) set("rtx.fallbackLightMode", k); gap(4);
  float dir[3], radiance[3];
  if (mode && vector3("rtx.fallbackLightDirection", dir) && vector3("rtx.fallbackLightRadiance", radiance)) {
    const int up = flag("rtx.zUp") ? 2 : 1, side = 3 - up; const float len = std::max(1e-6f, std::sqrt(dir[0] * dir[0] + dir[1] * dir[1] + dir[2] * dir[2])), deg = 57.2957795f;
    float height = std::asin(std::clamp(-dir[up] / len, -1.0f, 1.0f)) * deg, turn = std::atan2(-dir[side], -dir[0]) * deg; if (turn < 0) turn += 360;
    bool moved = slider("Sun height", format("%.0f\xC2\xB0", double(height)), 5, 89, 1, height); moved |= slider("Sun direction", format("%.0f\xC2\xB0", double(turn)), 0, 359, 1, turn);
    if (moved) { dir[up] = -std::sin(height / deg); dir[0] = -std::cos(height / deg) * std::cos(turn / deg); dir[side] = -std::cos(height / deg) * std::sin(turn / deg); set("rtx.fallbackLightDirection", dir); }
    float power = std::max({ radiance[0], radiance[1], radiance[2] }), before = power;
    if (slider("Sun strength", format("%.1f", double(power)), 0.1f, 10, 0.1f, power)) { for (float& c : radiance) c = before > 0 ? c * power / before : power; set("rtx.fallbackLightRadiance", radiance); }
  }
  float sky = number("rtx.skyBrightness"); if (slider("Sky brightness", format("%.1f", double(sky)), 0, 5, 0.1f, sky)) set("rtx.skyBrightness", sky);
}

#include "sky_pages.inc"

void lightPage() {
  float exposure = number("rtx.tonemap.exposureBias"), glow = number("rtx.emissiveIntensity"), colors = number("rtx.vertexColorStrength");
  if (slider("Exposure", format("%+.1f", double(exposure)), -4, 4, 0.1f, exposure)) set("rtx.tonemap.exposureBias", std::fabs(exposure) < 0.05f ? 0.0f : exposure);
  const bool automatic = flag("rtx.autoExposure.enabled"); if (toggle("Auto exposure", automatic)) set("rtx.autoExposure.enabled", !automatic);
  if (automatic && section("Auto exposure settings")) {
    auto value = [](const char* key, const char* name, const char* shown, float low, float high, float step) { float v = number(key); char text[48]; shownNumber(text, sizeof(text), shown, v); if (wideSlider(name, text, low, high, step, v)) set(key, v); };
    value("rtx.autoExposure.halo.target", "Target brightness", "%.2f", 0.02f, 1, 0.01f); value("rtx.autoExposure.halo.speed", "Speed", "%.1f", 0.1f, 10, 0.1f); value("rtx.autoExposure.halo.centreWeight", "Weight of the middle", "%.2f", 0, 1, 0.01f);
    value("rtx.autoExposure.halo.minEv", "Darkest", "%+.1f EV", -16, 16, 0.1f); value("rtx.autoExposure.halo.maxEv", "Brightest", "%+.1f EV", -16, 16, 0.1f); value("rtx.autoExposure.halo.skyWeightMax", "Weight of the sky", "%.2f", 0, 1, 0.01f);
    value("rtx.autoExposure.halo.minCoverage", "Smallest share", "%.2f", 0, 1, 0.01f); value("rtx.autoExposure.halo.compensationNightStops", "Night compensation", "%+.1f stops", -8, 8, 0.1f); endSection();
  }
  if (int(number("rtx.skyMode")) == 1 && g_host->stats().sky == 2) note("The Numos sky brings the sun, the moon and the sky light. They are on the Sky page.");
  if (slider("Glow strength", format("%.1f", double(glow)), 0, 10, 0.1f, glow)) set("rtx.emissiveIntensity", glow);
  if (slider("Vertex colors", format("%.0f%%", double(colors * 100)), 0, 1, 0.05f, colors)) set("rtx.vertexColorStrength", colors);
  fallbackLightSection();
  gameLightSection();
  volumetricSection();
  lightTextureSection();
  gradeSection();
  lightViewSection();
  if (toggle("Up is the Z axis", flag("rtx.zUp"))) set("rtx.zUp", !flag("rtx.zUp"));
  note("Turn this on if the light comes from the side.");
}

void texturePage() {
  static const char* const names[4] = { "World", "UI", "Sky", "Ignore" }; auto list = g_host->textures();
  if (list.empty()) { note("No textures yet. They appear here once the game draws a 3D scene."); return; }
  auto picked = std::find_if(list.begin(), list.end(), [](const TextureItem& t) { return t.hash == g_picked; });
  if (picked == list.end()) { g_picked = 0; note(g_tapPicks ? g_picking == 2 ? "Nothing that is traced lies there. Tap something else, or a texture below." : "Tap something in the picture or a texture below, then say what it is." : "Tap a texture, then say what it is."); }
  else { note(picked->glTexture ? format("%016llX  %u\xC3\x97%u", static_cast<unsigned long long>(picked->hash), picked->width, picked->height) : format("%016llX  objects without a texture", static_cast<unsigned long long>(picked->hash)));
    if (const Block& b = g_host->block(picked->hash); !b.name.empty()) note(b.pictures.size() > 1 ? format("%s, a block with %zu pictures. A tag is for all of them.", b.name.c_str(), b.pictures.size()) : b.name);
    gap(4); if (int k = segments("tag", names, 4, picked->tag); k >= 0) g_host->tag(picked->hash, Tag(k));
    if (g_host->building()) note("Preparing the shaders for this mark\xE2\x80\xA6 The game can stand still meanwhile. This happens once.");
    static const std::pair<const char*, const char*> more[] = { { "rtx.worldSpaceUiTextures", "World Space UI Texture" }, { "rtx.worldSpaceUiBackgroundTextures", "World Space UI Background Texture" }, { "rtx.hideInstanceTextures", "Hide Texture Instance" }, { "rtx.lightmapTextures", "Lightmap Texture" }, { "rtx.ignoreLights", "Ignore Lights" },
      { "rtx.particleTextures", "Particle Texture" }, { "rtx.hairCardTextures", "Hair Cards Texture" }, { "rtx.hexTilingTextures", "Hide Texture Repetition" }, { "rtx.beamTextures", "Beam Texture" }, { "rtx.decalTextures", "Decal Texture" },
      { "rtx.terrainTextures", "Terrain Texture" }, { "rtx.animatedWaterTextures", "Water Texture" }, { "rtx.antiCulling.antiCullingTextures", "Anti-Culling Texture" }, { "rtx.postfx.motionBlurMaskOutTextures", "Motion Blur Mask-Out Texture" }, { "rtx.opacityMicromapIgnoreTextures", "Opacity Micromap Ignore Texture" }, { "rtx.raytracedRenderTargetTextures", "Raytraced Render Target Texture" },
      { "rtx.glowTextures", "Glow Texture, bright parts emit" }, { "rtx.lightConverter", "Add Light to Textures" }, { "rtx.playerModelTextures", "Player Model Texture" }, { "rtx.playerModelBodyTextures", "Player Model Body Texture" }, { "rtx.viewModelTextures", "View Model Texture, hands and weapons" }, { "rtx.eyeTextures", "Eye Texture" },
      { "rtx.particleEmitterTextures", "Particle Emitters" }, { "rtx.smoothNormalsTextures", "Smooth Normals" }, { "rtx.ignoreAlphaOnTextures", "Ignore Alpha Channel" }, { "rtx.ignoreBakedLightingTextures", "Ignore Baked Lighting" } };
    int marks = 0; for (auto& [key, name] : more) marks += g_host->in(key, picked->hash);
    if (section(marks ? "More categories (in use)" : "More categories", nullptr, "categories")) {
      for (auto& [key, name] : more) { const bool on = g_host->in(key, picked->hash); if (toggle(name, on)) g_host->put(key, picked->hash, !on); }
      auto value = [](const char* key, const char* name, const char* shown, float low, float high, float step) { float v = number(key); char t[48]; shownNumber(t, sizeof(t), shown, v); if (wideSlider(name, t, low, high, step, v)) set(key, v); };
      if (g_host->in("rtx.ignoreLights", picked->hash) && !flag("mobile.gameLights")) note("Needs \"Lights of the game\" under Stats, How this game draws.");
      if (g_host->in("rtx.postfx.motionBlurMaskOutTextures", picked->hash) && !(flag("rtx.postfx.enable") && flag("rtx.postfx.enableMotionBlur"))) note("Needs the motion blur, on the Quality page.");
      if (g_host->in("rtx.lightConverter", picked->hash)) addedLightRows();
      if (g_host->in("rtx.glowTextures", picked->hash)) glowRows();
      if (g_host->in("rtx.terrainTextures", picked->hash)) {
        value("rtx.terrainBaker.material.properties.roughnessConstant", "Terrain roughness", "%.2f", 0, 1, 0.01f);
        value("rtx.terrainBaker.material.properties.metallicConstant", "Terrain metal", "%.2f", 0, 1, 0.01f);
        note("All of the terrain shares these.");
      }
      if (g_host->in("rtx.hexTilingTextures", picked->hash)) {
        toggleRow("rtx.hexTiling.enable", "Hide repetition");
        value("rtx.hexTiling.cellSize", "Size of a cell", "%.2f of the texture", 0.1f, 4, 0.05f);
        value("rtx.hexTiling.blendSharpness", "Hardness of the borders", "%.0f", 1, 64, 1);
      }
      if (g_host->in("rtx.eyeTextures", picked->hash)) eyeRows();
      if (g_host->in("rtx.viewModelTextures", picked->hash) && !flag("rtx.viewModel.enable")) note("Needs \"Hands, weapons and players\" on the Quality page.");
      if (g_host->in("rtx.particleEmitterTextures", picked->hash)) {
        if (!flag("rtx.particles.enable")) note("Particles are switched off, on the Quality page.");
        note("All emitters with this tag share these settings.");
        if (section("Particle settings")) {
          particlePreset();
          endSection();
        }
      }
      endSection();
    } }
  if (toggle("Tap the picture to choose", g_tapPicks)) g_tapPicks = !g_tapPicks;
  if (!g_tapPicks) note("The game gets the taps next to this menu.");
  gap(8);
  const float width = rowWidth(), space = dp(8); const int columns = std::max(2, int((width + space) / (dp(88) + space))); const float cell = std::floor((width - space * float(columns - 1)) / float(columns)); auto* d = ImGui::GetWindowDrawList();
  // An emulator's own buttons come last, so that they do not bury the game's textures.
  const auto around = std::stable_partition(list.begin(), list.end(), [](const TextureItem& t) { return !t.around; });
  const std::vector<uint64_t> together = g_picked ? g_host->block(g_picked).pictures : std::vector<uint64_t>();
  auto tiles = [&](auto from, auto to) { int n = 0; for (auto it = from; it != to; ++it) { const TextureItem& t = *it;
    if (n++ % columns) ImGui::SameLine(0, space);
    ImGui::PushID(int(t.hash)); ImGui::PushID(int(t.hash >> 32)); Item i = item("t", cell, cell); ImGui::PopID(); ImGui::PopID();
    d->AddRectFilled(i.a, i.b, kRow, dp(6)); if (!t.glTexture) { d->AddRectFilled(i.a + ImVec2(dp(3), dp(3)), i.b - ImVec2(dp(3), dp(3)), t.color, dp(4)); } else d->AddImage(ImTextureID(t.glTexture), i.a + ImVec2(dp(3), dp(3)), i.b - ImVec2(dp(3), dp(3)), { 0, 1 }, { 1, 0 });
    if (t.tag != kWorld) { ImVec2 s = measure(names[t.tag]), a = { i.a.x + dp(3), i.b.y - s.y - dp(7) }; d->AddRectFilled(a, a + s + ImVec2(dp(10), dp(4)), kAccent, dp(4)); label(a + ImVec2(dp(5), dp(2)), kOnAccent, names[t.tag]); }
    if (std::find(together.begin(), together.end(), t.hash) != together.end()) d->AddRect(i.a, i.b, kAccent, dp(6), 0, dp(3));
    if (i.tapped) g_picked = t.hash;
    if (n % columns == 0) ImGui::SetCursorPosY(ImGui::GetCursorPosY() + space);
  } };
  if (list.begin() != around) {
    note(format("%d textures of the game", int(around - list.begin())));
  }
  tiles(list.begin(), around);
  if (list.begin() == around) note("Nothing of the game yet. A core that only hands over finished pictures has no textures to mark.");
  if (around != list.end()) {
    gap(8);
    if (section("Buttons and menus of the emulator")) {
      tiles(around, list.end());
      endSection();
    }
  }
}

// "/storage/emulated/0/Android/media/com.game" as a file manager shows it.
std::string friendly(std::string path) {
  for (const char* start : { "/storage/emulated/0/", "/sdcard/" }) if (const size_t n = std::strlen(start); !path.compare(0, n, start)) { path = "Internal storage/" + path.substr(n); break; }
  std::string out; for (char c : path) if (c == '/') { if (!out.empty()) out += " > "; } else out += c;
  return out;
}

void modsPage() {
  const std::string folder = g_host->dataFolder(); const Export e = g_host->exported(); const Mods m = g_host->mods();
  label(ImGui::GetCursorScreenPos(), kText, "Export"); gap(24);
  note("Saves what is on the screen as USD, like a capture on the desktop: meshes, materials, textures, lights and the camera."); gap(8);
  if (button(e.state == 1 ? ("Saving, " + e.text).c_str() : "Export the scene as USD", rowWidth(), true, e.state != 1 && !folder.empty())) { g_host->exportScene(); g_prompt = true; g_copied = 0; }
  gap(8); note(folder.empty() ? "Android did not give a folder to save to." : "Goes to " + friendly(folder + "/rtx-remix/captures")); gap(14);

  label(ImGui::GetCursorScreenPos(), kText, "Replacements"); gap(24);
  if (m.loading) note("Reading the mods\xE2\x80\xA6"); else if (!m.mods) note("No mod was found. Put a Remix mod's folder, with its mod.usda, into " + friendly(folder + "/rtx-remix/mods")); else note(format("%u %s: %s", m.mods, m.mods == 1 ? "mod" : "mods", m.names.c_str()));
  if (m.mods && !m.loading) note(format("Replaces %u materials and %u meshes. %u textures are loaded.", m.materials, m.meshes, m.textures));
  if (m.problems) note(format("%u %s. The first: %s", m.problems, m.problems == 1 ? "problem" : "problems", m.firstProblem.c_str()));
  auto onOff = [](const char* key, const char* name) { const bool on = flag(key); if (toggle(name, on)) set(key, !on); return on; };
  dim(!onOff("rtx.enableReplacementAssets", "Enable Enhanced Assets")); onOff("rtx.enableReplacementMaterials", "Enhanced Materials"); onOff("rtx.enableReplacementMeshes", "Enhanced Meshes"); onOff("rtx.enableReplacementLights", "Enhanced Lights"); undim(); gap(6);
  float size = number("mobile.replacementTextureSize"); if (slider("Largest texture", format("%.0f", double(size)), 256, 4096, 256, size, true)) { set("mobile.replacementTextureSize", int(size)); g_host->reloadMods(); }
  float memory = number("mobile.replacementMemoryMB");
  if (slider("Memory for textures", format("%.0f MB", double(memory)), 64, 2048, 64, memory, true)) {
    set("mobile.replacementMemoryMB", int(memory));
    g_host->reloadMods();
  }
  if (button("Reload Enhancements", rowWidth(), false, !m.loading)) g_host->reloadMods();
}

// Says where the export is. It lies over the whole picture until it is closed.
void prompt(float W, float H) {
  const Export e = g_host->exported(); const float width = std::min(dp(400), W - dp(24)), pad = dp(20), inner = width - pad * 2; const std::string raw = e.folder + "/" + e.text, shown = friendly(e.folder);
  auto tall = [&](const std::string& t) { return g_body->CalcTextSizeA(g_body->FontSize, 1e9f, inner, t.c_str()).y; }; const char* const from = "To copy it to a PC, connect the phone with USB, choose \"File transfer\", and open this folder.";
  const std::string what = format("%u meshes, %u materials, %u textures", e.meshes, e.materials, e.textures); const float height = pad * 2 + dp(32) + (e.state == 2 ? tall(what) + tall(e.text) + tall(shown) + tall(from) + dp(34 + 58) : e.state == 3 ? tall(e.text) + dp(12 + 58) : tall(e.text + " files. The game goes on meanwhile.") + dp(12 + 58));
  const ImVec2 a = { std::round((W - width) / 2), std::round(std::max(dp(8), (H - height) / 2)) }; ImGui::SetNextWindowPos({ 0, 0 }); ImGui::SetNextWindowSize({ W, H }); ImGui::PushStyleColor(ImGuiCol_WindowBg, IM_COL32(0, 0, 0, 150)); ImGui::PushStyleColor(ImGuiCol_Text, kText);
  ImGui::Begin("Prompt", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoNav);
  ImGui::GetWindowDrawList()->AddRectFilled(a, a + ImVec2(width, height), kPanel | 0xff000000u, dp(16)); ImGui::SetCursorScreenPos(a + ImVec2(pad, pad)); ImGui::BeginChild("prompt", { inner, height - pad * 2 }, 0, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoBackground);
  label(ImGui::GetCursorScreenPos(), kText, e.state == 2 ? "The scene was saved" : e.state == 3 ? "The scene was not saved" : "Saving the scene\xE2\x80\xA6", g_title); gap(32);
  auto line = [](const std::string& t) { ImGui::PushTextWrapPos(0); ImGui::TextUnformatted(t.c_str()); ImGui::PopTextWrapPos(); };
  if (e.state == 2) {
    note(what); gap(10); line(e.text); gap(4); ImGui::PushStyleColor(ImGuiCol_Text, kAccent); line(shown); ImGui::PopStyleColor(); gap(10); note(from); gap(10);
    if (button(g_copied == 1 ? "Copied" : g_copied == 2 ? "Could not copy" : "Copy the path", std::floor(inner * 0.55f))) g_copied = copyText(raw) ? 1 : 2;
    ImGui::SameLine(0, dp(10)); if (button("OK", inner - std::floor(inner * 0.55f) - dp(10), true)) g_prompt = false;
  } else if (e.state == 3) { note(e.text); gap(12); if (button("OK", inner, true)) g_prompt = false; }
  else { note(e.text + " files. The game goes on meanwhile."); gap(12); if (button("Go on playing", inner, true)) g_prompt = false; }
  ImGui::EndChild(); ImGui::End(); ImGui::PopStyleColor(2);
}

// How the wrapper reads the game. The names say what the game does.
void readingSection() {
  if (section("How this game draws")) {
    note("Each of these fits a few games only. Games that are known to need one start with it on."); gap(4);
    auto onOff = [](const char* key, const char* name, const char* about) { const bool on = flag(key); if (toggle(name, on)) set(key, !on); note(about); gap(4); };
    onOff("mobile.pictureInScene", "Display drawn into the scene", "Turn this on if the picture is stretched, or the game's own display is gone.");
    onOff("mobile.streamedMeshes", "New geometry every frame", "Turn this on if the number of meshes above keeps growing, or objects flicker.");
    onOff("mobile.matrix.transposed", "Matrices in rows", "Turn this on if objects are scattered or bent.");
    onOff("mobile.matrix.find", "Find the matrices", "Turn this on if nothing is traced. The shaders are run to see which value is the camera, whatever it is called.");
    onOff("mobile.skyFirst", "Sky drawn first", "Turn this on if everything is black. The game then draws a sky dome around the camera before the world.");
    onOff("mobile.otherCameras", "Several cameras", "Turn this on if the report counts many triangles as other camera, or objects are missing.");
    onOff("mobile.projectedVertices", "Points already on the screen", "For emulators that place the points themselves. The scene is rebuilt from their distances. New, so expect faults.");
    if (flag("mobile.projectedVertices")) { float lens = number("mobile.fieldOfView"); if (slider("Field of view", format("%.0f\xC2\xB0", double(lens)), 30, 110, 1, lens)) set("mobile.fieldOfView", int(lens)); note("Shadows and corners look bent when this is wrong."); gap(4); }
    onOff("mobile.gameLights", "Lights of the game", "Traces the lights that the game gives its shaders, instead of the wrapper's own sun. For PSP games, Unity games and others with common names.");
    onOff("mobile.softwareRays", "Without ray tracing hardware", "Traces with a compute shader. Only for a driver whose ray tracing is broken. Save, then start the game again.");
    onOff("mobile.movingOrigin", "World around the player", "Turn this on if the ground is missing or far away, and other objects are where they belong.");
    onOff("mobile.matrix.perVertex", "Matrices in a list", "Turn this on if the parts of an object are all in the same place.");
    onOff("mobile.premultipliedAlpha", "Colors times alpha", "Turn this on if water or glass is too dark.");
    { const bool on = number("mobile.blockTextures") > 1; if (toggle("Blocks on one sheet", on)) set("mobile.blockTextures", on ? 0 : 16); note("Turn this on if the Textures page shows all blocks as one texture. It expects 16 by 16 blocks."); gap(4); }
    onOff("mobile.shaderOpacity", "Opacity from the shader", "Turn this on if water is missing.");
    onOff("mobile.traceVulkan", "Keep Vulkan", "For games that have both Vulkan and OpenGL. They are sent to OpenGL when this is off. Save, then start the game again. New, so expect faults.");
    onOff("mobile.readClipDistances", "Shaders that clip", "Turn this on if surfaces have wrong textures, and the shader log says gl_ClipDistance.");
    onOff("mobile.materialColors", "Colors from the material", "Turn this on if objects without a texture are white. It needs mobile.materialColorNames in the settings file."); endSection();
  }
}

void statsPage() {
  Stats s = g_host->stats(); static float fps = 0; fps = fps > 0 ? fps + (ImGui::GetIO().DeltaTime > 0 ? (1 / ImGui::GetIO().DeltaTime - fps) * 0.05f : 0) : 60;
  auto line = [](const char* name, const std::string& value) { ImVec2 a = ImGui::GetCursorScreenPos(); const float w = rowWidth(); label({ a.x, a.y + dp(6) }, kDim, name); label({ a.x + w - measure(value).x, a.y + dp(6) }, kText, value); ImGui::Dummy({ w, dp(30) }); };
  if (!s.gpu.empty()) note(s.gpu + (s.hardware ? "" : ", software ray tracing"));
  line("Frames per second", format("%.0f", double(fps))); line("Ray tracing time", format("%.1f ms", double(s.gpuMs))); line("Wait for the GPU", format("%.1f ms", double(s.waitMs))); line("Memory", format("%.0f MB", double(s.memoryMb)));
  if (const auto steps = g_host->steps(); !steps.empty() && section("GPU time of each step")) {
    for (const auto& [name, ms] : steps) {
      line(name, format("%.2f ms", double(ms)));
    }
    endSection();
  }
  if (s.width) line("Traced at", format("%u\xC3\x97%u", s.width, s.height));
  line("Objects traced", std::to_string(s.traced)); line("Meshes", std::to_string(s.meshes)); line("Textures", std::to_string(s.textures));
  gap(6); if (s.instanced + s.otherCamera + s.noData + s.noMatrix) note("Left out of the last frame"); else note(s.traced ? "Every 3D draw of the last frame was traced." : "Nothing was traced in the last frame.");
  if (s.instanced) line("Instanced draws", std::to_string(s.instanced));
  if (s.otherCamera) line("Drawn with another camera", std::to_string(s.otherCamera));
  if (s.noData) line("Unreadable geometry", std::to_string(s.noData));
  if (s.noMatrix) line("No camera found", std::to_string(s.noMatrix));
  if (s.failed) line("Textures that failed", std::to_string(s.failed));
  if (!s.missing.empty()) note(s.missing);
  gap(6); readingSection();
  if (section("Shader compiler")) {
    toggleRow("rtx.shader.blockUntilPrewarmed", "Wait for shaders at the start");
    note("Covers the picture until every shader is ready, on the first launch and after an update. Without it, the game runs on and looks as usual until then.");
    toggleRow("rtx.shader.enableAsyncCompilationUI", "Tell when shaders are compiled");
    toggleRow("rtx.shader.prewarmAllVariants", "Compile the shaders of all settings");
    note("Then no setting has to wait later, and the first launch takes longer.");
    valueRow("rtx.shader.asyncCompilationThrottleMilliseconds", "Time for the compiler", "%.0f ms per frame", 0, 200, 1);
    toggleRow("rtx.pipelineCache.persist", "Keep compiled shaders");
    endSection();
  }
  if (toggle("Log shader names", flag("mobile.logDraws"))) set("mobile.logDraws", !flag("mobile.logDraws"));
  if (toggle("Tracy profiler", flag("mobile.profiler"))) set("mobile.profiler", !flag("mobile.profiler"));
  static const char* const states[4] = { "", "Waiting for a PC with Tracy 0.8. The app's How to use tab has the steps.", "Connected. The PC is recording.", "This game may not use the network, so a PC cannot connect to it." };
  if (flag("mobile.profiler") || g_host->profiler() == 3) note(states[std::clamp(g_host->profiler(), 0, 3)]);
}

#include "camera_page.inc"

// The desktop's wait screen. The menu still opens over it.
void shaderScreen(const rpm::ShaderWait& w, float W, float H) {
  auto* d = ImGui::GetBackgroundDrawList();
  d->AddRectFilled({ 0, 0 }, { W, H }, IM_COL32(10, 11, 13, 255));
  const auto line = [&](ImFont* font, float y, ImU32 color, const std::string& text) {
    // Narrow pictures break the longer sentences.
    const float most = W * 0.86f;
    const ImVec2 size = font->CalcTextSizeA(font->FontSize, 1e9f, most, text.c_str());
    d->AddText(font, font->FontSize, { (W - size.x) / 2, y }, color, text.c_str(), nullptr, most);
    return y + size.y;
  };
  float y = H * 0.3f;
  y = line(g_title, y, kText, "Compiling shaders...") + dp(10);
  y = line(g_body, y, kDim, "This only happens on the first launch, or after an update or a graphics driver change.") + dp(4);
  y = line(g_body, y, kDim, "The game continues once every shader is ready. Its input is paused until then.") + dp(22);
  const float share = w.total ? float(w.done) / float(w.total) : 0, wide = std::min(W * 0.6f, dp(420)), x = (W - wide) / 2, high = dp(12);
  d->AddRectFilled({ x, y }, { x + wide, y + high }, kRow, high / 2);
  if (share > 0) {
    d->AddRectFilled({ x, y }, { x + std::max(wide * share, high), y + high }, kAccent, high / 2);
  }
  y += high + dp(12);
  const int seconds = int(w.seconds);
  if (!w.total) {
    return;
  }
  y = line(g_body, y, kText, format("%u of %u shaders (%d%%)   %d:%02d elapsed", w.done, w.total, int(share * 100), seconds / 60, seconds % 60)) + dp(6);
  line(g_body, y, kDim, "The largest shaders finish last, so the final few can take a while.");
}
void shaderNotice(uint32_t count, float W) {
  const std::string text = format("Compiling shaders (%u in progress)", count);
  const ImVec2 size = measure(text), at = { (W - size.x) / 2, dp(64) };
  auto* d = ImGui::GetBackgroundDrawList();
  d->AddRectFilled(at - ImVec2(dp(12), dp(8)), at + size + ImVec2(dp(12), dp(8)), IM_COL32(19, 21, 26, 215), dp(10));
  d->AddText(g_body, g_body->FontSize, at, kText, text.c_str());
}

void restyle(float scale) {
  g_dp = scale; auto& io = ImGui::GetIO(); io.Fonts->Clear();
  static const ImWchar ranges[] = { 0x20, 0x7E, 0xB0, 0xB0, 0xD7, 0xD7, 0x2013, 0x2013, 0x2026, 0x2026, 0 };
  g_body = io.Fonts->AddFontFromMemoryCompressedTTF(RobotoMedium_compressed_data, RobotoMedium_compressed_size, std::max(8.0f, std::round(15 * scale)), nullptr, ranges);
  g_title = io.Fonts->AddFontFromMemoryCompressedTTF(RobotoMedium_compressed_data, RobotoMedium_compressed_size, std::max(10.0f, std::round(19 * scale)), nullptr, ranges);
  io.Fonts->Build(); io.Fonts->SetTexID(0); ++g_fontVersion;
}

} // namespace

void touch(int action, float x, float y) { std::lock_guard<std::mutex> l(g_lock); if (g_events.size() < 256) g_events.push_back({ action, x, y }); }
Region region() { std::lock_guard<std::mutex> l(g_lock); return g_region; }
void display(const Display& d) { std::lock_guard<std::mutex> l(g_lock); g_display = d; }
unsigned fontAtlas(unsigned char** pixels, int* w, int* h) { ImGui::GetIO().Fonts->GetTexDataAsRGBA32(pixels, w, h); return g_fontVersion; }

ImDrawData* frame(Host& host, int width, int height, float seconds) {
  if (!ImGui::GetCurrentContext()) {
    ImGui::CreateContext(); auto& io = ImGui::GetIO(); io.IniFilename = nullptr; io.LogFilename = nullptr; io.MouseDrawCursor = false; io.ConfigFlags |= ImGuiConfigFlags_NoMouseCursorChange;
    auto& s = ImGui::GetStyle(); s.WindowPadding = s.ItemSpacing = s.FramePadding = { 0, 0 }; s.WindowBorderSize = s.ChildBorderSize = 0;
  }
  g_host = &host; auto& io = ImGui::GetIO(); std::vector<Event> events; Display display;
  { std::lock_guard<std::mutex> l(g_lock); events.swap(g_events); display = g_display; }
  const float W = float(width), H = float(height); float scale = display.dp > 0 ? display.dp * H : std::min(W, H) / 360;
  if (std::fabs(scale - g_dp) > 0.01f * g_dp || !g_body) restyle(std::clamp(scale, 0.5f, 8.0f));
  if (!g_loaded) {
    g_loaded = true; std::string v;
    if (host.get("mobile.menuButton", v)) {
      g_right = v.compare(0, 4, "left") != 0; g_panel = g_right ? 1 : 0;
      if (size_t c = v.find(','); c != std::string::npos) { char* end = nullptr; g_tabY = std::clamp(std::strtof(v.c_str() + c + 1, &end), 0.0f, 1.0f); if (end && *end == ',') g_panel = std::clamp(std::strtof(end + 1, nullptr), 0.0f, 1.0f); }
    }
    g_panelAt = g_panel;
  }
  auto remember = [&] { host.set("mobile.menuButton", format(g_panel > 0 && g_panel < 1 ? "%s, %.2f, %.2f" : "%s, %.2f", g_right ? "right" : "left", double(g_tabY), double(g_panel))); };

  // The Remix API can open and close the menu too.
  if (int ui = host.uiState(); ui != g_lastUi) { g_open = ui != 0; if (ui == 2) g_page = 3; g_lastUi = ui; }
  const bool shown = flag("mobile.menu");

  const float tabW = dp(24), tabH = dp(64), panelW = std::min(dp(340), W * 0.92f), insetL = display.left * W, insetR = display.right * W, insetT = display.top * H, insetB = display.bottom * H;
  // At an edge the panel also covers what the phone keeps free there, such as a camera hole.
  g_panelAt = g_touch.moving || !g_open ? g_panel : std::fabs(g_panel - g_panelAt) < 0.004f ? g_panel : g_panelAt + (g_panel - g_panelAt) * std::min(1.0f, seconds * 16);
  const float room = std::max(1.0f, W - insetL - insetR - panelW);
  auto panelWidth = [&] { return std::min(W, panelW + (g_panelAt >= 1 ? insetR : g_panelAt <= 0 ? insetL : 0)); };
  auto panelX = [&] { return g_panelAt >= 1 ? W - panelWidth() : g_panelAt <= 0 ? 0.0f : insetL + g_panelAt * room; };
  auto tabTop = [&] { return insetT + g_tabY * std::max(0.0f, H - insetT - insetB - tabH); };
  auto hit = [&] { const float w = dp(44) + (g_right ? insetR : insetL), y = tabTop(); return g_right ? ImVec4(W - w, y - dp(4), W, y + tabH + dp(4)) : ImVec4(0, y - dp(4), w, y + tabH + dp(4)); };
  auto picks = [&] { return g_open && !g_prompt && g_tapPicks && g_page == 3 && host.problem().empty(); };
  if (uint64_t found = 0; host.picked(found)) { g_picking = found ? 0 : 2; g_picked = found; g_toTop = true; }
  auto close = [&] { g_open = false; g_held = nullptr; };
  g_touch.scroll = 0; g_touch.time += seconds;
  g_camera = host.problem().empty() ? host.camera() : rpm::CameraStatus();
  if (!g_camera.active) {
    g_fly.fingers.clear();
    g_fly.hidden = g_fly.plays = false;
  }
  const rpm::ShaderWait compiling = host.shaders();
  // The larger part of the picture beside the panel moves the camera.
  auto freeRange = [&] { return !g_open ? ImVec2(0, W) : panelX() > W - panelX() - panelWidth() ? ImVec2(0, panelX()) : ImVec2(panelX() + panelWidth(), W); };
  const std::vector<FlyButton> flying = flySteers() && !g_open && !g_fly.hidden ? flyButtons(W, H, insetL, insetR, insetT, insetB) : std::vector<FlyButton>();
  for (Event e : events) {
    const ImVec2 p = { e.x * W, e.y * H }; const float slop = dp(9);
    const int finger = e.action >> 8;
    if (flySteers() && !compiling.screen && !g_prompt && !picks()) {
      const ImVec4 tab = hit();
      const bool onTab = !g_open && shown && !g_fly.hidden && p.x >= tab.x && p.x <= tab.z && p.y >= tab.y && p.y <= tab.w;
      const ImVec2 range = freeRange();
      if (((e.action & 255) != kDown || !onTab) && flyTouch(e, p, range.x, range.y, flying)) {
        continue;
      }
    }
    // The menu follows one finger. Others wait until it is gone.
    if ((e.action & 255) == kDown && g_touch.finger < 0) {
      g_touch.finger = finger;
    } else if ((e.action & 255) != kCancel && finger != g_touch.finger) {
      continue;
    }
    if ((e.action & 255) == kUp || (e.action & 255) == kCancel) {
      g_touch.finger = -1;
    }
    e.action &= 255;
    if (e.action == kDown) {
      g_touch.scene = g_touch.tab = g_touch.panel = g_touch.tabMoved = g_touch.header = g_touch.moving = false; g_touch.axis = 0; g_touch.start = g_touch.pos = p; g_touch.velocity = 0; g_touch.time = 0; const ImVec4 r = hit();
      if (g_open || g_prompt) { g_touch.panel = g_prompt || (p.x >= panelX() && p.x <= panelX() + panelWidth()); g_touch.header = g_touch.panel && !g_prompt && p.y < insetT + dp(56); g_touch.from = g_panelAt; g_touch.scene = !g_touch.panel && picks(); if (g_touch.panel) { io.AddMouseSourceEvent(ImGuiMouseSource_TouchScreen); io.AddMousePosEvent(p.x, p.y); io.AddMouseButtonEvent(0, true); } }
      else if (shown && p.x >= r.x && p.x <= r.z && p.y >= r.y && p.y <= r.w) g_touch.tab = true;
      continue;
    }
    if (g_touch.scene) {
      if (e.action == kUp && std::fabs(p.x - g_touch.start.x) + std::fabs(p.y - g_touch.start.y) < slop * 2) { host.pick(e.x, e.y); g_picking = 1; g_tapped = p; g_tappedTime = 0.5f; }
      if (e.action != kMove) g_touch.scene = false;
      continue;
    }
    const ImVec2 total = p - g_touch.start; const float dy = p.y - g_touch.pos.y;
    if (g_touch.tab) {
      if (std::fabs(total.x) + std::fabs(total.y) > slop) g_touch.tabMoved = true;
      if (g_touch.tabMoved && e.action != kCancel) { g_right = p.x > W / 2; g_panel = g_right ? 1 : 0; g_tabY = std::clamp((p.y - insetT - tabH / 2) / std::max(1.0f, H - insetT - insetB - tabH), 0.0f, 1.0f); }
      if (e.action == kUp && !g_touch.tabMoved) g_open = true;
      if (e.action != kMove && g_touch.tabMoved) remember();
    } else if (g_touch.panel) {
      if (!g_touch.axis && std::max(std::fabs(total.x), std::fabs(total.y)) > slop) g_touch.axis = std::fabs(total.x) > std::fabs(total.y) ? 1 : 2;
      if (g_touch.header && g_touch.axis == 1) { // the panel follows a finger on its top bar, and holds on to an edge that it comes close to
        g_touch.moving = true; g_panel = std::clamp(g_touch.from + total.x / room, 0.0f, 1.0f); const float close_ = std::min(0.45f, dp(28) / room);
        if (e.action != kMove) { if (g_panel < close_) g_panel = 0; if (g_panel > 1 - close_) g_panel = 1; g_right = g_panel >= 0.5f; g_touch.moving = false; remember(); }
        g_panelAt = g_panel;
      }
      if (g_touch.axis == 2 && e.action == kMove && !g_touch.header) { g_touch.scroll -= dy; const float dt = std::max(g_touch.time, 0.004f); g_touch.velocity = g_touch.velocity * 0.5f - dy / dt * 0.5f; g_touch.time = 0; }
      if (e.action == kCancel) { g_touch.axis = 2; g_touch.velocity = 0; } else if (e.action == kUp && g_touch.time > 0.08f) g_touch.velocity = 0;
      io.AddMousePosEvent(p.x, p.y); if (e.action != kMove) { io.AddMouseButtonEvent(0, false); }
    }
    g_touch.pos = p; if (e.action != kMove) g_touch.tab = g_touch.panel = false;
  }
  if (!g_touch.panel && g_touch.axis == 2 && std::fabs(g_touch.velocity) > dp(20)) { g_touch.scroll += g_touch.velocity * seconds; g_touch.velocity *= std::exp(-4 * seconds); }

  g_slide = std::clamp(g_slide + (g_open ? 1 : -1) * seconds / 0.18f, 0.0f, 1.0f); const float ease = 1 - (1 - g_slide) * (1 - g_slide);
  io.DisplaySize = { W, H }; io.DeltaTime = std::clamp(seconds, 0.0001f, 0.25f); ImGui::NewFrame(); ImGui::PushFont(g_body);

  g_dimmed = g_prompt; // nothing below the prompt can be tapped
  if (g_slide > 0) {
    const float fullW = panelWidth(), x = g_right ? W + (panelX() - W) * ease : (panelX() + fullW) * ease - fullW, pad = dp(16), left = x + (g_panelAt <= 0 ? insetL : 0), inner = panelW - pad * 2;
    ImGui::SetNextWindowPos({ x, 0 }); ImGui::SetNextWindowSize({ fullW, H }); ImGui::PushStyleColor(ImGuiCol_WindowBg, kPanel); ImGui::PushStyleColor(ImGuiCol_Text, kText); ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0);
    ImGui::Begin("Remix", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoBringToFrontOnFocus);
    auto place = [&](float px, float py) { ImGui::SetCursorScreenPos({ left + px, py }); }; float y = insetT + dp(6);
    const std::string problem = host.problem(); const bool running = problem.empty();
    label({ left + pad, y + (dp(48) - g_title->FontSize) / 2 }, kText, running ? (host.preparing() ? "Preparing\xE2\x80\xA6" : "Ray tracing") : "Remix Plus", g_title);
    if (running) { place(panelW - dp(52) - dp(56) - dp(12), y); if (toggle("##on", flag("rtx.enableRaytracing"), dp(56))) set("rtx.enableRaytracing", !flag("rtx.enableRaytracing")); }
    // Moves the panel to the other side. The bar above says that it can also be dragged.
    place(panelW - dp(52) - dp(56) - dp(12) - dp(46), y); { Item i = item("side", dp(44), dp(48)); auto* d = ImGui::GetWindowDrawList(); const ImVec2 c = { (i.a.x + i.b.x) / 2, (i.a.y + i.b.y) / 2 }; if (i.held) d->AddCircleFilled(c, dp(20), kPressed);
      for (float s : { -1.0f, 1.0f }) { const float ay = c.y + s * dp(4), tip = c.x + s * dp(8), k = dp(3.5f); d->AddLine({ c.x - s * dp(8), ay }, { tip, ay }, kText, dp(1.8f)); d->AddLine({ tip - s * k, ay - k }, { tip, ay }, kText, dp(1.8f)); d->AddLine({ tip - s * k, ay + k }, { tip, ay }, kText, dp(1.8f)); }
      if (i.tapped) { g_right = g_panel < 0.5f; g_panel = g_right ? 1 : 0; remember(); } }
    ImGui::GetWindowDrawList()->AddRectFilled({ left + panelW / 2 - dp(18), insetT + dp(3) }, { left + panelW / 2 + dp(18), insetT + dp(7) }, g_touch.moving ? kAccent : kLine, dp(2));
    if (g_panelAt > 0 && g_panelAt < 1) for (float ex : { x, x + fullW }) ImGui::GetWindowDrawList()->AddLine({ ex, 0 }, { ex, H }, kLine, std::max(1.0f, dp(1)));
    place(panelW - dp(52), y); { Item i = item("close", dp(48), dp(48)); auto* d = ImGui::GetWindowDrawList(); const ImVec2 c = { (i.a.x + i.b.x) / 2, (i.a.y + i.b.y) / 2 }; const float r = dp(7); if (i.held) d->AddCircleFilled(c, dp(20), kPressed); d->AddLine(c - ImVec2(r, r), c + ImVec2(r, r), kText, dp(2)); d->AddLine({ c.x - r, c.y + r }, { c.x + r, c.y - r }, kText, dp(2)); if (i.tapped) close(); }
    y += dp(52); static const char* const pages[7] = { "Quality", "Light", "Sky", "Camera", "Textures", "Mods", "Stats" };
    if (running) {
      ImGui::SetCursorScreenPos({ left + pad, y }); ImGui::BeginChild("top", { inner, dp(82) }, 0, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoBackground);
      g_segmentHeight = 40; int k = segments("pages", pages, 4, g_page == 6 ? 3 : g_page < 3 ? g_page : -1); if (k == 3) k = 6; ImGui::SetCursorPosY(dp(42)); if (const int below = segments("pages2", pages + 4, 3, g_page - 3); below >= 0) k = below + 3; g_segmentHeight = 46;
      if (k >= 0) { g_page = k; g_touch.velocity = 0; }
      ImGui::EndChild(); y += dp(88);
    } else g_page = 5;
    const bool dirty = host.dirty(), foot = running && (dirty || !g_message.empty()); const float footer = foot ? dp(68) : 0; // Undo and Save show up once there is something to save
    const float bodyH = std::max(dp(60), H - insetB - y - footer);
    ImGui::SetCursorScreenPos({ left + pad, y }); ImGui::PushID(g_page); ImGui::BeginChild("body", { inner, bodyH }, 0, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoBackground); ImGui::PopID();
    if (g_touch.scroll != 0 && !g_prompt) ImGui::SetScrollY(std::clamp(ImGui::GetScrollY() + g_touch.scroll, 0.0f, ImGui::GetScrollMaxY()));
    if (g_toTop) { ImGui::SetScrollY(0); g_toTop = false; g_touch.velocity = 0; }
    if (!running) note(problem);
    g_dimFrom.clear();
    if (host.heldBack()) note("The GPU got stuck in the last two runs, so ray tracing starts switched off in this game. The switch at the top turns it on, with a small picture at first. Please copy the report in the Remix Plus app and send it.");
    gap(4); if (running) switch (g_page) { case 0: qualityPage(); break; case 1: lightPage(); break; case 2: skyPage(); break; case 3: texturePage(); break; case 4: modsPage(); break; case 6: cameraPage(); break; default: statsPage(); break; } gap(10);
    const float maxScroll = ImGui::GetScrollMaxY(), at = ImGui::GetScrollY(); ImGui::EndChild();
    if (maxScroll > 1) { auto* d = ImGui::GetWindowDrawList(); const float h = std::max(dp(24), bodyH * bodyH / (bodyH + maxScroll)), t = y + (bodyH - h) * at / maxScroll, bx = left + panelW - dp(6); d->AddRectFilled({ bx, t }, { bx + dp(3), t + h }, kLine, dp(2)); }
    if (foot) {
      const float fy = H - insetB - footer; ImGui::GetWindowDrawList()->AddLine({ left, fy }, { left + panelW, fy }, kLine); place(pad, fy + dp(10));
      if (button("Undo", std::floor(inner * 0.35f), false, dirty)) { host.undo(); g_message.clear(); }
      ImGui::SameLine(0, dp(10));
      if (button(!g_message.empty() ? g_message.c_str() : "Save", ImGui::GetWindowPos().x + (left - x) + panelW - pad - ImGui::GetCursorScreenPos().x, true, dirty)) { host.save(g_message); g_messageTime = 3; }
    }
    ImGui::End(); ImGui::PopStyleVar(); ImGui::PopStyleColor(2);
  }
  if (flySteers()) {
    flySteer(std::min(seconds, 0.1f));
  }
  if (compiling.screen) {
    shaderScreen(compiling, W, H);
  } else {
    flyDraw(W, H, insetL, flying, seconds);
    if (compiling.inProgress) {
      shaderNotice(compiling.inProgress, W);
    }
  }
  if (g_tappedTime > 0) {                                             // a ring that grows where the finger was
    g_tappedTime -= seconds; const float t = 1 - std::max(g_tappedTime, 0.0f) / 0.5f;
    ImGui::GetBackgroundDrawList()->AddCircle(g_tapped, dp(8 + 20 * t), (kAccent & 0x00ffffffu) | ImU32(255 * (1 - t)) << 24, 0, dp(3));
  }
  if (g_prompt) { g_dimmed = 0; prompt(W, H); }
  if (g_messageTime > 0 && (g_messageTime -= seconds) <= 0) g_message.clear();

  if (shown && g_slide < 1 && !g_fly.hidden) { // the tab, sliding out of the way as the panel comes in
    auto* d = ImGui::GetForegroundDrawList(); const float out = tabW * ease * 1.2f, y = tabTop(), x = g_right ? W - insetR - tabW + out : insetL - out; const bool active = g_touch.tab;
    const ImVec2 a = { x, y }, b = { x + tabW, y + tabH }, c = { x + tabW / 2, y + tabH / 2 }; const float s = g_right ? -1.0f : 1.0f, k = dp(5); const ImU32 fill = active ? kAccent : IM_COL32(19, 21, 26, 190), mark = active ? kOnAccent : kAccent;
    d->AddRectFilled(a, b, fill, dp(10), g_right ? ImDrawFlags_RoundCornersLeft : ImDrawFlags_RoundCornersRight); if (!active) d->AddRect(a, b, IM_COL32(255, 255, 255, 70), dp(10), g_right ? ImDrawFlags_RoundCornersLeft : ImDrawFlags_RoundCornersRight, std::max(1.0f, dp(1)));
    const ImVec2 points[3] = { { c.x - s * k * 0.6f, c.y - k * 1.6f }, { c.x + s * k * 0.6f, c.y }, { c.x - s * k * 0.6f, c.y + k * 1.6f } }; d->AddPolyline(points, 3, mark, 0, dp(2.5f));
  }
  ImGui::PopFont(); ImGui::Render();
  if (g_open != (g_lastUi != 0)) { g_lastUi = g_open ? 1 : 0; host.setUiState(g_lastUi); }

  Region r{}; const ImVec4 t = hit();
  if (g_prompt || picks() || flySteers() || compiling.screen) r = { true, 0, 0, 1, 1 }; else if (g_open) r = { true, panelX() / W, 0, std::min(1.0f, (panelX() + panelWidth()) / W), 1 }; else if (shown) r = { true, t.x / W, std::max(0.0f, t.y / H), t.z / W, std::min(1.0f, t.w / H) };
  { std::lock_guard<std::mutex> l(g_lock); g_region = r; }
  return ImGui::GetDrawData();
}

} // namespace rpm_menu
