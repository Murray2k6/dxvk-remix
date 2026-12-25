#include "mods.h"
#include "usd_layer.h"
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <dirent.h>
#include <sys/stat.h>

namespace rpm::usd {
namespace {

// Row vectors, as USD has them: p' = p * M.
struct Matrix { double m[16] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 }; };
Matrix operator*(const Matrix& a, const Matrix& b) { Matrix r; for (int i = 0; i < 4; ++i) { for (int j = 0; j < 4; ++j) { r.m[i * 4 + j] = 0; for (int k = 0; k < 4; ++k) { r.m[i * 4 + j] += a.m[i * 4 + k] * b.m[k * 4 + j]; } } } return r; }
void point(const Matrix& m, const double* p, float* out) { for (int k = 0; k < 3; ++k) { out[k] = float(p[0] * m.m[k] + p[1] * m.m[4 + k] + p[2] * m.m[8 + k] + m.m[12 + k]); } }
double determinant(const Matrix& m) { const double* a = m.m; return a[0] * (a[5] * a[10] - a[6] * a[9]) - a[1] * (a[4] * a[10] - a[6] * a[8]) + a[2] * (a[4] * a[9] - a[5] * a[8]); }
// Normals go through the inverse transpose, which the cofactors are, but for their length.
void normal(const Matrix& t, const double* n, float* out) {
  const double* a = t.m; const double c[9] = { a[5] * a[10] - a[6] * a[9], a[6] * a[8] - a[4] * a[10], a[4] * a[9] - a[5] * a[8], a[2] * a[9] - a[1] * a[10], a[0] * a[10] - a[2] * a[8], a[1] * a[8] - a[0] * a[9], a[1] * a[6] - a[2] * a[5], a[2] * a[4] - a[0] * a[6], a[0] * a[5] - a[1] * a[4] };
  const double s = determinant(t) < 0 ? -1 : 1; double v[3], len = 0; for (int k = 0; k < 3; ++k) { v[k] = s * (n[0] * c[k] + n[1] * c[3 + k] + n[2] * c[6 + k]); len += v[k] * v[k]; } len = std::sqrt(std::max(len, 1e-30)); for (int k = 0; k < 3; ++k) { out[k] = float(v[k] / len); }
}
bool normalize(float* v) { const float l = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]); if (!(l > 1e-20f)) { return false; } for (int k = 0; k < 3; ++k) { v[k] /= l; } return true; }

Matrix turn(int axis, double degrees) { Matrix r; const double c = std::cos(degrees * 0.017453292519943295), s = std::sin(degrees * 0.017453292519943295); const int a = (axis + 1) % 3, b = (axis + 2) % 3; r.m[a * 5] = c; r.m[a * 4 + b] = s; r.m[b * 4 + a] = -s; r.m[b * 5] = c; return r; }

Matrix localTransform(const Prim& p) {
  Matrix m; const Value* order = p.attribute("xformOpOrder"); if (!order) { return m; }
  for (std::string op : order->strings) {
    if (op == "!resetXformStack!") { continue; } const bool invert = op.compare(0, 8, "!invert!") == 0; if (invert) { op = op.substr(8); }
    const Value* v = p.attribute(op); if (!v || !v->numbers() || op.compare(0, 8, "xformOp:")) { continue; }
    std::string kind = op.substr(8); kind = kind.substr(0, kind.find(':')); Matrix t; auto n = [&](size_t i) { return v->number(i); };
    if (kind == "translate" && v->numbers() >= 3) { for (int k = 0; k < 3; ++k) { t.m[12 + k] = invert ? -n(size_t(k)) : n(size_t(k)); } }
    else if (kind == "scale" && v->numbers() >= 3) { for (int k = 0; k < 3; ++k) { const double s = n(size_t(k)); t.m[k * 5] = invert ? (s != 0 ? 1 / s : 1) : s; } }
    else if (kind == "transform" && v->numbers() >= 16) { for (int k = 0; k < 16; ++k) { t.m[k] = n(size_t(k)); } }
    else if (kind == "orient" && v->numbers() >= 4) {
      const double w = n(0), x = n(1), y = n(2), z = n(3) * (invert ? -1 : 1), i = invert ? -1 : 1, a = x * i, b = y * i;
      const double r[9] = { 1 - 2 * (b * b + z * z), 2 * (a * b + z * w), 2 * (a * z - b * w), 2 * (a * b - z * w), 1 - 2 * (a * a + z * z), 2 * (b * z + a * w), 2 * (a * z + b * w), 2 * (b * z - a * w), 1 - 2 * (a * a + b * b) }; for (int j = 0; j < 9; ++j) { t.m[j / 3 * 4 + j % 3] = r[j]; }
    } else if (kind.compare(0, 6, "rotate") == 0) {
      const std::string axes = kind.substr(6);
      if (axes.size() == 1) { t = turn(axes[0] - 'X', invert ? -n(0) : n(0)); }
      else if (axes.size() == 3 && v->numbers() >= 3) { for (int j = 0; j < 3; ++j) { const int a = axes[size_t(invert ? 2 - j : j)] - 'X'; if (a < 0 || a > 2) { break; } t = t * turn(a, invert ? -n(size_t(a)) : n(size_t(a))); } }
    }
    m = t * m;
  }
  return m;
}

