#include "game.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef __ANDROID__
#define VK_USE_PLATFORM_ANDROID_KHR
#include <android/log.h>
#define LOG(...) __android_log_print(ANDROID_LOG_INFO, "ShellBeach", __VA_ARGS__)
#else
#define LOG(...) (printf(__VA_ARGS__), putchar('\n'))
#endif
#include <vulkan/vulkan.h>

#define CHECK(x) do { const VkResult r_ = (x); if (r_ != VK_SUCCESS) { LOG("%s returned %d", #x, (int)r_); return 0; } } while (0)
enum { kFrames = 2, kMaxImages = 8, kStep = 256, kUniforms = kStep * (1 + kMaxDraws), kBarBytes = kMaxBars * 6 * 12 };

static const uint32_t kSceneVert[] = {
#include "game_scene.vert.inc"
};
static const uint32_t kSceneFrag[] = {
#include "game_scene.frag.inc"
};
static const uint32_t kBarsVert[] = {
#include "game_bars.vert.inc"
};
static const uint32_t kBarsFrag[] = {
#include "game_bars.frag.inc"
};

typedef struct { VkBuffer buffer; VkDeviceMemory memory; void* map; } Buffer;
static VkInstance g_instance;
static VkPhysicalDevice g_gpu;
static VkDevice g_device;
static VkQueue g_queue;
static VkSurfaceKHR g_surface;
static VkSwapchainKHR g_swapchain;
static uint32_t g_family, g_width, g_height, g_imageCount, g_frame, g_last;
static VkFormat g_format;
static VkImage g_images[kMaxImages], g_depth;
static VkImageView g_views[kMaxImages], g_depthView;
static VkDeviceMemory g_depthMemory;
static VkFramebuffer g_framebuffers[kMaxImages];
static VkRenderPass g_pass;
static VkCommandPool g_pool;
static VkCommandBuffer g_commands[kFrames];
static VkFence g_fences[kFrames];
static VkSemaphore g_acquired[kFrames], g_drawn[kMaxImages];
static VkPipelineLayout g_sceneLayout, g_barLayout;
static VkPipeline g_solid, g_glass, g_bars;
static VkDescriptorSet g_sets[kFrames][kTextures], g_objects[kFrames];
static Buffer g_uniforms[kFrames], g_barVertices[kFrames], g_geometry;
static struct { uint32_t indices, first; int32_t base; } g_meshes[kMeshes];

static uint32_t memoryType(uint32_t bits, VkMemoryPropertyFlags want) {
  VkPhysicalDeviceMemoryProperties m;
  vkGetPhysicalDeviceMemoryProperties(g_gpu, &m);
  for (uint32_t i = 0; i < m.memoryTypeCount; ++i) {
    if (bits >> i & 1 && (m.memoryTypes[i].propertyFlags & want) == want) {
      return i;
    }
  }
  return 0;
}

static int makeBuffer(Buffer* b, VkDeviceSize size, VkBufferUsageFlags usage, int host) {
  const VkBufferCreateInfo ci = { .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = size, .usage = usage };
  CHECK(vkCreateBuffer(g_device, &ci, NULL, &b->buffer));
  VkMemoryRequirements r;
  vkGetBufferMemoryRequirements(g_device, b->buffer, &r);
  const VkMemoryAllocateInfo ai = { .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = r.size, .memoryTypeIndex = memoryType(r.memoryTypeBits, host ? VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT : VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) };
  CHECK(vkAllocateMemory(g_device, &ai, NULL, &b->memory));
  CHECK(vkBindBufferMemory(g_device, b->buffer, b->memory, 0));
  if (host) {
    CHECK(vkMapMemory(g_device, b->memory, 0, VK_WHOLE_SIZE, 0, &b->map));
  }
  return 1;
}

