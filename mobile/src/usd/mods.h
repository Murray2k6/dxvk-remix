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
#include "image_file.h"

namespace rpm::usd {

struct Material {
  std::string color, normal, roughness, metal, glow;                     // files, or empty
  bool hasColor = false, hasRoughness = false, hasMetal = false, emits = false, ignore = false, ownAlpha = false, blend = false; int alphaTest = 7, alphaReference = 0;
  float albedo[4] = { 0.2f, 0.2f, 0.2f, 1 }, roughnessValue = 0.5f, metalValue = 0, glowColor[3] = { 1, 0.1f, 0.1f }, glowStrength = 40;
};
struct Vertex { float position[3], normal[3], uv[2]; uint32_t color; };
struct Mesh { std::vector<Vertex> vertices; std::vector<uint32_t> indices; int material = -1; bool doubleSided = false; };
// To the space of the mesh that it replaces.
struct Light { enum Shape { Sphere, Rect, Disk } shape = Sphere; float position[3], xAxis[3], yAxis[3], direction[3], radiance[3], size[2], coneCosine = -2, coneSoftness = 0; };
struct Replacement { bool keepOriginal = true, ignore = false; std::vector<Mesh> meshes; std::vector<Light> lights; };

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
  void stop();
  bool loading() const { return m_loading; }
  std::shared_ptr<const Found> found() { std::lock_guard<std::mutex> l(m_lock); return m_found; }
  // The picture once it is there. The first call asks for it. `failed` when there never will be one.
  void forget(const std::string& file) { std::lock_guard<std::mutex> l(m_lock); m_pictures.erase(file); }   // it is on the GPU now
  std::shared_ptr<Image> picture(const std::string& file, bool& failed);

private:
  void run(std::vector<std::string> folders);
  std::thread m_thread; std::mutex m_lock; std::condition_variable m_wake; std::atomic<bool> m_stop{ false }, m_loading{ false }; uint32_t m_maxPicture = 1024;
  std::shared_ptr<const Found> m_found; struct Picture { std::shared_ptr<Image> image; bool failed = false; }; std::map<std::string, Picture> m_pictures; std::vector<std::string> m_wanted;
};

} // namespace rpm::usd