bool hashIn(const std::string& name, const char* prefix, uint64_t& hash) {
  const size_t n = std::strlen(prefix); if (name.compare(0, n, prefix) || name.size() != n + 16) { return false; }
  char* end; hash = std::strtoull(name.c_str() + n, &end, 16); return !*end;
}

struct Reader {
  Found& out; const Stage* stage = nullptr; std::map<std::string, int> known;

  int material(const std::string& path) {
    auto k = known.find(path); if (k != known.end()) { return k->second; } int& slot = known[path] = -1;
    const Prim* p = stage->find(path); if (!p) { return -1; }
    const Prim* shader = p->child("Shader"); if (!shader) { for (auto& c : p->children) { if (c->type == "Shader" || c->attribute("inputs:diffuse_texture") || c->attribute("info:mdl:sourceAsset")) { shader = c.get(); break; } } }
    if (!shader) { return -1; }
    Material m; auto file = [&](const char* n) { const Value* v = shader->attribute(std::string("inputs:") + n); return v ? v->text() : std::string(); };
    auto number = [&](const char* n, float& to) { const Value* v = shader->attribute(std::string("inputs:") + n); if (v && v->numbers()) { to = float(v->number()); return true; } return false; };
    auto on = [&](const char* n, bool d) { const Value* v = shader->attribute(std::string("inputs:") + n); return v && v->numbers() ? v->number() != 0 : d; };
    m.color = file("diffuse_texture"); m.normal = file("normalmap_texture"); m.roughness = file("reflectionroughness_texture"); m.metal = file("metallic_texture"); m.glow = file("emissive_mask_texture");
    if (const Value* v = shader->attribute("inputs:diffuse_color_constant"); v && v->numbers() >= 3) { m.hasColor = true; for (size_t i = 0; i < 3; ++i) { m.albedo[i] = float(v->number(i)); } }
    m.hasColor |= number("opacity_constant", m.albedo[3]); m.hasRoughness = number("reflection_roughness_constant", m.roughnessValue); m.hasMetal = number("metallic_constant", m.metalValue);
    if (const Value* v = shader->attribute("inputs:emissive_color_constant"); v && v->numbers() >= 3) { for (size_t i = 0; i < 3; ++i) { m.glowColor[i] = float(v->number(i)); } }
    number("emissive_intensity", m.glowStrength); m.emits = on("enable_emission", false); m.ignore = on("ignore_material", false); m.ownAlpha = !on("use_legacy_alpha_state", true); m.blend = on("blend_enabled", false);
    float f = 7; number("alpha_test_type", f); m.alphaTest = int(f); f = 0; number("alpha_test_reference_value", f); m.alphaReference = int(f);
    out.all.push_back(std::move(m)); return slot = int(out.all.size()) - 1;
  }
  int boundMaterial(const Prim& p, int inherited) { auto r = p.relationships.find("material:binding"); return r == p.relationships.end() || r->second.empty() ? inherited : std::max(material(r->second[0]), -1); }