static int makeImage(uint32_t w, uint32_t h, VkFormat format, VkImageUsageFlags usage, VkImageAspectFlags aspect, VkImage* image, VkDeviceMemory* memory, VkImageView* view) {
  const VkImageCreateInfo ci = { .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D, .format = format, .extent = { w, h, 1 }, .mipLevels = 1, .arrayLayers = 1, .samples = VK_SAMPLE_COUNT_1_BIT, .usage = usage };
  CHECK(vkCreateImage(g_device, &ci, NULL, image));
  VkMemoryRequirements r;
  vkGetImageMemoryRequirements(g_device, *image, &r);
  const VkMemoryAllocateInfo ai = { .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = r.size, .memoryTypeIndex = memoryType(r.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) };
  CHECK(vkAllocateMemory(g_device, &ai, NULL, memory));
  CHECK(vkBindImageMemory(g_device, *image, *memory, 0));
  const VkImageViewCreateInfo vi = { .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = *image, .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = format, .subresourceRange = { aspect, 0, 1, 0, 1 } };
  CHECK(vkCreateImageView(g_device, &vi, NULL, view));
  return 1;
}

static void turn(VkCommandBuffer c, VkImage image, VkImageLayout from, VkImageLayout to) {
  const VkImageMemoryBarrier b = { .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT, .dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT, .oldLayout = from, .newLayout = to, .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .image = image, .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 } };
  vkCmdPipelineBarrier(c, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, NULL, 0, NULL, 1, &b);
}

static int makeSwapchain(void) {
  vkDeviceWaitIdle(g_device);
  for (uint32_t i = 0; i < g_imageCount; ++i) {
    vkDestroyFramebuffer(g_device, g_framebuffers[i], NULL);
    vkDestroyImageView(g_device, g_views[i], NULL);
  }
  if (g_depth) {
    vkDestroyImageView(g_device, g_depthView, NULL);
    vkDestroyImage(g_device, g_depth, NULL);
    vkFreeMemory(g_device, g_depthMemory, NULL);
  }
  VkSurfaceCapabilitiesKHR caps;
  CHECK(vkGetPhysicalDeviceSurfaceCapabilitiesKHR(g_gpu, g_surface, &caps));
  g_width = caps.currentExtent.width == ~0u ? 960 : caps.currentExtent.width;
  g_height = caps.currentExtent.width == ~0u ? 540 : caps.currentExtent.height;
  const uint32_t most = caps.maxImageCount && caps.maxImageCount < kMaxImages ? caps.maxImageCount : kMaxImages, want = caps.minImageCount + 1 < most ? caps.minImageCount + 1 : most;
  const VkSwapchainKHR old = g_swapchain;
  const VkSwapchainCreateInfoKHR ci = { .sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR, .surface = g_surface, .minImageCount = want, .imageFormat = g_format, .imageColorSpace = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR, .imageExtent = { g_width, g_height }, .imageArrayLayers = 1,
    .imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | (caps.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_SRC_BIT), .preTransform = caps.supportedTransforms & VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR ? VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR : caps.currentTransform, .compositeAlpha = caps.supportedCompositeAlpha & -caps.supportedCompositeAlpha, .presentMode = VK_PRESENT_MODE_FIFO_KHR, .clipped = VK_TRUE, .oldSwapchain = old };
  CHECK(vkCreateSwapchainKHR(g_device, &ci, NULL, &g_swapchain));
  if (old) {
    vkDestroySwapchainKHR(g_device, old, NULL);
  }
  g_imageCount = kMaxImages;
  CHECK(vkGetSwapchainImagesKHR(g_device, g_swapchain, &g_imageCount, g_images));
  if (!makeImage(g_width, g_height, VK_FORMAT_D16_UNORM, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT, VK_IMAGE_ASPECT_DEPTH_BIT, &g_depth, &g_depthMemory, &g_depthView)) {
    return 0;
  }
  for (uint32_t i = 0; i < g_imageCount; ++i) {
    const VkImageViewCreateInfo vi = { .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = g_images[i], .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = g_format, .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 } };
    CHECK(vkCreateImageView(g_device, &vi, NULL, &g_views[i]));
    const VkImageView both[2] = { g_views[i], g_depthView };
    const VkFramebufferCreateInfo fi = { .sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, .renderPass = g_pass, .attachmentCount = 2, .pAttachments = both, .width = g_width, .height = g_height, .layers = 1 };
    CHECK(vkCreateFramebuffer(g_device, &fi, NULL, &g_framebuffers[i]));
  }
  LOG("Vulkan draws %u x %u in %u images", g_width, g_height, g_imageCount);
  return 1;
}

