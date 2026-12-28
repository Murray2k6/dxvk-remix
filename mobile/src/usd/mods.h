// Finds Remix mods, reads what they replace, and loads their pictures, all on a thread of its own.
#pragma once
#include <array>
#include <atomic>
#include <condition_variable>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>
#include "../runtime/particles.h"
#include "image_file.h"

namespace rpm::usd {

struct Material {
  std::shared_ptr<const ParticlePreset> particles;                       // rise from everything with this material
  bool keepsLook = false;                                                // has particles and nothing else, so the game's material stays
  std::string color, normal, roughness, metal, glow;                     // files, or empty
  bool hasColor = false, hasRoughness = false, hasMetal = false, emits = false, ignore = false, ownAlpha = false, blend = false; int alphaTest = 7, alphaReference = 0;
  float albedo[4] = { 0.2f, 0.2f, 0.2f, 1 }, roughnessValue = 0.5f, metalValue = 0, glowColor[3] = { 1, 0.1f, 0.1f }, glowStrength = 40;
};
struct Vertex { float position[3], normal[3], uv[2]; uint32_t color; };
struct Mesh { std::vector<Vertex> vertices; std::vector<uint32_t> indices; int material = -1; bool doubleSided = false; std::shared_ptr<const ParticlePreset> particles; };
// To the space of the mesh that it replaces.
struct Light { enum Shape { Sphere, Rect, Disk } shape = Sphere; float position[3], xAxis[3], yAxis[3], direction[3], radiance[3], size[2], coneCosine = -2, coneSoftness = 0; };
struct Replacement { std::shared_ptr<const ParticlePreset> particles; bool keepOriginal = true, ignore = false; std::vector<Mesh> meshes; std::vector<Light> lights; };

struct Found {
  int mods = 0; std::vector<std::string> names, problems;
  std::unordered_map<uint64_t, int> materials; std::vector<Material> all; // by the hash in "mat_<hash>", and those that only meshes use
  std::unordered_map<uint64_t, Replacement> meshes;                       // by the hash in "mesh_<hash>"
};

class Mods {
public:
  ~Mods() { stop(); }
  // Starts over with every rtx-remix/mods folder in these places.
  void load(std::vector<std::string> folders, uint32_t maxPicture);
  // Never waits for the thread, which can be in the middle of a large file.
  void stop();
  bool loading() const { return m_work && m_work->loading; }
  std::shared_ptr<const Found> found() { if (!m_work) { return nullptr; } std::lock_guard<std::mutex> l(m_work->lock); return m_work->found; }
  // The picture once it is there. The first call asks for it. `failed` when there never will be one.
  void forget(const std::string& file);                                 // it is on the GPU now
  std::shared_ptr<Image> picture(const std::string& file, bool& failed);

private:
  // Belongs to the thread as well, which can outlive its owner until it sees that it is to stop.
  struct Work {
    std::mutex lock;
    std::condition_variable wake;
    std::atomic<bool> stop{ false }, loading{ true };
    uint32_t maxPicture = 1024;
    std::shared_ptr<const Found> found;
    struct Picture { std::shared_ptr<Image> image; bool failed = false; };
    std::map<std::string, Picture> pictures;
    std::vector<std::string> wanted;
    size_t bytes = 0;                                                    // of the pictures that nobody has taken yet
    void run(const std::vector<std::string>& folders);
  };
  std::shared_ptr<Work> m_work;
};

} // namespace rpm::usd
