#include "super_resolution.h"

#include "shader_build.h"

#include <iterator>

namespace rpm {
void logf(const char* fmt, ...) __attribute__((format(printf, 1, 2)));
namespace {

const uint32_t kCollectSpv[] = {
#include "sr_collect.comp.inc"
};
const uint32_t kCollectSoftSpv[] = {
#include "sr_collect.soft.inc"
};
const uint32_t kCollectScreenSpv[] = {
#include "sr_collect.screen.inc"
};
const uint32_t kFinishSpv[] = {
#include "sr_finish.comp.inc"
};
const uint32_t kFinishSoftSpv[] = {
#include "sr_finish.soft.inc"
};

struct Settings {
  uint32_t fresh;
  float sharpness;
};

} // namespace

SuperResolution::SuperResolution(VkPhysicalDevice phys, VkDevice dev, VkDescriptorSetLayout frameLayout, Shaders shaders, uint32_t frameStorageImages) : m_phys(phys), m_dev(dev), m_shaders(shaders) {
  VkPhysicalDeviceProperties props;
  vkGetPhysicalDeviceProperties(phys, &props);
  if (props.limits.maxPerStageDescriptorStorageImages < frameStorageImages + 1) {
    return;
  }
  VkSamplerCreateInfo si{ VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO };
  si.magFilter = si.minFilter = VK_FILTER_LINEAR;
  si.addressModeU = si.addressModeV = si.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
  const VkDescriptorSetLayoutBinding b[] = { { 0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr },
    { 1, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr }, { 2, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr } };
  VkDescriptorSetLayoutCreateInfo li{ VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, nullptr, 0, uint32_t(std::size(b)), b };
  bool ok = vkCreateSampler(dev, &si, nullptr, &m_linear) == VK_SUCCESS && vkCreateDescriptorSetLayout(dev, &li, nullptr, &m_setLayout) == VK_SUCCESS;
  if (ok) {
    const VkDescriptorSetLayout sets[2] = { frameLayout, m_setLayout };
    const VkPushConstantRange range{ VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(Settings) };
    VkPipelineLayoutCreateInfo pl{ VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, nullptr, 0, 2, sets, 1, &range };
    ok = vkCreatePipelineLayout(dev, &pl, nullptr, &m_layout) == VK_SUCCESS;
  }
  const VkDescriptorPoolSize sizes[] = { { VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 4 }, { VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 2 } };
  VkDescriptorPoolCreateInfo dp{ VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, nullptr, 0, 2, uint32_t(std::size(sizes)), sizes };
  ok = ok && vkCreateDescriptorPool(dev, &dp, nullptr, &m_pool) == VK_SUCCESS;
  if (ok) {
    const VkDescriptorSetLayout two[2] = { m_setLayout, m_setLayout };
    VkDescriptorSetAllocateInfo da{ VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, nullptr, m_pool, 2, two };
    ok = vkAllocateDescriptorSets(dev, &da, m_sets) == VK_SUCCESS;
  }
  m_supported = ok;
}

SuperResolution::~SuperResolution() {
  if (m_thread.joinable()) {
    m_thread.join();
  }
  destroy(m_pictures[0]);
  destroy(m_pictures[1]);
  vkDestroyPipeline(m_dev, m_collect, nullptr);
  vkDestroyPipeline(m_dev, m_finish, nullptr);
  vkDestroyDescriptorPool(m_dev, m_pool, nullptr);
  vkDestroyPipelineLayout(m_dev, m_layout, nullptr);
  vkDestroyDescriptorSetLayout(m_dev, m_setLayout, nullptr);
  vkDestroySampler(m_dev, m_linear, nullptr);
}

void SuperResolution::build() {
  VkPhysicalDeviceProperties props;
  vkGetPhysicalDeviceProperties(m_phys, &props);
  bool ok = true;
  auto make = [&](const uint32_t* code, size_t size, VkPipeline& out) {
    shader_build::Compile turn;
    VkShaderModuleCreateInfo mi{ VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, nullptr, 0, size, code };
    VkShaderModule module;
    if (!ok || vkCreateShaderModule(m_dev, &mi, nullptr, &module) != VK_SUCCESS) {
      ok = false;
      return;
    }
    VkComputePipelineCreateInfo pi{ VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO };
    pi.stage = { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_COMPUTE_BIT, module, "main", nullptr };
    pi.layout = m_layout;
    ok = vkCreateComputePipelines(m_dev, shader_build::cache(m_dev, props), 1, &pi, nullptr, &out) == VK_SUCCESS;
    vkDestroyShaderModule(m_dev, module, nullptr);
  };
  switch (m_shaders) {
  case Hardware: make(kCollectSpv, sizeof(kCollectSpv), m_collect); break;
  case Software: make(kCollectSoftSpv, sizeof(kCollectSoftSpv), m_collect); break;
  default: make(kCollectScreenSpv, sizeof(kCollectScreenSpv), m_collect); break;
  }
  m_shaders == Hardware ? make(kFinishSpv, sizeof(kFinishSpv), m_finish) : make(kFinishSoftSpv, sizeof(kFinishSoftSpv), m_finish);
  if (ok) {
    shader_build::saveCache(m_dev, props);
  }
  logf(ok ? "Remix Plus SR is ready" : "the shaders of Remix Plus SR were not built");
  m_state = ok ? 2 : 3;
}

bool SuperResolution::ready(bool wait) {
  if (!m_supported) {
    return false;
  }
  if (!m_state) {
    m_state = 1;
    shader_build::queue(2);
    m_thread = std::thread([this] { build(); });
  }
  if (wait && m_thread.joinable()) {
    m_thread.join();
  }
  return m_state == 2;
}

bool SuperResolution::create(uint32_t width, uint32_t height, Image& out) {
  VkImageCreateInfo ci{ VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO };
  ci.imageType = VK_IMAGE_TYPE_2D;
  ci.format = VK_FORMAT_R16G16B16A16_SFLOAT;
  ci.extent = { width, height, 1 };
  ci.mipLevels = ci.arrayLayers = 1;
  ci.samples = VK_SAMPLE_COUNT_1_BIT;
  ci.tiling = VK_IMAGE_TILING_OPTIMAL;
  ci.usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
  if (vkCreateImage(m_dev, &ci, nullptr, &out.handle) != VK_SUCCESS) {
    return false;
  }
  VkMemoryRequirements req;
  vkGetImageMemoryRequirements(m_dev, out.handle, &req);
  VkPhysicalDeviceMemoryProperties mem;
  vkGetPhysicalDeviceMemoryProperties(m_phys, &mem);
  uint32_t type = 0;
  while (type < mem.memoryTypeCount && (!(req.memoryTypeBits >> type & 1) || !(mem.memoryTypes[type].propertyFlags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT))) {
    ++type;
  }
  VkMemoryAllocateInfo ai{ VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, nullptr, req.size, type };
  if (type == mem.memoryTypeCount || vkAllocateMemory(m_dev, &ai, nullptr, &out.memory) != VK_SUCCESS || vkBindImageMemory(m_dev, out.handle, out.memory, 0) != VK_SUCCESS) {
    return false;
  }
  VkImageViewCreateInfo vi{ VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO };
  vi.image = out.handle;
  vi.viewType = VK_IMAGE_VIEW_TYPE_2D;
  vi.format = ci.format;
  vi.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
  return vkCreateImageView(m_dev, &vi, nullptr, &out.view) == VK_SUCCESS;
}

void SuperResolution::destroy(Image& image) {
  vkDestroyImageView(m_dev, image.view, nullptr);
  vkDestroyImage(m_dev, image.handle, nullptr);
  vkFreeMemory(m_dev, image.memory, nullptr);
  image = {};
}

bool SuperResolution::resize(uint32_t width, uint32_t height) {
  if (width == m_width && height == m_height) {
    return true;
  }
  destroy(m_pictures[0]);
  destroy(m_pictures[1]);
  m_width = 0;
  if (!create(width, height, m_pictures[0]) || !create(width, height, m_pictures[1])) {
    return false;
  }
  m_width = width;
  m_height = height;
  m_new = true;
  const auto G = VK_IMAGE_LAYOUT_GENERAL;
  for (uint32_t slot = 0; slot < 2; ++slot) {
    const VkDescriptorImageInfo before{ m_linear, m_pictures[slot ^ 1].view, G }, now{ m_linear, m_pictures[slot].view, G };
    const VkWriteDescriptorSet w[] = { { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, m_sets[slot], 0, 0, 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &before, nullptr, nullptr },
      { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, m_sets[slot], 1, 0, 1, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, &now, nullptr, nullptr },
      { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, m_sets[slot], 2, 0, 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &now, nullptr, nullptr } };
    vkUpdateDescriptorSets(m_dev, uint32_t(std::size(w)), w, 0, nullptr);
  }
  return true;
}

void SuperResolution::record(VkCommandBuffer cmd, VkDescriptorSet frameSet, bool reset, float sharpness) {
  const auto C = VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
  if (m_new) {
    for (const Image& i : m_pictures) {
      VkImageMemoryBarrier b{ VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, nullptr, 0, VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL, VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, i.handle, { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 } };
      vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, C, 0, 0, nullptr, 0, nullptr, 1, &b);
    }
  }
  const Settings settings{ reset || m_new, sharpness };
  m_new = false;
  m_slot ^= 1;
  const VkDescriptorSet sets[2] = { frameSet, m_sets[m_slot] };
  vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, m_layout, 0, 2, sets, 0, nullptr);
  vkCmdPushConstants(cmd, m_layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(settings), &settings);
  for (VkPipeline pipeline : { m_collect, m_finish }) {
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline);
    vkCmdDispatch(cmd, (m_width + 7) / 8, (m_height + 7) / 8, 1);
    VkMemoryBarrier b{ VK_STRUCTURE_TYPE_MEMORY_BARRIER, nullptr, VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT };
    vkCmdPipelineBarrier(cmd, C, C, 0, 1, &b, 0, nullptr, 0, nullptr);
  }
}

} // namespace rpm