static VkShaderModule module(const uint32_t* words, size_t size) {
  VkShaderModule m = VK_NULL_HANDLE;
  const VkShaderModuleCreateInfo ci = { .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = size, .pCode = words };
  vkCreateShaderModule(g_device, &ci, NULL, &m);
  return m;
}

static int makePipeline(VkPipeline* out, VkPipelineLayout layout, VkShaderModule vert, VkShaderModule frag, int bars, int blend) {
  const VkPipelineShaderStageCreateInfo stages[2] = { { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_VERTEX_BIT, .module = vert, .pName = "main" }, { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = frag, .pName = "main" } };
  const VkVertexInputBindingDescription binding = { 0, bars ? 12 : sizeof(Vertex), VK_VERTEX_INPUT_RATE_VERTEX };
  const VkVertexInputAttributeDescription scene[4] = { { 0, 0, VK_FORMAT_R32G32B32_SFLOAT, 0 }, { 1, 0, VK_FORMAT_R32G32B32_SFLOAT, 12 }, { 2, 0, VK_FORMAT_R32G32_SFLOAT, 24 }, { 3, 0, VK_FORMAT_R8G8B8A8_UNORM, 32 } }, flat[2] = { { 0, 0, VK_FORMAT_R32G32_SFLOAT, 0 }, { 1, 0, VK_FORMAT_R8G8B8A8_UNORM, 8 } };
  const VkPipelineVertexInputStateCreateInfo vi = { .sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO, .vertexBindingDescriptionCount = 1, .pVertexBindingDescriptions = &binding, .vertexAttributeDescriptionCount = bars ? 2 : 4, .pVertexAttributeDescriptions = bars ? flat : scene };
  const VkPipelineInputAssemblyStateCreateInfo ia = { .sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO, .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST };
  const VkPipelineViewportStateCreateInfo vp = { .sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO, .viewportCount = 1, .scissorCount = 1 };
  const VkPipelineRasterizationStateCreateInfo rs = { .sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO, .cullMode = bars || blend ? VK_CULL_MODE_NONE : VK_CULL_MODE_BACK_BIT, .frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE, .lineWidth = 1 };
  const VkPipelineMultisampleStateCreateInfo ms = { .sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO, .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT };
  const VkPipelineDepthStencilStateCreateInfo ds = { .sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO, .depthTestEnable = !bars, .depthWriteEnable = !bars && !blend, .depthCompareOp = VK_COMPARE_OP_LESS_OR_EQUAL };
  const VkPipelineColorBlendAttachmentState a = { blend, VK_BLEND_FACTOR_SRC_ALPHA, VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA, VK_BLEND_OP_ADD, VK_BLEND_FACTOR_ONE, VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA, VK_BLEND_OP_ADD, 15 };
  const VkPipelineColorBlendStateCreateInfo cb = { .sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO, .attachmentCount = 1, .pAttachments = &a };
  const VkDynamicState dynamic[] = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR };
  const VkPipelineDynamicStateCreateInfo dy = { .sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO, .dynamicStateCount = 2, .pDynamicStates = dynamic };
  const VkGraphicsPipelineCreateInfo gi = { .sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, .stageCount = 2, .pStages = stages, .pVertexInputState = &vi, .pInputAssemblyState = &ia, .pViewportState = &vp, .pRasterizationState = &rs, .pMultisampleState = &ms, .pDepthStencilState = &ds, .pColorBlendState = &cb, .pDynamicState = &dy, .layout = layout, .renderPass = g_pass };
  CHECK(vkCreateGraphicsPipelines(g_device, VK_NULL_HANDLE, 1, &gi, NULL, out));
  return 1;
}

