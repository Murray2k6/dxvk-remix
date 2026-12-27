#pragma once

#include <atomic>
#include <cstdint>
#include <memory>
#include <thread>

#include <vulkan/vulkan.h>

namespace rpm {

// Snapdragon Game Super Resolution 2 (third_party/gsr), which builds a large picture from several small ones, each with its pixels a bit elsewhere.
// It runs after the noise filter and has its resources in descriptor set 1. Set 0 is that of the other passes.
class Upscaler {
public:
  struct Frame {
    uint32_t width, height;                // of the traced picture
    uint32_t outWidth, outHeight;
    float jitter[2];                       // in pixels of the traced picture
    float lensAcross;                      // half of the view's width at the distance 1
    bool still;                            // the camera has not moved
    bool reset;                            // nothing of the frames before may be used
    bool fromPong;                         // where the noise filter has left the light
  };

  Upscaler(VkPhysicalDevice phys, VkDevice dev, VkDescriptorSetLayout frameLayout, bool softRays);
  ~Upscaler();

  // Returns whether this GPU has enough storage images for it.
  bool supported() const { return m_supported; }
  // Builds the shaders on a thread of its own. The first call starts that.
  bool ready(bool wait);
  // The GPU has to be idle. Returns false when there is no memory for the images.
  bool resize(const Frame& frame);
  void record(VkCommandBuffer cmd, VkDescriptorSet frameSet, const Frame& frame);

private:
  struct Image { VkImage handle = VK_NULL_HANDLE; VkImageView view = VK_NULL_HANDLE, depth = VK_NULL_HANDLE; VkDeviceMemory memory = VK_NULL_HANDLE; };
  bool create(uint32_t w, uint32_t h, VkFormat format, Image& out);
  void destroy(Image& i);
  void build();
  void writeSet(uint32_t slot);

  VkPhysicalDevice m_phys;
  VkDevice m_dev;
  bool m_soft;
  bool m_supported = false;
  VkDescriptorSetLayout m_setLayout = VK_NULL_HANDLE;
  VkPipelineLayout m_layout = VK_NULL_HANDLE;
  VkDescriptorPool m_pool = VK_NULL_HANDLE;
  VkDescriptorSet m_sets[2] = {};
  VkSampler m_linear = VK_NULL_HANDLE, m_nearest = VK_NULL_HANDLE;
  VkBuffer m_params = VK_NULL_HANDLE;
  VkDeviceMemory m_paramsMemory = VK_NULL_HANDLE;
  char* m_paramsMap = nullptr;
  VkDeviceSize m_paramsStep = 256;
  VkPipeline m_input[2] = {}, m_convert = VK_NULL_HANDLE, m_upscale = VK_NULL_HANDLE, m_output = VK_NULL_HANDLE;
  std::thread m_thread;
  std::atomic<int> m_state{ 0 };           // 0 not started, 1 being built, 2 ready, 3 failed
  Image m_color, m_motionDepth, m_clip, m_luma, m_history[2], m_result;
  uint32_t m_width = 0, m_height = 0, m_outWidth = 0, m_outHeight = 0, m_slot = 0;
  int m_still = 0;
  bool m_newSmall = false, m_newLarge = false;
};

} // namespace rpm
