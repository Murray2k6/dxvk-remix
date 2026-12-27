// The NUMOS sky (submodules/numos) inside the mobile path tracer: atmosphere, clouds, haze, night sky and weather.
#pragma once
#include <memory>
#include <string>
#include <vector>
#include <vulkan/vulkan.h>
#include "numos/renderer.h"
#include "numos/settings.h"

namespace rpm {

struct SkyImage { VkImage handle = VK_NULL_HANDLE; numos::Format format = numos::Format::RGBA16Float; uint32_t width = 0, height = 0; };

// The images that the sky shares with the path tracer. All are in VK_IMAGE_LAYOUT_GENERAL.
struct SkyImages { SkyImage environment, shadow, ping, pong, albedo, base, normal[2]; };

struct SkyInput {
  float view[16], projection[16];        // column vectors, column-major, depth 0 to 1
  bool rightHanded = false, zUp = false, cameraCut = false;
  uint32_t width = 0, height = 0, outputWidth = 0, outputHeight = 0;
  float unitsPerMeter = 1, deltaSeconds = 0;
  VkAccelerationStructureKHR tlas = VK_NULL_HANDLE;
  std::vector<numos::LocalLight> lights;
  numos::Settings settings;
  std::string weather;                   // a built-in preset's name, or empty for the settings alone
  float weatherSeconds = 0;
  bool lightningStrike = false;
};

struct SkyLight { bool distant; float direction[3], position[3], radius, cosHalfAngle, radiance[3]; int shadowChannel; };

struct SkyOutput {
  std::vector<SkyLight> lights;          // radiance times radianceScale
  float radianceScale = 1;               // a power of two that keeps nights precise in half floats
  float toSun[3] = { 0, 1, 0 }, toMoon[3] = { 0, 1, 0 }, shadowHalfExtent = 1;
};

struct SkyStatus {
  enum State { Off, Preparing, Ready, Unavailable } state = Off;
  uint32_t done = 0, total = 0;          // shaders, while preparing
  std::string reason;                    // why the sky is unavailable
};

class NumosSky {
public:
  // traced: the GPU has ray queries, so the haze can be shadowed by the scene. missing: what the GPU lacks for the sky, or empty.
  NumosSky(VkPhysicalDevice phys, VkDevice dev, bool traced, std::string missing);
  ~NumosSky();                           // the GPU has to be idle

  // Called once per frame while no frame is in flight. Prepares the sky on a worker thread when it is wanted, and says whether it is
  // ready to draw this frame. With wait, it stays until the worker is done, so that every run of a test draws the same frames.
  bool update(bool wanted, bool wait);
  // Records the sky's tables, the environment map and the cloud shadows, before the scene is traced. False when the GPU gave up on it.
  bool begin(VkCommandBuffer cmd, const SkyInput& input, const SkyImages& images, SkyOutput& output);
  // Records the clouds, the haze and the composite, after the noise filter. The result is in the base image.
  // cmd can be another one than begin() had, if that one was submitted before.
  void finish(VkCommandBuffer cmd, uint32_t normalIndex, bool lightInPong);
  // The shared images were made again.
  void forgetImages() { m_imagesChanged = true; }

  SkyStatus status() const;
  // Where compiled shaders are kept between runs. Empty keeps nothing.
  static void setCacheFile(const std::string& path);

private:
  struct Instance; struct Worker;
  void giveUp(const char* why);
  void collect();
  void prepare();

  std::unique_ptr<Instance> m_current;
  std::unique_ptr<Worker> m_worker;
  VkPhysicalDevice m_phys; VkDevice m_dev; bool m_traced; std::string m_reason; bool m_imagesChanged = false;
};

} // namespace rpm