static int makeDevice(void* window) {
#ifdef __ANDROID__
  const char* const extensions[] = { VK_KHR_SURFACE_EXTENSION_NAME, VK_KHR_ANDROID_SURFACE_EXTENSION_NAME };
#else
  const char* const extensions[] = { VK_KHR_SURFACE_EXTENSION_NAME, VK_EXT_HEADLESS_SURFACE_EXTENSION_NAME };
#endif
  const VkApplicationInfo app = { .sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .pApplicationName = "Shell Beach", .pEngineName = "ShellBeach", .apiVersion = VK_API_VERSION_1_0 };
  const VkInstanceCreateInfo ii = { .sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, .pApplicationInfo = &app, .enabledExtensionCount = 2, .ppEnabledExtensionNames = extensions };
  CHECK(vkCreateInstance(&ii, NULL, &g_instance));
  uint32_t n = 1;
  if (vkEnumeratePhysicalDevices(g_instance, &n, &g_gpu) < 0 || !n) {
    LOG("no Vulkan GPU");
    return 0;
  }
#ifdef __ANDROID__
  const VkAndroidSurfaceCreateInfoKHR si = { .sType = VK_STRUCTURE_TYPE_ANDROID_SURFACE_CREATE_INFO_KHR, .window = window };
  CHECK(vkCreateAndroidSurfaceKHR(g_instance, &si, NULL, &g_surface));
#else
  (void)window;
  const VkHeadlessSurfaceCreateInfoEXT si = { .sType = VK_STRUCTURE_TYPE_HEADLESS_SURFACE_CREATE_INFO_EXT };
  CHECK(((PFN_vkCreateHeadlessSurfaceEXT)vkGetInstanceProcAddr(g_instance, "vkCreateHeadlessSurfaceEXT"))(g_instance, &si, NULL, &g_surface));
#endif
  VkQueueFamilyProperties families[16];
  n = 16;
  vkGetPhysicalDeviceQueueFamilyProperties(g_gpu, &n, families);
  for (g_family = 0; g_family < n; ++g_family) {
    VkBool32 shows = 0;
    vkGetPhysicalDeviceSurfaceSupportKHR(g_gpu, g_family, g_surface, &shows);
    if (shows && families[g_family].queueFlags & VK_QUEUE_GRAPHICS_BIT) {
      break;
    }
  }
  if (g_family == n) {
    LOG("no queue that can draw and show");
    return 0;
  }
  const float priority = 1;
  const VkDeviceQueueCreateInfo qi = { .sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueFamilyIndex = g_family, .queueCount = 1, .pQueuePriorities = &priority };
  const char* const swapchain = VK_KHR_SWAPCHAIN_EXTENSION_NAME;
  const VkDeviceCreateInfo di = { .sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .queueCreateInfoCount = 1, .pQueueCreateInfos = &qi, .enabledExtensionCount = 1, .ppEnabledExtensionNames = &swapchain };
  CHECK(vkCreateDevice(g_gpu, &di, NULL, &g_device));
  vkGetDeviceQueue(g_device, g_family, 0, &g_queue);
  VkSurfaceFormatKHR formats[64];
  n = 64;
  const VkResult listed = vkGetPhysicalDeviceSurfaceFormatsKHR(g_gpu, g_surface, &n, formats);
  if (listed < 0 || !n) {
    return 0;
  }
  g_format = formats[0].format;
  for (uint32_t i = n; i-- > 0;) {
    if (formats[i].format == VK_FORMAT_R8G8B8A8_UNORM || formats[i].format == VK_FORMAT_B8G8R8A8_UNORM) {
      g_format = formats[i].format;
    }
  }
  return 1;
}

