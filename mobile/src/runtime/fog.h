// Volumetric light: a grid of fog in front of the camera, lit with shadow rays and kept from frame to frame. See docs/Volumetrics.md.
#pragma once
#include <vulkan/vulkan.h>

#include <atomic>
#include <cstdint>
#include <functional>
#include <thread>

namespace rpm {

class Fog {
public:
  enum Rays { Hardware, Software, SoftwareScreenBuffer };              // which version of the shaders the renderer uses

  Fog(VkPhysicalDevice phys, VkDevice dev, VkDescriptorSetLayout frameLayout, Rays rays, uint32_t frameStorageImages);
  ~Fog();
  bool supported() const { return m_supported; }
  // Whether its shaders and images are there. The first call starts to build them.
  bool ready(bool wait);
  bool building() const { return m_state == 1; }

  // What the frame's descriptor set shows as the fog: an empty image, or the one that record() draws.
  VkImageView view() const { return m_none.view; }
  VkImageView sum() const { return m_sum.view; }
  void prepare(VkCommandBuffer cmd);                                   // before the first use of view()
  // Lights the cells in as many jobs as asked for. next() ends a job, binds nothing, and returns the command buffer to go on with.
  bool record(VkCommandBuffer cmd, VkDescriptorSet frameSet, uint32_t pieces, const std::function<VkCommandBuffer()>& next);
  bool fresh() const { return !m_drawn; }                              // there is nothing to keep yet
  void forget() { m_drawn = false; }

private:
  struct Image {
    VkImage handle = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    VkImageView view = VK_NULL_HANDLE;
  };
  bool create(uint32_t w, uint32_t h, uint32_t d, Image& out);
  void destroy(Image& i);
  void build();

  VkPhysicalDevice m_phys;
  VkDevice m_dev;
  Rays m_rays;
  bool m_supported = false, m_drawn = false, m_new = true, m_prepared = false;
  std::atomic<int> m_state{ 0 };                                       // 1: being built, 2: there, 3: failed
  std::thread m_thread;
  VkDescriptorSetLayout m_setLayout = VK_NULL_HANDLE;
  VkPipelineLayout m_layout = VK_NULL_HANDLE;
  VkDescriptorPool m_pool = VK_NULL_HANDLE;
  VkDescriptorSet m_sets[2] = {};
  VkPipeline m_light = VK_NULL_HANDLE, m_add = VK_NULL_HANDLE;
  Image m_cells[2], m_sum, m_none;
  uint32_t m_slot = 0;
};

} // namespace rpm
