// Writes the scene that is on the screen as USD, in the folders and with the names of the desktop's captures, so that the RTX Remix
// Toolkit and mods can refer to it.
#pragma once
#include <functional>
#include <map>
#include <string>
#include <vector>
#include "image_file.h"
#include "mods.h"

namespace rpm::usd {

struct Capture {
  struct Look { uint64_t texture = 0; float color[4] = { 1, 1, 1, 1 }, roughness = 0.5f, metal = 0; bool smooth = true, repeatU = true, repeatV = true, holes = false; };
  struct Shape { std::vector<Mesh> parts; uint64_t look = 0; bool doubleSided = false; };
  struct Item { uint64_t mesh = 0, look = 0; float transform[3][4]; bool sky = false; };
  struct Lamp { Light light; bool distant = false; float angle = 0; };
  std::map<uint64_t, Image> textures; std::map<uint64_t, Look> looks; std::map<uint64_t, Shape> meshes; std::vector<Item> items; std::vector<Lamp> lights;
  float cameraToWorld[16], fieldOfView = 1, aspect = 1; bool zUp = false; double metersPerUnit = 1; std::string game;
};

// Returns the path of the scene's file, or nothing with the reason in error.
std::string writeCapture(const std::string& folder, const Capture& scene, std::string& error);

} // namespace rpm::usd