static int makeContent(void) {
  Buffer staging;
  VkImageView views[kTextures];
  const VkDeviceSize picture = kTextureSize * kTextureSize * 4, vertices = 4096 * sizeof(Vertex) * kMeshes, indices = 24576 * 2 * kMeshes;
  if (!makeBuffer(&staging, picture * kTextures + vertices + indices, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, 1) || !makeBuffer(&g_geometry, vertices + indices, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT, 0)) {
    return 0;
  }
  const VkCommandBufferBeginInfo bi = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT };
  const VkCommandBuffer c = g_commands[0];
  CHECK(vkBeginCommandBuffer(c, &bi));
  uint8_t* const map = staging.map;
  for (int t = 0; t < kTextures; ++t) {
    VkImage image;
    VkDeviceMemory memory;
    gameTexture(t, map + picture * (VkDeviceSize)t);
    if (!makeImage(kTextureSize, kTextureSize, VK_FORMAT_R8G8B8A8_UNORM, VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, VK_IMAGE_ASPECT_COLOR_BIT, &image, &memory, &views[t])) {
      return 0;
    }
    const VkBufferImageCopy r = { .bufferOffset = picture * (VkDeviceSize)t, .imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 }, .imageExtent = { kTextureSize, kTextureSize, 1 } };
    turn(c, image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    vkCmdCopyBufferToImage(c, staging.buffer, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &r);
    turn(c, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
  }
  Mesh meshes[kMeshes];
  gameMeshes(meshes);
  uint32_t vertex = 0, index = 0;
  for (int m = 0; m < kMeshes; ++m) {
    memcpy(map + picture * kTextures + vertex * sizeof(Vertex), meshes[m].vertices, meshes[m].vertexCount * sizeof(Vertex));
    memcpy(map + picture * kTextures + vertices + index * 2, meshes[m].indices, meshes[m].indexCount * 2);
    g_meshes[m].indices = meshes[m].indexCount; g_meshes[m].first = index; g_meshes[m].base = (int32_t)vertex;
    vertex += meshes[m].vertexCount; index += meshes[m].indexCount;
    free(meshes[m].vertices);
    free(meshes[m].indices);
  }
  const VkBufferCopy all = { picture * kTextures, 0, vertices + indices };
  vkCmdCopyBuffer(c, staging.buffer, g_geometry.buffer, 1, &all);
  CHECK(vkEndCommandBuffer(c));
  const VkSubmitInfo si = { .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &c };
  CHECK(vkQueueSubmit(g_queue, 1, &si, VK_NULL_HANDLE));
  CHECK(vkQueueWaitIdle(g_queue));
  vkDestroyBuffer(g_device, staging.buffer, NULL);
  vkFreeMemory(g_device, staging.memory, NULL);

  VkSampler sampler;
  const VkSamplerCreateInfo smi = { .sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO, .magFilter = VK_FILTER_LINEAR, .minFilter = VK_FILTER_LINEAR };
  CHECK(vkCreateSampler(g_device, &smi, NULL, &sampler));
  const VkDescriptorSetLayoutBinding b0[3] = { { 0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, VK_SHADER_STAGE_VERTEX_BIT, NULL }, { 1, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 1, VK_SHADER_STAGE_FRAGMENT_BIT, NULL }, { 2, VK_DESCRIPTOR_TYPE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, NULL } }, b1 = { 0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, 1, VK_SHADER_STAGE_VERTEX_BIT, NULL };
  const VkDescriptorSetLayoutCreateInfo l0 = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = 3, .pBindings = b0 }, l1 = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = 1, .pBindings = &b1 };
  VkDescriptorSetLayout layouts[2];
  CHECK(vkCreateDescriptorSetLayout(g_device, &l0, NULL, &layouts[0]));
  CHECK(vkCreateDescriptorSetLayout(g_device, &l1, NULL, &layouts[1]));
  const uint32_t sets = kFrames * (kTextures + 1);
  const VkDescriptorPoolSize sizes[4] = { { VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, sets }, { VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, sets }, { VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, sets }, { VK_DESCRIPTOR_TYPE_SAMPLER, sets } };
  const VkDescriptorPoolCreateInfo pi = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, .maxSets = sets, .poolSizeCount = 4, .pPoolSizes = sizes };
  VkDescriptorPool pool;
  CHECK(vkCreateDescriptorPool(g_device, &pi, NULL, &pool));
  for (int f = 0; f < kFrames; ++f) {
    if (!makeBuffer(&g_uniforms[f], kUniforms, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, 1) || !makeBuffer(&g_barVertices[f], kBarBytes, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, 1)) {
      return 0;
    }
    for (int t = 0; t <= kTextures; ++t) {
      VkDescriptorSet* const set = t < kTextures ? &g_sets[f][t] : &g_objects[f];
      const VkDescriptorSetAllocateInfo ai = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, .descriptorPool = pool, .descriptorSetCount = 1, .pSetLayouts = &layouts[t == kTextures] };
      CHECK(vkAllocateDescriptorSets(g_device, &ai, set));
      const VkDescriptorBufferInfo ub = { g_uniforms[f].buffer, 0, 80 };
      const VkDescriptorImageInfo im = { .imageView = t < kTextures ? views[t] : VK_NULL_HANDLE, .imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL }, sm = { .sampler = sampler };
      const VkWriteDescriptorSet w[3] = { { .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = *set, .descriptorCount = 1, .descriptorType = t < kTextures ? VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER : VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, .pBufferInfo = &ub },
        { .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = *set, .dstBinding = 1, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, .pImageInfo = &im }, { .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = *set, .dstBinding = 2, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_SAMPLER, .pImageInfo = &sm } };
      vkUpdateDescriptorSets(g_device, t < kTextures ? 3 : 1, w, 0, NULL);
    }
  }
  const VkPipelineLayoutCreateInfo p0 = { .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 2, .pSetLayouts = layouts }, p1 = { .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
  CHECK(vkCreatePipelineLayout(g_device, &p0, NULL, &g_sceneLayout));
  CHECK(vkCreatePipelineLayout(g_device, &p1, NULL, &g_barLayout));
  const VkShaderModule sv = module(kSceneVert, sizeof(kSceneVert)), sf = module(kSceneFrag, sizeof(kSceneFrag)), bv = module(kBarsVert, sizeof(kBarsVert)), bf = module(kBarsFrag, sizeof(kBarsFrag));
  return makePipeline(&g_solid, g_sceneLayout, sv, sf, 0, 0) && makePipeline(&g_glass, g_sceneLayout, sv, sf, 0, 1) && makePipeline(&g_bars, g_barLayout, bv, bf, 1, 1);
}