  void mesh(const Prim& p, const Matrix& toRoot, int mat, Replacement& to) {
    const Value *points = p.attribute("points"), *counts = p.attribute("faceVertexCounts"), *corners = p.attribute("faceVertexIndices"); if (!points || !counts || !corners || points->kind != Value::Float) { return; }
    const Value* uv = nullptr; std::string uvName; for (const char* n : { "primvars:st", "primvars:uv", "primvars:st0", "primvars:st1", "primvars:st2", "primvars:UVMap" }) { if ((uv = p.attribute(n))) { uvName = n; break; } }
    std::string normalsName = p.attribute("primvars:normals") ? "primvars:normals" : "normals"; const Value *normals = p.attribute(normalsName), *color = p.attribute("primvars:displayColor"), *opacity = p.attribute("primvars:displayOpacity");
    const Value* side = p.attribute("doubleSided"); const Value* hand = p.attribute("orientation"); const bool flip = (hand && hand->text() == "leftHanded") != (determinant(toRoot) < 0);
    const size_t pointCount = points->floats.size() / 3, cornerCount = corners->ints.size();
    // Which element of a list belongs to a corner, by how many there are.
    auto element = [&](const Value* v, const std::string& name, int width, size_t corner, size_t vertex, size_t face) -> const double* {
      if (!v || v->kind != Value::Float) { return nullptr; } const size_t n = v->floats.size() / size_t(width); size_t i; if (!n) { return nullptr; }
      auto how = p.interpolations.find(name); const std::string mode = how == p.interpolations.end() ? "" : how->second;
      if (mode == "faceVarying" || (mode.empty() && n == cornerCount && n != pointCount)) { i = corner; } else if (mode == "uniform") { i = face; } else if (n == 1 || mode == "constant") { i = 0; } else { i = vertex; }
      if (const Value* index = p.attribute(name + ":indices"); index && i < index->ints.size()) { i = size_t(index->ints[i]); }
      return i < n ? &v->floats[i * size_t(width)] : nullptr;
    };
    Mesh whole; whole.material = mat; whole.doubleSided = side && side->number() != 0; std::vector<std::pair<uint32_t, uint32_t>> faces; faces.reserve(counts->ints.size()); size_t corner = 0; std::unordered_map<std::string, uint32_t> same;
    for (size_t f = 0; f < counts->ints.size(); ++f) {
      const size_t n = size_t(std::max<int64_t>(counts->ints[f], 0)); if (n > cornerCount - corner) { break; } std::vector<uint32_t> face; const uint32_t first = uint32_t(whole.indices.size());
      for (size_t c = corner; c < corner + n; ++c) {
        const size_t v = size_t(corners->ints[c]); if (v >= pointCount) { face.clear(); break; }
        Vertex x{}; point(toRoot, &points->floats[v * 3], x.position); if (const double* e = element(normals, normalsName, 3, c, v, f)) { normal(toRoot, e, x.normal); }
        if (const double* e = element(uv, uvName, 2, c, v, f)) { x.uv[0] = float(e[0]); x.uv[1] = float(1 - e[1]); } // USD counts from the bottom
        auto byte = [](double d) { return uint32_t(std::lround(std::clamp(d, 0.0, 1.0) * 255)); }; const double *k = element(color, "primvars:displayColor", 3, c, v, f), *a = element(opacity, "primvars:displayOpacity", 1, c, v, f);
        x.color = (a ? byte(a[0]) : 255) << 24 | (k ? byte(k[0]) << 16 | byte(k[1]) << 8 | byte(k[2]) : 0xffffffu);
        auto [it, fresh] = same.try_emplace(std::string(reinterpret_cast<const char*>(&x), sizeof(x)), uint32_t(whole.vertices.size())); if (fresh) { whole.vertices.push_back(x); } face.push_back(it->second);
      }
      for (size_t i = 2; i < face.size(); ++i) { whole.indices.insert(whole.indices.end(), { face[0], face[flip ? i : i - 1], face[flip ? i - 1 : i] }); }
      corner += n; faces.push_back({ first, uint32_t(whole.indices.size()) - first });
    }
    bool parts = false;
    for (auto& c : p.children) {
      if (c->type != "GeomSubset" || !c->active) { continue; } const Value* list = c->attribute("indices"); if (!list) { continue; }
      Mesh part; part.material = boundMaterial(*c, mat); part.doubleSided = whole.doubleSided; std::unordered_map<uint32_t, uint32_t> moved; parts = true;
      for (int64_t f : list->ints) { if (f < 0 || size_t(f) >= faces.size()) { continue; } for (uint32_t i = faces[size_t(f)].first; i < faces[size_t(f)].first + faces[size_t(f)].second; ++i) { auto [it, fresh] = moved.try_emplace(whole.indices[i], uint32_t(part.vertices.size())); if (fresh) { part.vertices.push_back(whole.vertices[whole.indices[i]]); } part.indices.push_back(it->second); } }
      if (!part.indices.empty()) { to.meshes.push_back(std::move(part)); }
    }
    if (!parts && !whole.indices.empty()) { to.meshes.push_back(std::move(whole)); }
  }

