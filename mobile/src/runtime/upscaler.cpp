#include "upscaler.h"

#include "shader_build.h"

#include <cmath>
#include <cstring>
#include <vector>

namespace rpm {
void logf(const char* fmt, ...) __attribute__((format(printf, 1, 2)));

namespace {

const uint32_t kConvertSpv[] = {
#include "gsr_convert.inc"
};
const uint32_t kUpscaleSpv[] = {
#include "gsr_upscale.inc"
};
const uint32_t kInputSpv[] = {
#include "gsr_input.comp.inc"
};
const uint32_t kInputSoftSpv[] = {
#include "gsr_input.soft.inc"
};
const uint32_t kOutputSpv[] = {
#include "gsr_output.comp.inc"
};
const uint32_t kOutputSoftSpv[] = {
#include "gsr_output.soft.inc"
};

// The Params block of the GSR shaders. No vector in it crosses a border of 16 bytes, so std140 is the same.
struct Params {
  uint32_t renderSize[2], displaySize[2];
  float renderSizeRcp[2], displaySizeRcp[2];
  float jitterOffset[2], unused[2];
  float clipToPrevClip[16];                // not needed, because every pixel says how it has moved
  float preExposure, cameraFovAngleHor, cameraNear, minLerpContribution;
  uint32_t sameCamera, reset, end[2];
};
static_assert(sizeof(Params) == 144, "std140");

constexpr uint32_t kSampled[] = { 1, 2, 3, 7, 8, 9, 16 };
constexpr uint32_t kStored[] = { 10, 11, 12, 13, 14, 15 };
constexpr uint32_t kFrameImages = 10;      // of descriptor set 0

void imageBarrier(VkCommandBuffer cmd, VkImage image, VkImageLayout from, VkPipelineStageFlags src, VkAccessFlags srcAccess, VkPipelineStageFlags dst, VkAccessFlags dstAccess) {
  VkImageMemoryBarrier b{ VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, nullptr, srcAccess, dstAccess, from, VK_IMAGE_LAYOUT_GENERAL, VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, image, { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 } };
  vkCmdPipelineBarrier(cmd, src, dst, 0, 0, nullptr, 0, nullptr, 1, &b);
}

} // namespace

Upscaler::Upscaler(VkPhysicalDevice phys, VkDevice dev, VkDescriptorSetLayout frameLayout, bool softRays) : m_phys(phys), m_dev(dev), m_soft(softRays) {
  VkPhysicalDeviceProperties props;
  vkGetPhysicalDeviceProperties(phys, &props);
  const uint32_t images = kFrameImages + uint32_t(std::size(kStored));
  if (props.limits.maxPerStageDescriptorStorageImages < images || props.limits.maxDescriptorSetStorageImages < images) {
    return;
  }
  std::vector<VkDescriptorSetLayoutBinding> b;
  b.push_back({ 0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr });
  for (uint32_t i : kSampled) {
    b.push_back({ i, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr });
  }
  for (uint32_t i : kStored) {
    b.push_back({ i, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr });
  }
  VkDescriptorSetLayoutCreateInfo li{ VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, nullptr, 0, uint32_t(b.size()), b.data() };
  bool ok = vkCreateDescriptorSetLayout(dev, &li, nullptr, &m_setLayout) == VK_SUCCESS;
  if (ok) {
    const VkDescriptorSetLayout sets[2] = { frameLayout, m_setLayout };
    VkPipelineLayoutCreateInfo pl{ VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, nullptr, 0, 2, sets, 0, nullptr };
    ok = vkCreatePipelineLayout(dev, &pl, nullptr, &m_layout) == VK_SUCCESS;
  }
  const VkDescriptorPoolSize sizes[] = { { VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 2 }, { VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 2 * uint32_t(std::size(kSampled)) }, { VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 2 * uint32_t(std::size(kStored)) } };
  VkDescriptorPoolCreateInfo dp{ VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, nullptr, 0, 2, uint32_t(std::size(sizes)), sizes };
  ok = ok && vkCreateDescriptorPool(dev, &dp, nullptr, &m_pool) == VK_SUCCESS;
  if (ok) {
    const VkDescriptorSetLayout two[2] = { m_setLayout, m_setLayout };
    VkDescriptorSetAllocateInfo da{ VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, nullptr, m_pool, 2, two };
    ok = vkAllocateDescriptorSets(dev, &da, m_sets) == VK_SUCCESS;
  }
  for (VkSampler* s : { &m_linear, &m_nearest }) {
    VkSamplerCreateInfo si{ VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO };
    si.magFilter = si.minFilter = s == &m_linear ? VK_FILTER_LINEAR : VK_FILTER_NEAREST;
    si.addressModeU = si.addressModeV = si.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    ok = ok && vkCreateSampler(dev, &si, nullptr, s) == VK_SUCCESS;
  }
  if (ok) {
    m_paramsStep = (sizeof(Params) + props.limits.minUniformBufferOffsetAlignment - 1) / props.limits.minUniformBufferOffsetAlignment * props.limits.minUniformBufferOffsetAlignment;
    VkBufferCreateInfo bi{ VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, nullptr, 0, m_paramsStep * 2, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, VK_SHARING_MODE_EXCLUSIVE, 0, nullptr };
    ok = vkCreateBuffer(dev, &bi, nullptr, &m_params) == VK_SUCCESS;
  }
  if (ok) {
    VkMemoryRequirements req;
    vkGetBufferMemoryRequirements(dev, m_params, &req);
    VkPhysicalDeviceMemoryProperties mem;
    vkGetPhysicalDeviceMemoryProperties(phys, &mem);
    const VkMemoryPropertyFlags want = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    uint32_t type = 0;
    while (type < mem.memoryTypeCount && (!(req.memoryTypeBits >> type & 1) || (mem.memoryTypes[type].propertyFlags & want) != want)) {
      ++type;
    }
    VkMemoryAllocateInfo ai{ VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, nullptr, req.size, type };
    void* map = nullptr;
    ok = type < mem.memoryTypeCount && vkAllocateMemory(dev, &ai, nullptr, &m_paramsMemory) == VK_SUCCESS && vkBindBufferMemory(dev, m_params, m_paramsMemory, 0) == VK_SUCCESS
      && vkMapMemory(dev, m_paramsMemory, 0, VK_WHOLE_SIZE, 0, &map) == VK_SUCCESS;
    m_paramsMap = static_cast<char*>(map);
  }
  m_supported = ok;
}

Upscaler::~Upscaler() {
  if (m_thread.joinable()) {
    m_thread.join();
  }
  for (Image* i : { &m_color, &m_motionDepth, &m_clip, &m_luma, &m_history[0], &m_history[1], &m_result }) {
    destroy(*i);
  }
  for (VkPipeline p : { m_input[0], m_input[1], m_convert, m_upscale, m_output }) {
    vkDestroyPipeline(m_dev, p, nullptr);
  }
  vkDestroyBuffer(m_dev, m_params, nullptr);
  vkFreeMemory(m_dev, m_paramsMemory, nullptr);
  vkDestroySampler(m_dev, m_linear, nullptr);
  vkDestroySampler(m_dev, m_nearest, nullptr);
  vkDestroyDescriptorPool(m_dev, m_pool, nullptr);
  vkDestroyPipelineLayout(m_dev, m_layout, nullptr);
  vkDestroyDescriptorSetLayout(m_dev, m_setLayout, nullptr);
}

void Upscaler::build() {
  bool ok = true;
  VkPhysicalDeviceProperties props;
  vkGetPhysicalDeviceProperties(m_phys, &props);
  auto make = [&](const uint32_t* code, size_t size, int32_t constant, VkPipeline& out) {
    shader_build::Compile turn;
    VkShaderModuleCreateInfo mi{ VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, nullptr, 0, size, code };
    VkShaderModule module;
    if (!ok || vkCreateShaderModule(m_dev, &mi, nullptr, &module) != VK_SUCCESS) {
      ok = false;
      return;
    }
    const VkSpecializationMapEntry entry{ 0, 0, 4 };
    const VkSpecializationInfo spec{ 1, &entry, 4, &constant };
    VkComputePipelineCreateInfo pi{ VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO };
    pi.stage = { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_COMPUTE_BIT, module, "main", constant >= 0 ? &spec : nullptr };
    pi.layout = m_layout;
    ok = vkCreateComputePipelines(m_dev, shader_build::cache(m_dev, props), 1, &pi, nullptr, &out) == VK_SUCCESS;
    vkDestroyShaderModule(m_dev, module, nullptr);
  };
  for (int32_t i = 0; i < 2; ++i) {
    m_soft ? make(kInputSoftSpv, sizeof(kInputSoftSpv), i, m_input[i]) : make(kInputSpv, sizeof(kInputSpv), i, m_input[i]);
  }
  make(kConvertSpv, sizeof(kConvertSpv), -1, m_convert);
  make(kUpscaleSpv, sizeof(kUpscaleSpv), -1, m_upscale);
  m_soft ? make(kOutputSoftSpv, sizeof(kOutputSoftSpv), -1, m_output) : make(kOutputSpv, sizeof(kOutputSpv), -1, m_output);
  logf(ok ? "Snapdragon GSR 2 is ready" : "the shaders of Snapdragon GSR 2 were not built");
  if (ok) {
    shader_build::saveCache(m_dev, props);
  }
  m_state = ok ? 2 : 3;
}

bool Upscaler::ready(bool wait) {
  if (!m_supported) {
    return false;
  }
  if (!m_state) {
    m_state = 1;
    shader_build::queue(5);
    m_thread = std::thread([this] { build(); });
  }
  if (wait && m_thread.joinable()) {
    m_thread.join();
  }
  return m_state == 2;
}

bool Upscaler::create(uint32_t w, uint32_t h, VkFormat format, Image& out) {
  VkImageCreateInfo ci{ VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO };
  ci.imageType = VK_IMAGE_TYPE_2D;
  ci.format = format;
  ci.extent = { w, h, 1 };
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
  vi.viewType = VK_IMAGE_VIEW_TYPE_2D;
  vi.format = format;
  vi.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
  if (vkCreateImageView(m_dev, &vi, nullptr, &out.view) != VK_SUCCESS) {
    return false;
  }
  // The depth is the third part of the image with the motion, and GSR reads the first part of its depth.
  vi.components.r = VK_COMPONENT_SWIZZLE_B;
  return format != VK_FORMAT_R32G32B32A32_SFLOAT || vkCreateImageView(m_dev, &vi, nullptr, &out.depth) == VK_SUCCESS;
}

void Upscaler::destroy(Image& i) {
  vkDestroyImageView(m_dev, i.view, nullptr);
  vkDestroyImageView(m_dev, i.depth, nullptr);
  vkDestroyImage(m_dev, i.handle, nullptr);
  vkFreeMemory(m_dev, i.memory, nullptr);
  i = {};
}

bool Upscaler::resize(const Frame& f) {
  const VkFormat half = VK_FORMAT_R16G16B16A16_SFLOAT;
  bool ok = true;
  if (f.width != m_width || f.height != m_height) {
    for (Image* i : { &m_color, &m_motionDepth, &m_clip, &m_luma }) {
      destroy(*i);
    }
    ok = create(f.width, f.height, half, m_color) && create(f.width, f.height, VK_FORMAT_R32G32B32A32_SFLOAT, m_motionDepth) && create(f.width, f.height, half, m_clip) && create(f.width, f.height, VK_FORMAT_R32_UINT, m_luma);
    m_width = ok ? f.width : 0;
    m_height = f.height;
    m_newSmall = true;
  }
  if (ok && (f.outWidth != m_outWidth || f.outHeight != m_outHeight)) {
    for (Image* i : { &m_history[0], &m_history[1], &m_result }) {
      destroy(*i);
      ok = ok && create(f.outWidth, f.outHeight, half, *i);
    }
    m_outWidth = ok ? f.outWidth : 0;
    m_outHeight = f.outHeight;
    m_newLarge = true;
  }
  return ok;
}

void Upscaler::writeSet(uint32_t slot) {
  const auto G = VK_IMAGE_LAYOUT_GENERAL;
  const VkDescriptorBufferInfo params{ m_params, m_paramsStep * slot, sizeof(Params) };
  // In the order of kSampled and kStored.
  const VkDescriptorImageInfo sampled[] = { { m_linear, m_color.view, G }, { m_nearest, m_motionDepth.depth, G }, { m_nearest, m_motionDepth.view, G }, { m_linear, m_history[slot ^ 1].view, G },
    { m_linear, m_clip.view, G }, { m_nearest, m_luma.view, G }, { m_linear, m_result.view, G } };
  const VkDescriptorImageInfo stored[] = { { VK_NULL_HANDLE, m_clip.view, G }, { VK_NULL_HANDLE, m_luma.view, G }, { VK_NULL_HANDLE, m_result.view, G }, { VK_NULL_HANDLE, m_history[slot].view, G },
    { VK_NULL_HANDLE, m_color.view, G }, { VK_NULL_HANDLE, m_motionDepth.view, G } };
  static_assert(std::size(sampled) == std::size(kSampled) && std::size(stored) == std::size(kStored));
  std::vector<VkWriteDescriptorSet> w;
  w.push_back({ VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, m_sets[slot], 0, 0, 1, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, nullptr, &params, nullptr });
  for (size_t i = 0; i < std::size(kSampled); ++i) {
    w.push_back({ VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, m_sets[slot], kSampled[i], 0, 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &sampled[i], nullptr, nullptr });
  }
  for (size_t i = 0; i < std::size(kStored); ++i) {
    w.push_back({ VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, m_sets[slot], kStored[i], 0, 1, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, &stored[i], nullptr, nullptr });
  }
  vkUpdateDescriptorSets(m_dev, uint32_t(w.size()), w.data(), 0, nullptr);
}

void Upscaler::record(VkCommandBuffer cmd, VkDescriptorSet frameSet, const Frame& f) {
  const auto C = VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
  const auto T = VK_PIPELINE_STAGE_TRANSFER_BIT;
  const auto U = VK_IMAGE_LAYOUT_UNDEFINED;
  if (m_newSmall) {
    for (Image* i : { &m_color, &m_motionDepth, &m_clip, &m_luma }) {
      imageBarrier(cmd, i->handle, U, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, 0, C, VK_ACCESS_SHADER_WRITE_BIT);
    }
  }
  const bool reset = f.reset || m_newLarge;
  if (m_newLarge) {
    // A reset multiplies the history by 0, and that keeps what is not a number.
    const VkClearColorValue black{};
    const VkImageSubresourceRange all{ VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
    for (Image* i : { &m_history[0], &m_history[1], &m_result }) {
      imageBarrier(cmd, i->handle, U, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, 0, T, VK_ACCESS_TRANSFER_WRITE_BIT);
      vkCmdClearColorImage(cmd, i->handle, VK_IMAGE_LAYOUT_GENERAL, &black, 1, &all);
      imageBarrier(cmd, i->handle, VK_IMAGE_LAYOUT_GENERAL, T, VK_ACCESS_TRANSFER_WRITE_BIT, C, VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT);
    }
  }
  m_newSmall = m_newLarge = false;
  m_slot ^= 1;
  m_still = f.still && !reset ? m_still + 1 : 0;

  Params p{};
  p.renderSize[0] = f.width;
  p.renderSize[1] = f.height;
  p.displaySize[0] = f.outWidth;
  p.displaySize[1] = f.outHeight;
  p.renderSizeRcp[0] = 1.0f / float(f.width);
  p.renderSizeRcp[1] = 1.0f / float(f.height);
  p.displaySizeRcp[0] = 1.0f / float(f.outWidth);
  p.displaySizeRcp[1] = 1.0f / float(f.outHeight);
  p.jitterOffset[0] = f.jitter[0];
  p.jitterOffset[1] = f.jitter[1];
  p.preExposure = 1;                       // the color comes with its exposure
  p.cameraFovAngleHor = f.lensAcross;
  p.minLerpContribution = m_still > 5 ? 0.3f : 0.0f;
  p.sameCamera = f.still;
  p.reset = reset;
  std::memcpy(m_paramsMap + m_paramsStep * m_slot, &p, sizeof(p));
  writeSet(m_slot);

  const VkDescriptorSet sets[2] = { frameSet, m_sets[m_slot] };
  vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, m_layout, 0, 2, sets, 0, nullptr);
  auto pass = [&](VkPipeline pipeline, uint32_t w, uint32_t h) {
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline);
    vkCmdDispatch(cmd, (w + 7) / 8, (h + 7) / 8, 1);
    VkMemoryBarrier b{ VK_STRUCTURE_TYPE_MEMORY_BARRIER, nullptr, VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT };
    vkCmdPipelineBarrier(cmd, C, C, 0, 1, &b, 0, nullptr, 0, nullptr);
  };
  pass(m_input[f.fromPong], f.width, f.height);
  pass(m_convert, f.width, f.height);
  pass(m_upscale, f.outWidth, f.outHeight);
  pass(m_output, f.outWidth, f.outHeight);
}

} // namespace rpm