static int start(void* window) {
  if (!makeDevice(window)) {
    return 0;
  }
  const VkCommandPoolCreateInfo pi = { .sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, .flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT, .queueFamilyIndex = g_family };
  CHECK(vkCreateCommandPool(g_device, &pi, NULL, &g_pool));
  const VkCommandBufferAllocateInfo ai = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = g_pool, .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = kFrames };
  CHECK(vkAllocateCommandBuffers(g_device, &ai, g_commands));
  const VkSemaphoreCreateInfo si = { .sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO };
  const VkFenceCreateInfo fi = { .sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO, .flags = VK_FENCE_CREATE_SIGNALED_BIT };
  for (int i = 0; i < kMaxImages; ++i) {
    CHECK(vkCreateSemaphore(g_device, &si, NULL, &g_drawn[i]));
    if (i < kFrames) {
      CHECK(vkCreateSemaphore(g_device, &si, NULL, &g_acquired[i]));
      CHECK(vkCreateFence(g_device, &fi, NULL, &g_fences[i]));
    }
  }
  const VkAttachmentDescription attachments[2] = { { 0, g_format, VK_SAMPLE_COUNT_1_BIT, VK_ATTACHMENT_LOAD_OP_CLEAR, VK_ATTACHMENT_STORE_OP_STORE, VK_ATTACHMENT_LOAD_OP_DONT_CARE, VK_ATTACHMENT_STORE_OP_DONT_CARE, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR },
    { 0, VK_FORMAT_D16_UNORM, VK_SAMPLE_COUNT_1_BIT, VK_ATTACHMENT_LOAD_OP_CLEAR, VK_ATTACHMENT_STORE_OP_DONT_CARE, VK_ATTACHMENT_LOAD_OP_DONT_CARE, VK_ATTACHMENT_STORE_OP_DONT_CARE, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL } };
  const VkAttachmentReference color = { 0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL }, depth = { 1, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL };
  const VkSubpassDescription subpass = { .pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS, .colorAttachmentCount = 1, .pColorAttachments = &color, .pDepthStencilAttachment = &depth };
  const VkPipelineStageFlags both = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
  const VkSubpassDependency dependency = { VK_SUBPASS_EXTERNAL, 0, both, both, VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT, 0 };
  const VkRenderPassCreateInfo ri = { .sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO, .attachmentCount = 2, .pAttachments = attachments, .subpassCount = 1, .pSubpasses = &subpass, .dependencyCount = 1, .pDependencies = &dependency };
  CHECK(vkCreateRenderPass(g_device, &ri, NULL, &g_pass));
  return makeContent() && makeSwapchain();
}

static uint32_t packed(const float* c) {
  uint32_t out = 0;
  for (int k = 0; k < 4; ++k) {
    out |= (uint32_t)(c[k] * 255) << (8 * k);
  }
  return out;
}