  void light(const Prim& p, const Matrix& toRoot, Replacement& to) {
    // The names have been "inputs:x" since USD 21.02, and "x" before.
    auto get = [&](const char* n) { const Value* v = p.attribute(std::string("inputs:") + n); return v ? v : p.attribute(n); }; auto number = [&](const char* n, double d) { const Value* v = get(n); return v && v->numbers() ? v->number() : d; };
    Light l; const double zero[3] = {}; point(toRoot, zero, l.position); for (int k = 0; k < 3; ++k) { l.xAxis[k] = float(toRoot.m[k]); l.yAxis[k] = float(toRoot.m[4 + k]); l.direction[k] = -float(toRoot.m[8 + k]); }
    const float scaleX = std::sqrt(l.xAxis[0] * l.xAxis[0] + l.xAxis[1] * l.xAxis[1] + l.xAxis[2] * l.xAxis[2]), scaleY = std::sqrt(l.yAxis[0] * l.yAxis[0] + l.yAxis[1] * l.yAxis[1] + l.yAxis[2] * l.yAxis[2]); if (!normalize(l.xAxis) || !normalize(l.yAxis) || !normalize(l.direction)) { return; }
    const double power = number("intensity", 1) * std::exp2(number("exposure", 0)); const Value* c = get("color"); for (size_t k = 0; k < 3; ++k) { l.radiance[k] = float(power * (c && c->numbers() >= 3 ? c->number(k) : 1)); }
    if (p.type == "SphereLight") { l.shape = Light::Sphere; l.size[0] = float(number("radius", 0.5)) * scaleX; } else if (p.type == "RectLight") { l.shape = Light::Rect; l.size[0] = float(number("width", 1)) * scaleX; l.size[1] = float(number("height", 1)) * scaleY; } else if (p.type == "DiskLight") { l.shape = Light::Disk; l.size[0] = float(number("radius", 0.5)) * scaleX; l.size[1] = float(number("radius", 0.5)) * scaleY; } else { return; }
    const double cone = number("shaping:cone:angle", 180); if (cone < 180) { l.coneCosine = float(std::cos(cone * 0.017453292519943295)); l.coneSoftness = float(number("shaping:cone:softness", 0)); }
    if (l.size[0] > 0) { to.lights.push_back(l); }
  }

  void walk(const Prim& p, const Matrix& parent, int mat, Replacement& to, bool root, int depth) {
    if (!p.active || depth > 64) { return; }
    const Matrix m = root ? Matrix() : localTransform(p) * parent; mat = boundMaterial(p, mat);
    if (p.type == "Mesh") { mesh(p, m, mat, to); } else if (p.type.size() > 5 && p.type.compare(p.type.size() - 5, 5, "Light") == 0) { light(p, m, to); }
    for (auto& c : p.children) { if (c->type != "GeomSubset" && c->type != "Material") { walk(*c, m, mat, to, false, depth + 1); } }
  }

