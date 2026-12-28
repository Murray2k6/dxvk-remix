#include "fog.h"

#include "shader_build.h"

#include <algorithm>
#include <iterator>

namespace rpm {
void logf(const char* fmt, ...) __attribute__((format(printf, 1, 2)));

namespace {

const uint32_t kLightSpv[] = {
#include "fog.comp.inc"
};
const uint32_t kLightSoftSpv[] = {
#include "fog.soft.inc"
};
const uint32_t kLightScreenSpv[] = {
#include "fog.screen.inc"
};
const uint32_t kSumSpv[] = {
#include "fog_sum.comp.inc"
};
const uint32_t kSumSoftSpv[] = {
#include "fog_sum.soft.inc"
};

constexpr uint32_t kWidth = 80, kHeight = 45, kDepth = 40;             // FOG_CELLS in fog.glsl

} // namespace

Fog::Fog(VkPhysicalDevice phys, VkDevice dev, VkDescriptorSetLayout frameLayout, Rays rays, uint32_t frameStorageImages) : m_phys(phys), m_dev(dev), m_rays(rays) {
  VkPhysicalDeviceProperties props;
  vkGetPhysicalDeviceProperties(phys, &props);
  const bool enough = props.limits.maxPerStageDescriptorStorageImages >= frameStorageImages + 2;
  if (!create(1, 1, 1, m_none) || !enough) {
    return;
  }
  const VkDescriptorSetLayoutBinding b[] = { { 0, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr },
    { 1, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr }, { 2, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr } };
  VkDescriptorSetLayoutCreateInfo li{ VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, nullptr, 0, uint32_t(std::size(b)), b };
  bool ok = vkCreateDescriptorSetLayout(dev, &li, nullptr, &m_setLayout) == VK_SUCCESS;
  if (ok) {
    const VkDescriptorSetLayout sets[2] = { frameLayout, m_setLayout };
    const VkPushConstantRange first{ VK_SHADER_STAGE_COMPUTE_BIT, 0, 4 };
    VkPipelineLayoutCreateInfo pl{ VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, nullptr, 0, 2, sets, 1, &first };
    ok = vkCreatePipelineLayout(dev, &pl, nullptr, &m_layout) == VK_SUCCESS;
  }
  const VkDescriptorPoolSize sizes[] = { { VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 4 }, { VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 2 } };
  VkDescriptorPoolCreateInfo dp{ VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, nullptr, 0, 2, uint32_t(std::size(sizes)), sizes };
  ok = ok && vkCreateDescriptorPool(dev, &dp, nullptr, &m_pool) == VK_SUCCESS;
  if (ok) {
    const VkDescriptorSetLayout two[2] = { m_setLayout, m_setLayout };
    VkDescriptorSetAllocateInfo da{ VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, nullptr, m_pool, 2, two };
    ok = vkAllocateDescriptorSets(dev, &da, m_sets) == VK_SUCCESS;
  }
  m_supported = ok;
}

Fog::~Fog() {
  if (m_thread.joinable()) {
    m_thread.join();
  }
  for (Image* i : { &m_cells[0], &m_cells[1], &m_sum, &m_none }) {
    destroy(*i);
  }
  vkDestroyPipeline(m_dev, m_light, nullptr);
  vkDestroyPipeline(m_dev, m_add, nullptr);
  vkDestroyDescriptorPool(m_dev, m_pool, nullptr);
  vkDestroyPipelineLayout(m_dev, m_layout, nullptr);
  vkDestroyDescriptorSetLayout(m_dev, m_setLayout, nullptr);
}

bool Fog::create(uint32_t w, uint32_t h, uint32_t d, Image& out) {
  VkImageCreateInfo ci{ VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO };
  ci.imageType = VK_IMAGE_TYPE_3D;
  ci.format = VK_FORMAT_R16G16B16A16_SFLOAT;
  ci.extent = { w, h, d };
  ci.mipLevels = ci.arrayLayers = 1;
  ci.samples = VK_SAMPLE_COUNT_1_BIT;
  ci.tiling = VK_IMAGE_TILING_OPTIMAL;
  ci.usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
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
  vi.viewType = VK_IMAGE_VIEW_TYPE_3D;
  vi.format = ci.format;
  vi.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
  return vkCreateImageView(m_dev, &vi, nullptr, &out.view) == VK_SUCCESS;
}

void Fog::destroy(Image& i) {
  vkDestroyImageView(m_dev, i.view, nullptr);
  vkDestroyImage(m_dev, i.handle, nullptr);
  vkFreeMemory(m_dev, i.memory, nullptr);
  i = {};
}

void Fog::build() {
  bool ok = create(kWidth, kHeight, kDepth, m_cells[0]) && create(kWidth, kHeight, kDepth, m_cells[1]) && create(kWidth, kHeight, kDepth + 1, m_sum);
  VkPhysicalDeviceProperties props;
  vkGetPhysicalDeviceProperties(m_phys, &props);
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
  if (m_rays == Hardware) {
    make(kLightSpv, sizeof(kLightSpv), m_light);
    make(kSumSpv, sizeof(kSumSpv), m_add);
  } else {
    m_rays == Software ? make(kLightSoftSpv, sizeof(kLightSoftSpv), m_light) : make(kLightScreenSpv, sizeof(kLightScreenSpv), m_light);
    make(kSumSoftSpv, sizeof(kSumSoftSpv), m_add);
  }
  for (uint32_t s = 0; ok && s < 2; ++s) {
    const auto G = VK_IMAGE_LAYOUT_GENERAL;
    const VkDescriptorImageInfo images[3] = { { VK_NULL_HANDLE, m_cells[s].view, G }, { VK_NULL_HANDLE, m_cells[s ^ 1].view, G }, { VK_NULL_HANDLE, m_sum.view, G } };
    VkWriteDescriptorSet w[3];
    for (uint32_t i = 0; i < 3; ++i) {
      w[i] = { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, m_sets[s], i, 0, 1, i == 1 ? VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE : VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, &images[i], nullptr, nullptr };
    }
    vkUpdateDescriptorSets(m_dev, 3, w, 0, nullptr);
  }
  logf(ok ? "the volumetric light is ready" : "the shaders of the volumetric light were not built");
  if (ok) {
    shader_build::saveCache(m_dev, props);
  }
  m_state = ok ? 2 : 3;
}

bool Fog::ready(bool wait) {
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

void Fog::prepare(VkCommandBuffer cmd) {
  if (m_prepared || !m_none.handle) {
    return;
  }
  m_prepared = true;
  VkImageMemoryBarrier b{ VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, nullptr, 0, VK_ACCESS_SHADER_READ_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL, VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, m_none.handle, { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 } };
  vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 0, nullptr, 0, nullptr, 1, &b);
}

bool Fog::record(VkCommandBuffer cmd, VkDescriptorSet frameSet, uint32_t pieces, const std::function<VkCommandBuffer()>& next) {
  const auto C = VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
  if (m_new) {
    m_new = false;
    VkImageMemoryBarrier b[3];
    const Image* const images[3] = { &m_cells[0], &m_cells[1], &m_sum };
    for (int i = 0; i < 3; ++i) {
      b[i] = { VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, nullptr, 0, VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL, VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, images[i]->handle, { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 } };
    }
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, C, 0, 0, nullptr, 0, nullptr, 3, b);
  }
  m_slot ^= 1;
  m_drawn = true;
  const VkDescriptorSet sets[2] = { frameSet, m_sets[m_slot] };
  auto barrier = [&] {
    VkMemoryBarrier b{ VK_STRUCTURE_TYPE_MEMORY_BARRIER, nullptr, VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT };
    vkCmdPipelineBarrier(cmd, C, C, 0, 1, &b, 0, nullptr, 0, nullptr);
  };
  pieces = std::clamp(pieces, 1u, kDepth / 4);
  for (uint32_t i = 0; i < pieces; ++i) {
    if (i && !(cmd = next())) {
      return false;
    }
    const uint32_t from = kDepth * i / pieces, to = kDepth * (i + 1) / pieces;
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, m_layout, 0, 2, sets, 0, nullptr);
    vkCmdPushConstants(cmd, m_layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, 4, &from);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, m_light);
    vkCmdDispatch(cmd, (kWidth + 7) / 8, (kHeight + 7) / 8, to - from);
  }
  barrier();
  vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, m_add);
  vkCmdDispatch(cmd, (kWidth + 7) / 8, (kHeight + 7) / 8, 1);
  barrier();
  return true;
}

} // namespace rpm