static void frame(const Scene* s) {
  const uint32_t f = g_frame++ % kFrames;
  uint32_t image;
  if (!g_device || vkWaitForFences(g_device, 1, &g_fences[f], VK_TRUE, UINT64_MAX) != VK_SUCCESS) {
    return;
  }
  const VkResult got = vkAcquireNextImageKHR(g_device, g_swapchain, UINT64_MAX, g_acquired[f], VK_NULL_HANDLE, &image);
  if (got != VK_SUCCESS && got != VK_SUBOPTIMAL_KHR) {
    makeSwapchain();
    return;
  }
  vkResetFences(g_device, 1, &g_fences[f]);
  g_last = image;
  char* const u = g_uniforms[f].map;
  const float light[4] = { 0.42f, 0.78f, 0.46f, 0 };
  viewProjection(s, (float)g_width / (float)g_height, 1, (float*)u);
  memcpy(u + 64, light, 16);
  for (int i = 0; i < s->drawCount; ++i) {
    memcpy(u + kStep * (1 + i), s->draws[i].world, 64);
    memcpy(u + kStep * (1 + i) + 64, s->draws[i].color, 16);
  }
  struct { float x, y; uint32_t color; }* v = g_barVertices[f].map;
  for (int i = 0; i < s->barCount; ++i) {
    static const uint8_t corners[6][2] = { { 0, 0 }, { 1, 0 }, { 0, 1 }, { 1, 0 }, { 1, 1 }, { 0, 1 } };
    for (int k = 0; k < 6; ++k, ++v) {
      v->x = (corners[k][0] ? s->bars[i].x1 : s->bars[i].x0) * 2 - 1; v->y = (corners[k][1] ? s->bars[i].y1 : s->bars[i].y0) * 2 - 1; v->color = packed(s->bars[i].color);
    }
  }
  const VkCommandBuffer c = g_commands[f];
  const VkCommandBufferBeginInfo bi = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT };
  vkBeginCommandBuffer(c, &bi);
  const VkClearValue clear[2] = { { .color = { .float32 = { 0.55f, 0.75f, 0.92f, 1 } } }, { .depthStencil = { 1, 0 } } };
  const VkRenderPassBeginInfo pi = { .sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, .renderPass = g_pass, .framebuffer = g_framebuffers[image], .renderArea = { { 0, 0 }, { g_width, g_height } }, .clearValueCount = 2, .pClearValues = clear };
  vkCmdBeginRenderPass(c, &pi, VK_SUBPASS_CONTENTS_INLINE);
  const VkViewport view = { 0, 0, (float)g_width, (float)g_height, 0, 1 };
  const VkRect2D area = { { 0, 0 }, { g_width, g_height } };
  vkCmdSetViewport(c, 0, 1, &view);
  vkCmdSetScissor(c, 0, 1, &area);
  const VkDeviceSize zero = 0;
  vkCmdBindVertexBuffers(c, 0, 1, &g_geometry.buffer, &zero);
  vkCmdBindIndexBuffer(c, g_geometry.buffer, 4096 * sizeof(Vertex) * kMeshes, VK_INDEX_TYPE_UINT16);
  VkPipeline bound = VK_NULL_HANDLE;
  int texture = -1;
  for (int i = 0; i < s->drawCount; ++i) {
    const Draw* const d = &s->draws[i];
    const VkPipeline want = d->color[3] < 1 ? g_glass : g_solid;
    const uint32_t at = (uint32_t)(kStep * (1 + i));
    if (want != bound) {
      vkCmdBindPipeline(c, VK_PIPELINE_BIND_POINT_GRAPHICS, want);
      bound = want;
    }
    if (texture != d->texture) {
      vkCmdBindDescriptorSets(c, VK_PIPELINE_BIND_POINT_GRAPHICS, g_sceneLayout, 0, 1, &g_sets[f][d->texture], 0, NULL);
      texture = d->texture;
    }
    vkCmdBindDescriptorSets(c, VK_PIPELINE_BIND_POINT_GRAPHICS, g_sceneLayout, 1, 1, &g_objects[f], 1, &at);
    vkCmdDrawIndexed(c, g_meshes[d->mesh].indices, 1, g_meshes[d->mesh].first, g_meshes[d->mesh].base, 0);
  }
  vkCmdBindPipeline(c, VK_PIPELINE_BIND_POINT_GRAPHICS, g_bars);
  vkCmdBindVertexBuffers(c, 0, 1, &g_barVertices[f].buffer, &zero);
  vkCmdDraw(c, (uint32_t)s->barCount * 6, 1, 0, 0);
  vkCmdEndRenderPass(c);
  vkEndCommandBuffer(c);
  const VkPipelineStageFlags stage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
  const VkSubmitInfo si = { .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .waitSemaphoreCount = 1, .pWaitSemaphores = &g_acquired[f], .pWaitDstStageMask = &stage, .commandBufferCount = 1, .pCommandBuffers = &c, .signalSemaphoreCount = 1, .pSignalSemaphores = &g_drawn[image] };
  vkQueueSubmit(g_queue, 1, &si, g_fences[f]);
  const VkPresentInfoKHR present = { .sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR, .waitSemaphoreCount = 1, .pWaitSemaphores = &g_drawn[image], .swapchainCount = 1, .pSwapchains = &g_swapchain, .pImageIndices = &image };
  const VkResult shown = vkQueuePresentKHR(g_queue, &present);
  if (shown == VK_ERROR_OUT_OF_DATE_KHR) {
    makeSwapchain();
  }
}

