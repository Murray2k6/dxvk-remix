#pragma once
#include <atomic>
#include <cstdint>
#include <thread>
#include <vulkan/vulkan.h>

namespace rpm {

// Remix Plus SR, the upscaler of this project (shaders/sr_collect.comp and sr_finish.comp). It builds the picture of the screen from several traced
// ones and needs only one storage image, so that it also runs on GPUs that have too few for Snapdragon GSR 2.
class SuperResolution {
public:
  enum Shaders { Hardware, Software, SoftwareScreenBuffer };           // which version of the shaders the renderer uses

  SuperResolution(VkPhysicalDevice phys, VkDevice dev, VkDescriptorSetLayout frameLayout, Shaders shaders, uint32_t frameStorageImages);
  ~SuperResolution();
  bool supported() const { return m_supported; }
  // Compiles the shaders on a thread of its own. The first call starts that.
  bool ready(bool wait);
  // The GPU has to be idle. Returns false when there is no memory for the images.
  bool resize(uint32_t width, uint32_t height);
  void record(VkCommandBuffer cmd, VkDescriptorSet frameSet, bool reset, float sharpness);

private:
  struct Image {
    VkImage handle = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    VkImageView view = VK_NULL_HANDLE;
  };
  bool create(uint32_t width, uint32_t height, Image& out);
  void destroy(Image& image);
  void build();

  VkPhysicalDevice m_phys;
  VkDevice m_dev;
  Shaders m_shaders;
  bool m_supported = false, m_new = false;
  std::atomic<int> m_state{ 0 };                                       // 1: being compiled, 2: ready, 3: failed
  std::thread m_thread;
  VkSampler m_linear = VK_NULL_HANDLE;
  VkDescriptorSetLayout m_setLayout = VK_NULL_HANDLE;
  VkPipelineLayout m_layout = VK_NULL_HANDLE;
  VkDescriptorPool m_pool = VK_NULL_HANDLE;
  VkDescriptorSet m_sets[2] = {};
  VkPipeline m_collect = VK_NULL_HANDLE, m_finish = VK_NULL_HANDLE;
  Image m_pictures[2];
  uint32_t m_width = 0, m_height = 0, m_slot = 0;
};

} // namespace rpm
