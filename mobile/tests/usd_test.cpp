// Reads one small mod, written by Pixar's USD library as text and as binary, and a capture of our own.
// usage: usd_test FOLDER_OF_THE_SAMPLES FOLDER_TO_WRITE_TO
#include "../src/usd/capture.h"
#include "../src/usd/mods.h"
#include "../src/usd/usd_layer.h"
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <sys/stat.h>
#include <thread>
#include <unistd.h>

using namespace rpm::usd;

static int g_failed = 0;
static void check(bool ok, const char* what) { if (!ok) { std::printf("FAILED  %s\n", what); ++g_failed; } }
static bool near(float a, float b) { return std::fabs(a - b) < 1e-4f; }

int main(int argc, char** argv) {
  if (argc < 3) { return 2; }
  for (const char* kind : { "usda", "usdc" }) {
    const std::string samples = argv[1], place = std::string(argv[2]) + "/mods_" + kind; mkdir(place.c_str(), 0755); if (symlink((samples + "/" + kind).c_str(), (place + "/sample").c_str())) { return 2; }
    Mods mods; mods.load({ place }, 256); while (mods.loading()) { std::this_thread::sleep_for(std::chrono::milliseconds(5)); }
    const auto f = mods.found(); std::printf("%s\n", kind); check(f && f->mods == 1, "one mod"); if (!f || !f->mods) { continue; }
    for (auto& p : f->problems) { std::printf("problem: %s\n", p.c_str()); }
    auto m = f->materials.find(0x0123456789ABCDEFull); check(m != f->materials.end(), "the material"); if (m != f->materials.end()) { const Material& x = f->all[size_t(m->second)]; check(near(x.roughnessValue, 0.5f), "the stronger layer wins"); check(x.color.find("/parts/wall.dds") != std::string::npos, "the weaker layer adds"); }
    if (std::string(kind) == "usda") {
      auto e = f->materials.find(0xAA);
      const auto p = e == f->materials.end() ? nullptr : f->all[size_t(e->second)].particles;
      check(p && f->all[size_t(e->second)].keepsLook && p->perSecond == 30 && p->gravity == -98 && p->maxSize.size() == 2 && p->maxSize[0][1] == 4 && p->collision == rpm::ParticlePreset::Kill && p->hideEmitter && p->minSpin.size() == 256 && near(p->minSpin[255], 3) && p->maxLife == 1, "a particle system");
    }
    auto r = f->meshes.find(0xFEDCBA9876543210ull); check(r != f->meshes.end(), "the mesh"); if (r == f->meshes.end()) { continue; }
    check(!r->second.keepOriginal, "the original goes"); check(r->second.meshes.size() == 1 && r->second.lights.size() == 1, "a mesh and a light");
    const Mesh& s = r->second.meshes.at(0); check(s.indices.size() == 9, "three triangles"); check(s.material >= 0 && near(f->all[size_t(s.material)].metalValue, 1), "its own material");
    bool corner = false; for (const Vertex& v : s.vertices) { corner |= near(v.position[0], 1) && near(v.position[1], 2) && near(v.position[2], 2) && near(v.uv[0], 1) && near(v.uv[1], 1); } check(corner, "a corner in its place"); // (1, 0, 0) turned to (0, 0, -1), then moved
    const Light& l = r->second.lights.at(0); check(near(l.position[0], 1) && near(l.position[1], 3) && near(l.position[2], 3) && near(l.radiance[1], 4) && near(l.size[0], 0.25f), "the light");
  }

  Capture c; c.game = "test \"game\""; for (int i = 0; i < 16; ++i) { c.cameraToWorld[i] = i % 5 == 0; }
  Image i; i.width = 5; i.height = 3; for (int k = 0; k < 60; ++k) { i.rgba.push_back(uint8_t(k * 4)); } c.textures[7] = i; c.looks[7].texture = 7;
  Mesh part; part.vertices = { { { 0, 0, 0 }, { 0, 0, 1 }, { 0, 0.25f }, 0xffffffffu }, { { 1, 0, 0 }, { 0, 0, 1 }, { 1, 0 }, 0x80ff8000u }, { { 0, 1.5f, 0 }, { 0, 0, 1 }, { 0, 1 }, 0xffffffffu } }; part.indices = { 0, 1, 2 }; c.meshes[9].parts.push_back(part); c.meshes[9].look = 7;
  Capture::Item item; item.mesh = 9; item.look = 7; const float t[3][4] = { { 1, 0, 0, 10 }, { 0, 1, 0, 20 }, { 0, 0, 1, 30 } }; std::memcpy(item.transform, t, sizeof(t)); c.items = { item, item };
  std::string error; const std::string path = writeCapture(std::string(argv[2]) + "/captures", c, error); check(!path.empty(), error.c_str());
  Stage stage; check(stage.open(path, error), error.c_str()); for (auto& p : stage.problems()) { std::printf("problem: %s\n", p.c_str()); ++g_failed; }
  const Prim* mesh = stage.find("/RootNode/instances/inst_0000000000000009_1/mesh"); check(mesh && mesh->attribute("points") && mesh->attribute("points")->floats.size() == 9 && near(float(mesh->attribute("points")->floats[7]), 1.5f), "the capture's mesh, by way of two references");
  if (mesh) { check(near(float(mesh->attribute("primvars:st")->floats[1]), 0.75f), "its texture coordinates"); }
  const Prim* look = stage.find("/RootNode/Looks/mat_0000000000000007/Shader"); const Value* file = look ? look->attribute("inputs:diffuse_texture") : nullptr; Image back; check(file && readImage(file->text(), 256, back, error) && back.width == 5 && back.rgba == i.rgba, "the capture's texture");
  std::printf(g_failed ? "USD: %d checks failed\n" : "USD: all checks passed\n", g_failed); return g_failed != 0;
}