static void stop(void) {
  if (g_device) {
    vkDeviceWaitIdle(g_device);
  }
}

static void size(int* width, int* height) {
  *width = (int)g_width; *height = (int)g_height;
}

// Saves what was shown last. For the tests on a PC.
static int shot(const char* path) {
  Buffer out;
  vkDeviceWaitIdle(g_device);
  if (!makeBuffer(&out, (VkDeviceSize)g_width * g_height * 4, VK_BUFFER_USAGE_TRANSFER_DST_BIT, 1)) {
    return 0;
  }
  uint32_t image = ~0u;
  for (int k = 0; k < 8 && image != g_last; ++k) {
    CHECK(vkAcquireNextImageKHR(g_device, g_swapchain, UINT64_MAX, g_acquired[0], VK_NULL_HANDLE, &image));
    const VkCommandBufferBeginInfo bi = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
    const VkCommandBuffer c = g_commands[0];
    CHECK(vkBeginCommandBuffer(c, &bi));
    if (image == g_last) {
      const VkBufferImageCopy r = { .imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 }, .imageExtent = { g_width, g_height, 1 } };
      turn(c, g_images[image], VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
      vkCmdCopyImageToBuffer(c, g_images[image], VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, out.buffer, 1, &r);
      turn(c, g_images[image], VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR);
    } else {
      turn(c, g_images[image], VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR);
    }
    CHECK(vkEndCommandBuffer(c));
    const VkPipelineStageFlags stage = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
    const VkSubmitInfo si = { .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .waitSemaphoreCount = 1, .pWaitSemaphores = &g_acquired[0], .pWaitDstStageMask = &stage, .commandBufferCount = 1, .pCommandBuffers = &c };
    CHECK(vkQueueSubmit(g_queue, 1, &si, VK_NULL_HANDLE));
    CHECK(vkQueueWaitIdle(g_queue));
    if (image != g_last) {
      const VkPresentInfoKHR present = { .sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR, .swapchainCount = 1, .pSwapchains = &g_swapchain, .pImageIndices = &image };
      CHECK(vkQueuePresentKHR(g_queue, &present));
    }
  }
  const uint8_t* const p = out.map;
  const int swap = g_format == VK_FORMAT_B8G8R8A8_UNORM;
  FILE* const file = fopen(path, "wb");
  if (!file) {
    return 0;
  }
  fprintf(file, "P6 %u %u 255\n", g_width, g_height);
  for (uint32_t i = 0; i < g_width * g_height; ++i) {
    const uint8_t rgb[3] = { p[i * 4 + (swap ? 2 : 0)], p[i * 4 + 1], p[i * 4 + (swap ? 0 : 2)] };
    fwrite(rgb, 1, 3, file);
  }
  return !fclose(file);
}

const Renderer kVulkan = { "VULKAN", start, frame, stop, size, shot };