  void read(const Stage& s, const std::string& file) {
    stage = &s; known.clear(); uint64_t hash; const std::string looks = "/RootNode/Looks";
    if (const Prim* p = s.find(looks)) { for (auto& c : p->children) { if (c->active && hashIn(c->name, "mat_", hash) && !out.materials.count(hash)) { const int m = material(looks + "/" + c->name); if (m >= 0) { out.materials[hash] = m; } } } }
    if (const Prim* p = s.find("/RootNode/meshes")) {
      for (auto& c : p->children) {
        if (!hashIn(c->name, "mesh_", hash) || out.meshes.count(hash)) { continue; }
        Replacement r; if (!c->active) { r.keepOriginal = false; out.meshes[hash] = r; continue; }
        const Prim* own = c->child("mesh"); if (const Value* v = c->attribute("preserveOriginalDrawCall")) { r.keepOriginal = v->number() != 0; } else if (c->referencesReplaced) { r.keepOriginal = false; } else if (own && own->activeKnown) { r.keepOriginal = own->active; }
        for (const std::string& gone : c->removed) { if (gone.find(c->name) != std::string::npos) { r.keepOriginal = false; } }
        walk(*c, Matrix(), -1, r, true, 0); if (!r.keepOriginal || !r.meshes.empty() || !r.lights.empty()) { out.meshes[hash] = std::move(r); }
      }
    }
    for (size_t i = 0; i < s.problems().size() && i < 20; ++i) { out.problems.push_back(s.problems()[i]); }
    if (!s.find("/RootNode")) { out.problems.push_back(file + ": replaces nothing, because it has no /RootNode"); }
  }
};

} // namespace

void Mods::stop() { m_stop = true; m_wake.notify_all(); if (m_thread.joinable()) { m_thread.join(); } m_stop = false; m_loading = false; }

void Mods::load(std::vector<std::string> folders, uint32_t maxPicture) {
  stop(); { std::lock_guard<std::mutex> l(m_lock); m_found.reset(); m_pictures.clear(); m_wanted.clear(); } m_maxPicture = maxPicture; m_loading = true;
  m_thread = std::thread([this, folders] { run(folders); });
}

void Mods::run(std::vector<std::string> folders) {
  auto found = std::make_shared<Found>();
  for (const std::string& f : folders) {
    std::vector<std::string> mods; if (DIR* d = opendir(f.c_str())) { while (dirent* e = readdir(d)) { if (e->d_name[0] != '.') { mods.push_back(e->d_name); } } closedir(d); } std::sort(mods.begin(), mods.end());
    for (const std::string& m : mods) {
      for (const char* name : { "mod.usda", "mod.usd", "mod.usdc" }) {
        const std::string file = f + "/" + m + "/" + name; struct stat st; if (stat(file.c_str(), &st) || m_stop) { continue; }
        Stage s; std::string error; if (s.open(file, error)) { ++found->mods; found->names.push_back(m); Reader{ *found }.read(s, file); } else { found->problems.push_back(m + ": " + error); } break;
      }
    }
  }
  { std::lock_guard<std::mutex> l(m_lock); m_found = found; } m_loading = false;
  std::unique_lock<std::mutex> l(m_lock);
  while (!m_stop) {
    if (m_wanted.empty()) { m_wake.wait(l); continue; }
    const std::string file = m_wanted.front(); m_wanted.erase(m_wanted.begin()); l.unlock();
    auto image = std::make_shared<Image>(); std::string error; const bool ok = readImage(file, m_maxPicture, *image, error); l.lock();
    if (ok) { m_pictures[file].image = image; } else { m_pictures[file].failed = true; }
  }
}

std::shared_ptr<Image> Mods::picture(const std::string& file, bool& failed) {
  std::lock_guard<std::mutex> l(m_lock); auto it = m_pictures.find(file); failed = false;
  if (it == m_pictures.end()) { m_pictures[file]; m_wanted.push_back(file); m_wake.notify_all(); return nullptr; }
  failed = it->second.failed; return it->second.image;
}

} // namespace rpm::usd
