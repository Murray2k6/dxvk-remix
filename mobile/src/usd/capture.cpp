#include "capture.h"
#include <algorithm>
#include <cerrno>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <sys/stat.h>

namespace rpm::usd {
namespace {

struct File {
  FILE* f; bool ok = true;
  explicit File(const std::string& path) : f(std::fopen(path.c_str(), "w")) { ok = f != nullptr; }
  ~File() { if (f) { std::fclose(f); } }
  void operator()(const char* format, ...) __attribute__((format(printf, 2, 3))) { if (!f) { return; } va_list a; va_start(a, format); ok &= std::vfprintf(f, format, a) >= 0; va_end(a); }
  bool close() { if (f && std::fclose(f)) { ok = false; } f = nullptr; return ok; }
};

bool folder(const std::string& path) {
  for (size_t at = 1; at <= path.size(); ++at) { if (at == path.size() || path[at] == '/') { const std::string part = path.substr(0, at); struct stat st; if (stat(part.c_str(), &st) && mkdir(part.c_str(), 0777) && errno != EEXIST) { return false; } } }
  return true;
}
std::string hex(uint64_t v) { char b[20]; std::snprintf(b, sizeof(b), "%016llX", static_cast<unsigned long long>(v)); return b; }
std::string quoted(const std::string& s) { std::string out = "\""; for (char c : s) { if (c == '"' || c == '\\') { out += '\\'; } out += c == '\n' || c == '\r' ? ' ' : c; } return out + "\""; }

void header(File& f, const Capture& c, const std::string& defaultPrim, const std::string& more = "") {
  f("#usda 1.0\n(\n%s    defaultPrim = \"%s\"\n    metersPerUnit = %.9g\n    timeCodesPerSecond = 24\n    upAxis = \"%s\"\n)\n\n", more.c_str(), defaultPrim.c_str(), c.metersPerUnit, c.zUp ? "Z" : "Y");
}

template <typename F> void list(File& f, size_t count, F&& one, const char* interpolation = nullptr) {
  f("["); for (size_t i = 0; i < count; ++i) { if (i) { f(", "); } one(i); }
  if (interpolation) { f("] (\n            interpolation = \"%s\"\n        )\n", interpolation); } else { f("]\n"); }
}

bool writeLook(const std::string& dir, uint64_t hash, const Capture::Look& m, const Capture& c) {
  File f(dir + "/materials/mat_" + hex(hash) + ".usda"); header(f, c, "Looks"); const std::string name = "mat_" + hex(hash);
  f("def Scope \"Looks\"\n{\n    def Material \"%s\"\n    {\n        token outputs:mdl:surface.connect = </Looks/%s/Shader.outputs:out>\n\n        def Shader \"Shader\" (\n            kind = \"Material\"\n        )\n        {\n", name.c_str(), name.c_str());
  f("            uniform token info:implementationSource = \"sourceAsset\"\n            uniform asset info:mdl:sourceAsset = @AperturePBR_Opacity.mdl@\n            uniform token info:mdl:sourceAsset:subIdentifier = \"AperturePBR_Opacity\"\n");
  f("            uniform bool enable_opacity = %d\n            uniform uint filter_mode = %d\n            uniform uint wrap_mode_u = %d\n            uniform uint wrap_mode_v = %d\n", m.holes, m.smooth, m.repeatU, m.repeatV);
  if (m.texture) { f("            asset inputs:diffuse_texture = @../textures/%s.dds@ (\n                colorSpace = \"auto\"\n            )\n", hex(m.texture).c_str()); }
  else { f("            color3f inputs:diffuse_color_constant = (%.6g, %.6g, %.6g)\n            float inputs:opacity_constant = %.6g\n", double(m.color[0]), double(m.color[1]), double(m.color[2]), double(m.color[3])); }
  f("            token outputs:out\n        }\n    }\n}\n"); return f.close();
}

bool writeMesh(const std::string& dir, uint64_t hash, const Capture::Shape& s, const Capture& c) {
  File f(dir + "/meshes/mesh_" + hex(hash) + ".usda"); const std::string name = "mesh_" + hex(hash), look = "mat_" + hex(s.look); header(f, c, name);
  f("def Xform \"%s\" (\n    prepend apiSchemas = [\"MaterialBindingAPI\"]\n)\n{\n    rel material:binding = </Looks/%s>\n    token visibility = \"inherited\"\n", name.c_str(), look.c_str());
  for (size_t p = 0; p < s.parts.size(); ++p) {
    const Mesh& m = s.parts[p]; const auto& v = m.vertices; auto d = [](float x) { return double(std::isfinite(x) ? x : 0.0f); };
    f("\n    def Mesh \"mesh%s\"\n    {\n", p ? ("_" + std::to_string(p)).c_str() : "");
    for (const char* category : s.categories) { f("        custom uniform bool %s = 1\n", category); }
    f("        uniform bool doubleSided = %d\n        uniform token orientation = \"rightHanded\"\n        uniform token subdivisionScheme = \"none\"\n        token visibility = \"inherited\"\n", s.doubleSided);
    f("        int[] faceVertexCounts = "); list(f, m.indices.size() / 3, [&](size_t) { f("3"); });
    f("        int[] faceVertexIndices = "); list(f, m.indices.size(), [&](size_t i) { f("%u", m.indices[i]); });
    f("        point3f[] points = "); list(f, v.size(), [&](size_t i) { f("(%.7g, %.7g, %.7g)", d(v[i].position[0]), d(v[i].position[1]), d(v[i].position[2])); });
    if (std::any_of(v.begin(), v.end(), [](const Vertex& x) { return x.normal[0] != 0 || x.normal[1] != 0 || x.normal[2] != 0; })) { f("        normal3f[] normals = "); list(f, v.size(), [&](size_t i) { f("(%.4g, %.4g, %.4g)", d(v[i].normal[0]), d(v[i].normal[1]), d(v[i].normal[2])); }, "vertex"); }
    f("        texCoord2f[] primvars:st = "); list(f, v.size(), [&](size_t i) { f("(%.7g, %.7g)", d(v[i].uv[0]), d(1 - v[i].uv[1])); }, "vertex");
    if (std::any_of(v.begin(), v.end(), [](const Vertex& x) { return x.color != 0xffffffffu; })) {
      auto part = [&](size_t i, int shift) { return double(v[i].color >> shift & 255) / 255; };
      f("        color3f[] primvars:displayColor = "); list(f, v.size(), [&](size_t i) { f("(%.3g, %.3g, %.3g)", part(i, 16), part(i, 8), part(i, 0)); }, "vertex");
      f("        float[] primvars:displayOpacity = "); list(f, v.size(), [&](size_t i) { f("%.3g", part(i, 24)); }, "vertex");
    }
    f("        matrix4d xformOp:transform = ( (1, 0, 0, 0), (0, 1, 0, 0), (0, 0, 1, 0), (0, 0, 0, 1) )\n        uniform token[] xformOpOrder = [\"xformOp:transform\"]\n    }\n");
  }
  f("}\n\nover \"Looks\"\n{\n    over \"%s\" (\n        prepend references = @../materials/%s.usda@</Looks/%s>\n    )\n    {\n    }\n}\n", look.c_str(), look.c_str(), look.c_str()); return f.close();
}

const char* lightType(const Capture::Lamp& l) {
  return l.distant ? "DistantLight" : l.light.shape == Light::Rect ? "RectLight" : l.light.shape == Light::Disk ? "DiskLight" : "SphereLight";
}

bool writeLight(const std::string& dir, const Capture::Lamp& l, const Capture& c) {
  const std::string name = "light_" + hex(l.name);
  const Light& x = l.light;
  File f(dir + "/lights/" + name + ".usda");
  header(f, c, name);
  const float peak = std::max({ x.radiance[0], x.radiance[1], x.radiance[2], 1e-6f });
  const bool cone = !l.distant && x.coneCosine > -1;
  f("def %s \"%s\"%s\n{\n", lightType(l), name.c_str(), l.distant ? "" : " (\n    prepend apiSchemas = [\"ShapingAPI\"]\n)");
  f("    color3f inputs:color = (%.6g, %.6g, %.6g)\n    float inputs:intensity = %.6g\n", double(x.radiance[0] / peak), double(x.radiance[1] / peak), double(x.radiance[2] / peak), double(peak));
  if (l.distant) {
    f("    float inputs:angle = %.6g\n", double(l.angle));
  } else {
    if (x.shape == Light::Rect) {
      f("    float inputs:width = %.6g\n    float inputs:height = %.6g\n", double(x.size[0]), double(x.size[1]));
    } else {
      f("    float inputs:radius = %.6g\n", double(x.size[0]));
    }
    // Remix has 180 degrees for a light without a cone, and USD has 90.
    f("    float inputs:shaping:cone:angle = %.6g\n    float inputs:shaping:cone:softness = %.6g\n", cone ? std::acos(double(std::clamp(x.coneCosine, -1.0f, 1.0f))) * 57.295779513 : 180.0, double(cone ? x.coneSoftness : 0));
  }
  // A light shines along -Z.
  float z[3] = { -x.direction[0], -x.direction[1], -x.direction[2] }, a[3] = { x.xAxis[0], x.xAxis[1], x.xAxis[2] };
  if (!(z[0] * z[0] + z[1] * z[1] + z[2] * z[2] > 0.01f)) {
    z[0] = z[1] = 0;
    z[2] = 1;
  }
  if (l.distant || x.shape == Light::Sphere) {
    const bool first = std::fabs(z[0]) < 0.9f;
    const float e[3] = { first ? 1.0f : 0, first ? 0 : 1.0f, 0 };
    a[0] = e[1] * z[2] - e[2] * z[1];
    a[1] = e[2] * z[0] - e[0] * z[2];
    a[2] = e[0] * z[1] - e[1] * z[0];
    const float size = std::sqrt(a[0] * a[0] + a[1] * a[1] + a[2] * a[2]);
    for (float& v : a) { v /= std::max(size, 1e-20f); }
  }
  const float b[3] = { z[1] * a[2] - z[2] * a[1], z[2] * a[0] - z[0] * a[2], z[0] * a[1] - z[1] * a[0] };
  auto d = [](float v) { return double(v); };
  f("    matrix4d xformOp:transform = ( (%.7g, %.7g, %.7g, 0), (%.7g, %.7g, %.7g, 0), (%.7g, %.7g, %.7g, 0), (%.9g, %.9g, %.9g, 1) )\n    uniform token[] xformOpOrder = [\"xformOp:transform\"]\n}\n",
    d(a[0]), d(a[1]), d(a[2]), d(b[0]), d(b[1]), d(b[2]), d(z[0]), d(z[1]), d(z[2]), l.distant ? 0.0 : d(x.position[0]), l.distant ? 0.0 : d(x.position[1]), l.distant ? 0.0 : d(x.position[2]));
  return f.close();
}

} // namespace

static std::string because(const std::string& what) { return what + (errno ? std::string(" (") + std::strerror(errno) + ")" : ""); }

bool prepareCapture(const std::string& base, std::string& error) {
  for (const char* sub : { "", "/meshes", "/materials", "/textures", "/lights", "/thumbs" }) {
    errno = 0;
    if (!folder(base + sub)) {
      error = because("The folder cannot be made: " + base + sub);
      return false;
    }
  }
  return true;
}

bool writeCaptureTexture(const std::string& base, uint64_t name, const Image& picture, std::string& error) {
  errno = 0;
  if (writeDds(base + "/textures/" + hex(name) + ".dds", picture)) {
    return true;
  }
  error = because("A texture cannot be written");
  return false;
}

bool writeCaptureMesh(const std::string& base, uint64_t name, const Capture::Shape& shape, const Capture& scene, std::string& error) {
  errno = 0;
  if (writeMesh(base, name, shape, scene)) {
    return true;
  }
  error = because("A mesh cannot be written");
  return false;
}

std::string writeCapture(const std::string& base, const Capture& c, std::string& error) {
  auto fail = [&](const std::string& what) { error = because(what); return std::string(); };
  if (!prepareCapture(base, error)) { return {}; }
  for (auto& [h, i] : c.textures) { if (!writeCaptureTexture(base, h, i, error)) { return {}; } }
  for (auto& [h, m] : c.meshes) { if (!m.parts.empty() && !writeCaptureMesh(base, h, m, c, error)) { return {}; } }
  errno = 0;
  for (auto& [h, m] : c.looks) { if (!writeLook(base, h, m, c)) { return fail("A material cannot be written"); } }

  char stamp[40]; const std::time_t now = std::time(nullptr); std::tm local{}; localtime_r(&now, &local); std::strftime(stamp, sizeof(stamp), "%Y-%m-%d_%H-%M-%S", &local);
  const std::string file = std::string("capture_") + stamp, path = base + "/" + file + ".usda";
  // The Toolkit shows this picture in its list.
  if (!c.thumbnail.rgba.empty()) { writeDds(base + "/thumbs/" + file + ".usda.dds", c.thumbnail); }
  File f(path);
  header(f, c, "RootNode", "    customLayerData = {\n        dictionary cameraSettings = {\n            string boundCamera = \"/RootNode/cameras/Camera\"\n        }\n        string lightspeed_exe_name = " + quoted(c.game) + "\n        string lightspeed_game_name = " + quoted(c.game) + "\n        string lightspeed_geometry_hash_rules = \"positions,indices\"\n        string lightspeed_layer_type = \"capture\"\n    }\n");
  // The Toolkit takes the scale and the axes of its own renderer from here.
  if (!c.settings.empty()) {
    f("def RenderSettings \"remix_settings\"\n{\n    custom string[] remix:remix_config = ["); size_t n = 0;
    for (const std::string& line : c.settings) { f("%s%s", n++ ? ", " : "", quoted(line).c_str()); }
    f("]\n}\n\n");
  }
  f("def \"RootNode\"\n{\n    def Xform \"lights\"\n    {\n"); std::map<uint64_t, bool> lit;
  for (const Capture::Lamp& l : c.lights) {
    if (!lit.emplace(l.name, true).second) { continue; }
    errno = 0;
    if (!writeLight(base, l, c)) { return fail("A light cannot be written"); }
    const std::string name = "light_" + hex(l.name);
    f("        def %s \"%s\" (\n            prepend references = @./lights/%s.usda@</%s>\n        )\n        {\n        }\n", lightType(l), name.c_str(), name.c_str(), name.c_str());
  }
  f("    }\n\n    def \"meshes\"\n    {\n");
  for (auto& [h, m] : c.meshes) { f("        def Xform \"mesh_%s\" (\n            prepend apiSchemas = [\"MaterialBindingAPI\"]\n            prepend references = @./meshes/mesh_%s.usda@</mesh_%s>\n        )\n        {\n            rel material:binding = </RootNode/Looks/mat_%s>\n            token visibility = \"invisible\"\n        }\n", hex(h).c_str(), hex(h).c_str(), hex(h).c_str(), hex(m.look).c_str()); }
  f("    }\n\n    def \"Looks\"\n    {\n");
  for (auto& [h, m] : c.looks) { (void)m; f("        def Material \"mat_%s\" (\n            prepend references = @./materials/mat_%s.usda@</Looks/mat_%s>\n        )\n        {\n        }\n", hex(h).c_str(), hex(h).c_str(), hex(h).c_str()); }
  f("    }\n\n    def Xform \"instances\"\n    {\n"); std::map<uint64_t, int> nth;
  for (auto& i : c.items) {
    const auto& t = i.transform; auto d = [&](int r, int k) { return double(t[r][k]); };
    f("        def Xform \"%s_%s_%d\" (\n            prepend apiSchemas = [\"MaterialBindingAPI\"]\n            prepend references = </RootNode/meshes/mesh_%s>\n        )\n        {\n            rel material:binding = </RootNode/Looks/mat_%s>\n            token visibility = \"%s\"\n", i.sky ? "sky" : "inst", hex(i.mesh).c_str(), nth[i.mesh]++, hex(i.mesh).c_str(), hex(i.look).c_str(), i.sky ? "invisible" : "inherited");
    f("            matrix4d xformOp:transform = ( (%.9g, %.9g, %.9g, 0), (%.9g, %.9g, %.9g, 0), (%.9g, %.9g, %.9g, 0), (%.9g, %.9g, %.9g, 1) )\n            uniform token[] xformOpOrder = [\"xformOp:transform\"]\n        }\n", d(0, 0), d(1, 0), d(2, 0), d(0, 1), d(1, 1), d(2, 1), d(0, 2), d(1, 2), d(2, 2), d(0, 3), d(1, 3), d(2, 3));
  }
  const float* w = c.cameraToWorld; auto d = [&](int k) { return double(w[k]); }; const double height = 15.2908, width = height * double(c.aspect); // tenths of a unit, a 35 mm film's
  f("    }\n\n    def Xform \"cameras\"\n    {\n        def Camera \"Camera\"\n        {\n            float2 clippingRange = (%.6g, %.6g)\n            float focalLength = %.6g\n            float horizontalAperture = %.6g\n            float verticalAperture = %.6g\n", 0.01 / c.metersPerUnit, 10000 / c.metersPerUnit, height / (2 * std::tan(double(c.fieldOfView) / 2)), width, height);
  f("            matrix4d xformOp:transform = ( (%.9g, %.9g, %.9g, 0), (%.9g, %.9g, %.9g, 0), (%.9g, %.9g, %.9g, 0), (%.9g, %.9g, %.9g, 1) )\n            uniform token[] xformOpOrder = [\"xformOp:transform\"]\n        }\n    }\n}\n", d(0), d(1), d(2), d(4), d(5), d(6), d(8), d(9), d(10), d(12), d(13), d(14));
  errno = 0; if (!f.close()) { return fail("The scene cannot be written"); }
  return path;
}

} // namespace rpm::usd
