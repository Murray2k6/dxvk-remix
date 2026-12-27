// A small Vulkan game without a window: a floor, boxes and a display, with a depth buffer, a moving camera and memory that only the GPU can read.
// usage: vulkan_demo FRAMES OUT.ppm [SHOWN.ppm]     OUT is the last frame as the game drew it, SHOWN the same one after vkQueuePresentKHR
// REMIX_DEMO_ENGINE names the engine. REMIX_DEMO_REVERSED=1 has depths from 1 to 0, REMIX_DEMO_FLIPPED=1 a viewport upside down.
// REMIX_DEMO_IMAGE=1 draws scene and display into an image of its own and copies that to the screen. REMIX_DEMO_COMPUTE=1 bends one box in a
// compute shader, so that only the GPU knows its shape. REMIX_DEMO_CHAIN=1 keeps object, camera and lens apart.
#define _GNU_SOURCE
#include <dlfcn.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <vulkan/vulkan.h>

enum { W = 640, H = 360, kObjects = 5, kStep = 256 };
#define CHECK(x) do { const VkResult r_ = (x); if (r_ != VK_SUCCESS && r_ != VK_SUBOPTIMAL_KHR) { printf("%s:%d: %s returned %d\n", __FILE__, __LINE__, #x, r_); exit(1); } } while (0)

static const uint32_t kSceneVert[] = {
#include "demo_scene.vert.inc"
};
static const uint32_t kSceneFrag[] = {
#include "demo_scene.frag.inc"
};
static const uint32_t kHudVert[] = {
#include "demo_hud.vert.inc"
};
static const uint32_t kHudFrag[] = {
#include "demo_hud.frag.inc"
};

static const uint32_t kChainVert[] = {
#include "demo_chain.vert.inc"
};
static const uint32_t kBend[] = {
#include "demo_bend.comp.inc"
};

static VkPhysicalDevice g_gpu;
static VkDevice g_device;
static VkQueue g_queue;
static VkCommandPool g_pool;

typedef struct { float p[3], n[3], uv[2]; unsigned char c[4]; } Vertex;
typedef struct { VkBuffer buffer; VkDeviceMemory memory; void* map; } Buffer;

static uint32_t memoryType(uint32_t bits, VkMemoryPropertyFlags want, VkMemoryPropertyFlags not) {
  VkPhysicalDeviceMemoryProperties m;
  vkGetPhysicalDeviceMemoryProperties(g_gpu, &m);
  for (int pass = 0; pass < 2; ++pass) {
    for (uint32_t i = 0; i < m.memoryTypeCount; ++i) {
      if (bits >> i & 1 && (m.memoryTypes[i].propertyFlags & want) == want && (pass || !(m.memoryTypes[i].propertyFlags & not))) {
        return i;
      }
    }
  }
  exit(2);
}

static Buffer makeBuffer(VkDeviceSize size, VkBufferUsageFlags usage, int host) {
  Buffer b = { 0 };
  const VkBufferCreateInfo ci = { .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = size, .usage = usage };
  CHECK(vkCreateBuffer(g_device, &ci, NULL, &b.buffer));
  VkMemoryRequirements r;
  vkGetBufferMemoryRequirements(g_device, b.buffer, &r);
  const VkMemoryAllocateInfo ai = { .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = r.size,
    .memoryTypeIndex = memoryType(r.memoryTypeBits, host ? VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT : VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, host ? 0 : VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT) };
  CHECK(vkAllocateMemory(g_device, &ai, NULL, &b.memory));
  CHECK(vkBindBufferMemory(g_device, b.buffer, b.memory, 0));
  if (host) {
    CHECK(vkMapMemory(g_device, b.memory, 0, VK_WHOLE_SIZE, 0, &b.map));
  }
  return b;
}

static VkImage makeImage(uint32_t w, uint32_t h, VkFormat format, VkImageUsageFlags usage, VkImageAspectFlags aspect, VkImageView* view) {
  VkImage image;
  const VkImageCreateInfo ci = { .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D, .format = format, .extent = { w, h, 1 }, .mipLevels = 1, .arrayLayers = 1, .samples = VK_SAMPLE_COUNT_1_BIT, .usage = usage };
  CHECK(vkCreateImage(g_device, &ci, NULL, &image));
  VkMemoryRequirements r;
  vkGetImageMemoryRequirements(g_device, image, &r);
  const VkMemoryAllocateInfo ai = { .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = r.size, .memoryTypeIndex = memoryType(r.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, 0) };
  VkDeviceMemory memory;
  CHECK(vkAllocateMemory(g_device, &ai, NULL, &memory));
  CHECK(vkBindImageMemory(g_device, image, memory, 0));
  const VkImageViewCreateInfo vi = { .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = image, .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = format, .subresourceRange = { aspect, 0, 1, 0, 1 } };
  CHECK(vkCreateImageView(g_device, &vi, NULL, view));
  return image;
}

static VkCommandBuffer begin(void) {
  VkCommandBuffer c;
  const VkCommandBufferAllocateInfo ai = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = g_pool, .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1 };
  CHECK(vkAllocateCommandBuffers(g_device, &ai, &c));
  const VkCommandBufferBeginInfo bi = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT };
  CHECK(vkBeginCommandBuffer(c, &bi));
  return c;
}

static void finish(VkCommandBuffer c, VkSemaphore wait, VkSemaphore signal) {
  CHECK(vkEndCommandBuffer(c));
  const VkPipelineStageFlags stage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT;
  const VkSubmitInfo si = { .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .waitSemaphoreCount = wait != 0, .pWaitSemaphores = &wait, .pWaitDstStageMask = &stage, .commandBufferCount = 1, .pCommandBuffers = &c, .signalSemaphoreCount = signal != 0, .pSignalSemaphores = &signal };
  CHECK(vkQueueSubmit(g_queue, 1, &si, VK_NULL_HANDLE));
}

static void turn(VkCommandBuffer c, VkImage image, VkImageLayout from, VkImageLayout to) {
  const VkImageMemoryBarrier b = { .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT, .dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT, .oldLayout = from, .newLayout = to, .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .image = image, .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 } };
  vkCmdPipelineBarrier(c, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, NULL, 0, NULL, 1, &b);
}

static void copyOut(VkCommandBuffer c, VkImage image, VkBuffer to) {
  const VkBufferImageCopy r = { .imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 }, .imageExtent = { W, H, 1 } };
  turn(c, image, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
  vkCmdCopyImageToBuffer(c, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, to, 1, &r);
  turn(c, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR);
}

static void save(const char* path, const unsigned char* bgra) {
  FILE* const f = fopen(path, "wb");
  fprintf(f, "P6 %d %d 255\n", W, H);
  for (int i = 0; i < W * H; ++i) {
    fputc(bgra[i * 4 + 2], f);
    fputc(bgra[i * 4 + 1], f);
    fputc(bgra[i * 4], f);
  }
  fclose(f);
}

static void multiply(const float* a, const float* b, float* out) {      // out = a * b, columns first
  float r[16];
  for (int c = 0; c < 4; ++c) {
    for (int y = 0; y < 4; ++y) {
      r[c * 4 + y] = 0;
      for (int k = 0; k < 4; ++k) {
        r[c * 4 + y] += a[k * 4 + y] * b[c * 4 + k];
      }
    }
  }
  memcpy(out, r, sizeof(r));
}

static void rows(const float* m, float* out) {                         // the first three rows, one after the other
  for (int i = 0; i < 12; ++i) {
    out[i] = m[i % 4 * 4 + i / 4];
  }
}

static void camera(float t, int reversed, int flipped, int apart, float* out) {
  const float eye[3] = { 5.5f * sinf(t), 2.6f, 5.5f * cosf(t) }, back[3] = { eye[0] / 6.08f, eye[1] / 6.08f, eye[2] / 6.08f };
  const float len = sqrtf(back[0] * back[0] + back[2] * back[2]), right[3] = { back[2] / len, 0, -back[0] / len };
  const float up[3] = { back[1] * right[2] - back[2] * right[1], back[2] * right[0] - back[0] * right[2], back[0] * right[1] - back[1] * right[0] };
  float view[16] = { right[0], up[0], back[0], 0, right[1], up[1], back[1], 0, right[2], up[2], back[2], 0, 0, 0, 0, 1 };
  for (int k = 0; k < 3; ++k) {
    const float* const axis = k == 0 ? right : k == 1 ? up : back;
    view[12 + k] = -(axis[0] * eye[0] + axis[1] * eye[1] + axis[2] * eye[2]);
  }
  const float n = 0.1f, f = 100, s = 1 / tanf(0.5f), z = f / (n - f), w = n * f / (n - f);
  const float projection[16] = { s * H / W, 0, 0, 0, 0, flipped ? s : -s, 0, 0, 0, 0, reversed ? -1 - z : z, -1, 0, 0, reversed ? -w : w, 0 };
  if (apart) {
    memcpy(out, projection, sizeof(projection));
    rows(view, out + 16);
    return;
  }
  multiply(projection, view, out);
}

static VkShaderModule module(const uint32_t* words, size_t size) {
  VkShaderModule m;
  const VkShaderModuleCreateInfo ci = { .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = size, .pCode = words };
  CHECK(vkCreateShaderModule(g_device, &ci, NULL, &m));
  return m;
}

static VkPipeline pipeline(VkRenderPass pass, VkPipelineLayout layout, VkShaderModule vert, VkShaderModule frag, int hud, int reversed, int flipped) {
  const VkPipelineShaderStageCreateInfo stages[2] = { { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_VERTEX_BIT, .module = vert, .pName = "main" }, { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = frag, .pName = "main" } };
  const VkVertexInputBindingDescription binding = { 0, hud ? 8 : sizeof(Vertex), VK_VERTEX_INPUT_RATE_VERTEX };
  const VkVertexInputAttributeDescription scene[4] = { { 0, 0, VK_FORMAT_R32G32B32_SFLOAT, 0 }, { 1, 0, VK_FORMAT_R32G32B32_SFLOAT, 12 }, { 2, 0, VK_FORMAT_R32G32_SFLOAT, 24 }, { 3, 0, VK_FORMAT_R8G8B8A8_UNORM, 32 } }, corner = { 0, 0, VK_FORMAT_R32G32_SFLOAT, 0 };
  const VkPipelineVertexInputStateCreateInfo vi = { .sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO, .vertexBindingDescriptionCount = 1, .pVertexBindingDescriptions = &binding, .vertexAttributeDescriptionCount = hud ? 1 : 4, .pVertexAttributeDescriptions = hud ? &corner : scene };
  const VkPipelineInputAssemblyStateCreateInfo ia = { .sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO, .topology = hud ? VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP : VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST };
  const VkPipelineViewportStateCreateInfo vp = { .sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO, .viewportCount = 1, .scissorCount = 1 };
  const VkPipelineRasterizationStateCreateInfo rs = { .sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO, .cullMode = hud ? VK_CULL_MODE_NONE : VK_CULL_MODE_BACK_BIT, .frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE, .lineWidth = 1 };
  const VkPipelineMultisampleStateCreateInfo ms = { .sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO, .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT };
  const VkPipelineDepthStencilStateCreateInfo ds = { .sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO, .depthTestEnable = !hud, .depthWriteEnable = !hud, .depthCompareOp = reversed ? VK_COMPARE_OP_GREATER_OR_EQUAL : VK_COMPARE_OP_LESS_OR_EQUAL };
  const VkPipelineColorBlendAttachmentState blend = { hud, VK_BLEND_FACTOR_SRC_ALPHA, VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA, VK_BLEND_OP_ADD, VK_BLEND_FACTOR_ONE, VK_BLEND_FACTOR_ZERO, VK_BLEND_OP_ADD, 15 };
  const VkPipelineColorBlendStateCreateInfo cb = { .sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO, .attachmentCount = 1, .pAttachments = &blend };
  const VkDynamicState dynamic[] = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR };
  const VkPipelineDynamicStateCreateInfo dy = { .sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO, .dynamicStateCount = 2, .pDynamicStates = dynamic };
  const VkGraphicsPipelineCreateInfo gi = { .sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, .stageCount = 2, .pStages = stages, .pVertexInputState = &vi, .pInputAssemblyState = &ia, .pViewportState = &vp, .pRasterizationState = &rs, .pMultisampleState = &ms, .pDepthStencilState = &ds, .pColorBlendState = &cb, .pDynamicState = &dy, .layout = layout, .renderPass = pass };
  VkPipeline p;
  (void)flipped;
  CHECK(vkCreateGraphicsPipelines(g_device, VK_NULL_HANDLE, 1, &gi, NULL, &p));
  return p;
}

// With REMIX_TEST_VULKAN, the wrapper is loaded only now, when the game has begun with Vulkan already.
static void wrapperArrives(const char* after) {
  const char* const when = getenv("REMIX_TEST_VULKAN");
  void (*load)(void) = NULL;
  if (when && !strcmp(when, after)) {
    *(void**)&load = dlsym(RTLD_DEFAULT, "remix_test_load");
  }
  if (load) {
    load();
  }
}

int main(int argc, char** argv) {
  const int frames = argc > 1 ? atoi(argv[1]) : 60, reversed = getenv("REMIX_DEMO_REVERSED") != NULL, flipped = getenv("REMIX_DEMO_FLIPPED") != NULL, own = getenv("REMIX_DEMO_IMAGE") != NULL, bend = getenv("REMIX_DEMO_COMPUTE") != NULL, chain = getenv("REMIX_DEMO_CHAIN") != NULL;
  const char* const pace = getenv("REMIX_DEMO_PACE");
  const VkApplicationInfo app = { .sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .pApplicationName = "demo", .pEngineName = getenv("REMIX_DEMO_ENGINE") ? getenv("REMIX_DEMO_ENGINE") : "DemoEngine", .apiVersion = VK_API_VERSION_1_1 };
  const char* const instanceExtensions[] = { "VK_KHR_surface", "VK_EXT_headless_surface" };
  const VkInstanceCreateInfo ii = { .sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, .pApplicationInfo = &app, .enabledExtensionCount = 2, .ppEnabledExtensionNames = instanceExtensions };
  VkInstance instance;
  CHECK(vkCreateInstance(&ii, NULL, &instance));
  wrapperArrives("instance");
  uint32_t n = 1;
  if (vkEnumeratePhysicalDevices(instance, &n, &g_gpu) < 0 || !n) {
    return puts("no GPU"), 1;
  }
  const PFN_vkCreateHeadlessSurfaceEXT createSurface = (PFN_vkCreateHeadlessSurfaceEXT)vkGetInstanceProcAddr(instance, "vkCreateHeadlessSurfaceEXT");
  const VkHeadlessSurfaceCreateInfoEXT hi = { .sType = VK_STRUCTURE_TYPE_HEADLESS_SURFACE_CREATE_INFO_EXT };
  VkSurfaceKHR surface;
  CHECK(createSurface(instance, &hi, NULL, &surface));
  const float priority = 1;
  const VkDeviceQueueCreateInfo qi = { .sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueCount = 1, .pQueuePriorities = &priority };
  const char* const swapchainExtension = "VK_KHR_swapchain";
  const VkDeviceCreateInfo di = { .sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .queueCreateInfoCount = 1, .pQueueCreateInfos = &qi, .enabledExtensionCount = 1, .ppEnabledExtensionNames = &swapchainExtension };
  CHECK(vkCreateDevice(g_gpu, &di, NULL, &g_device));
  wrapperArrives("device");
  vkGetDeviceQueue(g_device, 0, 0, &g_queue);
  const VkCommandPoolCreateInfo pi = { .sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO };
  CHECK(vkCreateCommandPool(g_device, &pi, NULL, &g_pool));

  VkBool32 presents;
  CHECK(vkGetPhysicalDeviceSurfaceSupportKHR(g_gpu, 0, surface, &presents));
  VkSurfaceCapabilitiesKHR caps;
  CHECK(vkGetPhysicalDeviceSurfaceCapabilitiesKHR(g_gpu, surface, &caps));
  const VkSwapchainCreateInfoKHR sci = { .sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR, .surface = surface, .minImageCount = caps.minImageCount < 3 ? 3 : caps.minImageCount, .imageFormat = VK_FORMAT_B8G8R8A8_UNORM, .imageColorSpace = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR, .imageExtent = { W, H }, .imageArrayLayers = 1, .imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, .preTransform = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR, .compositeAlpha = caps.supportedCompositeAlpha & -caps.supportedCompositeAlpha, .presentMode = VK_PRESENT_MODE_FIFO_KHR, .clipped = VK_TRUE };
  VkSwapchainKHR swapchain;
  CHECK(vkCreateSwapchainKHR(g_device, &sci, NULL, &swapchain));
  VkImage images[8];
  uint32_t imageCount = 8;
  CHECK(vkGetSwapchainImagesKHR(g_device, swapchain, &imageCount, images));

  VkImageView depthView;
  makeImage(W, H, VK_FORMAT_D32_SFLOAT, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT, VK_IMAGE_ASPECT_DEPTH_BIT, &depthView);
  const VkAttachmentDescription attachments[2] = { { 0, VK_FORMAT_B8G8R8A8_UNORM, VK_SAMPLE_COUNT_1_BIT, VK_ATTACHMENT_LOAD_OP_CLEAR, VK_ATTACHMENT_STORE_OP_STORE, VK_ATTACHMENT_LOAD_OP_DONT_CARE, VK_ATTACHMENT_STORE_OP_DONT_CARE, VK_IMAGE_LAYOUT_UNDEFINED, own ? VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL : VK_IMAGE_LAYOUT_PRESENT_SRC_KHR },
    { 0, VK_FORMAT_D32_SFLOAT, VK_SAMPLE_COUNT_1_BIT, VK_ATTACHMENT_LOAD_OP_CLEAR, VK_ATTACHMENT_STORE_OP_DONT_CARE, VK_ATTACHMENT_LOAD_OP_DONT_CARE, VK_ATTACHMENT_STORE_OP_DONT_CARE, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL } };
  const VkAttachmentReference color = { 0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL }, depth = { 1, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL };
  const VkSubpassDescription subpass = { .pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS, .colorAttachmentCount = 1, .pColorAttachments = &color, .pDepthStencilAttachment = &depth };
  const VkPipelineStageFlags both = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
  const VkSubpassDependency dependency = { VK_SUBPASS_EXTERNAL, 0, both, both, VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT, 0 };
  const VkRenderPassCreateInfo rpi = { .sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO, .attachmentCount = 2, .pAttachments = attachments, .subpassCount = 1, .pSubpasses = &subpass, .dependencyCount = 1, .pDependencies = &dependency };
  VkRenderPass pass;
  CHECK(vkCreateRenderPass(g_device, &rpi, NULL, &pass));
  VkFramebuffer framebuffers[8];
  VkImageView ownView = VK_NULL_HANDLE;
  const VkImage ownImage = own ? makeImage(W, H, VK_FORMAT_B8G8R8A8_UNORM, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT, VK_IMAGE_ASPECT_COLOR_BIT, &ownView) : VK_NULL_HANDLE;
  for (uint32_t i = 0; i < imageCount; ++i) {
    VkImageView views[2] = { VK_NULL_HANDLE, depthView };
    const VkImageViewCreateInfo vi = { .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = images[i], .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = VK_FORMAT_B8G8R8A8_UNORM, .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 } };
    CHECK(vkCreateImageView(g_device, &vi, NULL, &views[0]));
    views[0] = own ? ownView : views[0];
    const VkFramebufferCreateInfo fi = { .sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, .renderPass = pass, .attachmentCount = 2, .pAttachments = views, .width = W, .height = H, .layers = 1 };
    CHECK(vkCreateFramebuffer(g_device, &fi, NULL, &framebuffers[i]));
  }

  // One box, the floor as another one, and the corners of the display's bars.
  Vertex box[24];
  uint16_t indices[36];
  for (int f = 0; f < 6; ++f) {
    const int axis = f / 2, u = (axis + 1) % 3, v = (axis + 2) % 3;
    const float side = f & 1 ? 1.0f : -1.0f;
    for (int k = 0; k < 4; ++k) {
      Vertex* const x = &box[f * 4 + k];
      const float a = k & 1 ? 1.0f : -1.0f, b = k & 2 ? 1.0f : -1.0f;
      memset(x, 0, sizeof(*x));
      x->p[axis] = side; x->p[u] = a * side; x->p[v] = b; x->n[axis] = side; x->uv[0] = (a + 1) / 2; x->uv[1] = (b + 1) / 2;
      memset(x->c, 255, 4);
    }
    const uint16_t q[6] = { 0, 1, 3, 0, 3, 2 };
    for (int k = 0; k < 6; ++k) {
      indices[f * 6 + k] = (uint16_t)(f * 4 + q[k]);
    }
  }
  const float corners[8] = { 0, 0, 1, 0, 0, 1, 1, 1 };
  unsigned char pixels[64 * 64 * 4];
  for (int i = 0; i < 64 * 64; ++i) {
    const int light = ((i % 64) / 8 + i / 64 / 8) & 1;
    pixels[i * 4] = light ? 250 : 60; pixels[i * 4 + 1] = light ? 240 : 90; pixels[i * 4 + 2] = light ? 220 : 160; pixels[i * 4 + 3] = 255;
  }
  Buffer staging = makeBuffer(1 << 16, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, 1);
  Buffer geometry = makeBuffer(1 << 13, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, 0);
  Buffer bent = makeBuffer(sizeof(Vertex) * 24, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, 0);
  Buffer uniforms = makeBuffer(kStep * 3 * (1 + kObjects), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, 1);
  Buffer out = makeBuffer(W * H * 4, VK_BUFFER_USAGE_TRANSFER_DST_BIT, 1);
  VkImageView pictureView;
  const VkImage picture = makeImage(64, 64, VK_FORMAT_R8G8B8A8_UNORM, VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, VK_IMAGE_ASPECT_COLOR_BIT, &pictureView);
  memcpy(staging.map, pixels, sizeof(pixels));
  memcpy((char*)staging.map + 32768, box, sizeof(box));
  memcpy((char*)staging.map + 36864, indices, sizeof(indices));
  memcpy((char*)staging.map + 37888, corners, sizeof(corners));
  {
    const VkCommandBuffer c = begin();
    const VkBufferImageCopy r = { .imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 }, .imageExtent = { 64, 64, 1 } };
    const VkBufferCopy g = { 32768, 0, 8192 };
    turn(c, picture, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    vkCmdCopyBufferToImage(c, staging.buffer, picture, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &r);
    turn(c, picture, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    vkCmdCopyBuffer(c, staging.buffer, geometry.buffer, 1, &g);
    finish(c, VK_NULL_HANDLE, VK_NULL_HANDLE);
    CHECK(vkQueueWaitIdle(g_queue));
  }

  const VkSamplerCreateInfo smi = { .sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO, .magFilter = VK_FILTER_NEAREST, .minFilter = VK_FILTER_LINEAR, .maxLod = 1 };
  VkSampler sampler;
  CHECK(vkCreateSampler(g_device, &smi, NULL, &sampler));
  const VkDescriptorSetLayoutBinding b0[3] = { { 0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, VK_SHADER_STAGE_VERTEX_BIT, NULL }, { 1, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 1, VK_SHADER_STAGE_FRAGMENT_BIT, NULL }, { 2, VK_DESCRIPTOR_TYPE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, NULL } }, b1 = { 0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, 1, VK_SHADER_STAGE_VERTEX_BIT, NULL };
  const VkDescriptorSetLayoutCreateInfo l0 = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = 3, .pBindings = b0 }, l1 = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = 1, .pBindings = &b1 };
  VkDescriptorSetLayout setLayouts[2];
  CHECK(vkCreateDescriptorSetLayout(g_device, &l0, NULL, &setLayouts[0]));
  CHECK(vkCreateDescriptorSetLayout(g_device, &l1, NULL, &setLayouts[1]));
  const VkDescriptorPoolSize sizes[4] = { { VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 3 }, { VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, 1 }, { VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 3 }, { VK_DESCRIPTOR_TYPE_SAMPLER, 3 } };
  const VkDescriptorPoolCreateInfo dpi = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, .maxSets = 4, .poolSizeCount = 4, .pPoolSizes = sizes };
  VkDescriptorPool descriptors;
  CHECK(vkCreateDescriptorPool(g_device, &dpi, NULL, &descriptors));
  const VkDescriptorSetLayout wanted[4] = { setLayouts[0], setLayouts[0], setLayouts[0], setLayouts[1] };
  const VkDescriptorSetAllocateInfo dai = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, .descriptorPool = descriptors, .descriptorSetCount = 4, .pSetLayouts = wanted };
  VkDescriptorSet sets[4];
  CHECK(vkAllocateDescriptorSets(g_device, &dai, sets));
  for (int i = 0; i < 4; ++i) {
    const VkDescriptorBufferInfo bi = { uniforms.buffer, i < 3 ? (VkDeviceSize)(kStep * (1 + kObjects) * i) : 0, 128 };
    const VkDescriptorImageInfo im = { .imageView = pictureView, .imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL }, sm = { .sampler = sampler };
    const VkWriteDescriptorSet w[3] = { { .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = sets[i], .descriptorCount = 1, .descriptorType = i < 3 ? VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER : VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, .pBufferInfo = &bi },
      { .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = sets[i], .dstBinding = 1, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, .pImageInfo = &im }, { .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = sets[i], .dstBinding = 2, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_SAMPLER, .pImageInfo = &sm } };
    vkUpdateDescriptorSets(g_device, i < 3 ? 3 : 1, w, 0, NULL);
  }
  const VkPipelineLayoutCreateInfo pl0 = { .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 2, .pSetLayouts = setLayouts };
  const VkPushConstantRange push = { VK_SHADER_STAGE_VERTEX_BIT, 0, 32 };
  const VkPipelineLayoutCreateInfo pl1 = { .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .pushConstantRangeCount = 1, .pPushConstantRanges = &push };
  VkPipelineLayout sceneLayout, hudLayout;
  CHECK(vkCreatePipelineLayout(g_device, &pl0, NULL, &sceneLayout));
  CHECK(vkCreatePipelineLayout(g_device, &pl1, NULL, &hudLayout));
  const VkPipeline scene = pipeline(pass, sceneLayout, module(chain ? kChainVert : kSceneVert, chain ? sizeof(kChainVert) : sizeof(kSceneVert)), module(kSceneFrag, sizeof(kSceneFrag)), 0, reversed, flipped), hud = pipeline(pass, hudLayout, module(kHudVert, sizeof(kHudVert)), module(kHudFrag, sizeof(kHudFrag)), 1, reversed, flipped);
  const VkDescriptorSetLayoutBinding cb[2] = { { 0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL }, { 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL } };
  const VkDescriptorSetLayoutCreateInfo cl = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = 2, .pBindings = cb };
  VkDescriptorSetLayout bendSetLayout;
  CHECK(vkCreateDescriptorSetLayout(g_device, &cl, NULL, &bendSetLayout));
  const VkDescriptorPoolSize cs = { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 2 };
  const VkDescriptorPoolCreateInfo cp = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, .maxSets = 1, .poolSizeCount = 1, .pPoolSizes = &cs };
  VkDescriptorPool bendPool;
  CHECK(vkCreateDescriptorPool(g_device, &cp, NULL, &bendPool));
  const VkDescriptorSetAllocateInfo ca = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, .descriptorPool = bendPool, .descriptorSetCount = 1, .pSetLayouts = &bendSetLayout };
  VkDescriptorSet bendSet;
  CHECK(vkAllocateDescriptorSets(g_device, &ca, &bendSet));
  const VkDescriptorBufferInfo cf[2] = { { geometry.buffer, 0, sizeof(Vertex) * 24 }, { bent.buffer, 0, VK_WHOLE_SIZE } };
  const VkWriteDescriptorSet cw = { .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = bendSet, .descriptorCount = 2, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .pBufferInfo = cf };
  vkUpdateDescriptorSets(g_device, 1, &cw, 0, NULL);
  const VkPushConstantRange cr = { VK_SHADER_STAGE_COMPUTE_BIT, 0, 4 };
  const VkPipelineLayoutCreateInfo ct = { .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1, .pSetLayouts = &bendSetLayout, .pushConstantRangeCount = 1, .pPushConstantRanges = &cr };
  VkPipelineLayout bendLayout;
  CHECK(vkCreatePipelineLayout(g_device, &ct, NULL, &bendLayout));
  const VkComputePipelineCreateInfo cc = { .sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO, .stage = { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_COMPUTE_BIT, .module = module(kBend, sizeof(kBend)), .pName = "main" }, .layout = bendLayout };
  VkPipeline bending;
  CHECK(vkCreateComputePipelines(g_device, VK_NULL_HANDLE, 1, &cc, NULL, &bending));
  VkSemaphore acquired[8], drawn[8];
  const VkSemaphoreCreateInfo semi = { .sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO };
  for (int i = 0; i < 8; ++i) {
    CHECK(vkCreateSemaphore(g_device, &semi, NULL, &acquired[i]));
    CHECK(vkCreateSemaphore(g_device, &semi, NULL, &drawn[i]));
  }

  uint32_t image = 0;
  for (int frame = 0; frame < frames; ++frame) {
    CHECK(vkAcquireNextImageKHR(g_device, swapchain, UINT64_MAX, acquired[frame % 8], VK_NULL_HANDLE, &image));
    const int slot = frame % 3;
    char* const u = (char*)uniforms.map + kStep * (1 + kObjects) * slot;
    const float light[4] = { 0.48f, 0.8f, 0.36f, 0 };
    camera(0.6f + 0.002f * (float)frame, reversed, flipped, chain, (float*)u);
    memcpy(u + (chain ? 112 : 64), light, 16);
    static const float place[kObjects][8] = { { 0, -1.5f, 0, 6, 0.5f, 6, 1, 1 }, { -2.2f, 0, 0.4f, 1, 1, 1, 1, 0 }, { 0.6f, -0.3f, -1.4f, 0.7f, 0.7f, 0.7f, 0, 1 }, { 1.8f, -0.4f, 1.2f, 0.6f, 0.6f, 0.6f, 0.4f, 0.6f }, { 0, 0.9f, 0, 0.35f, 0.35f, 0.35f, 1, 0.5f } };
    for (int o = 0; o < kObjects; ++o) {
      const float a = o == 4 ? 0.03f * (float)frame : 0.5f * (float)o, s = sinf(a), k = cosf(a);
      const float* const q = place[o];
      const float world[20] = { q[3] * k, 0, -q[3] * s, 0, 0, q[4], 0, 0, q[5] * s, 0, q[5] * k, 0, q[0], q[1], q[2], 1, q[6], q[7], o ? 0.3f : 1, 1 };
      memcpy(u + kStep * (1 + o), world, sizeof(world));
      if (chain) {
        rows(world, (float*)(u + kStep * (1 + o)));
        memcpy(u + kStep * (1 + o) + 48, world + 16, 16);
      }
    }
    const VkCommandBuffer c = begin();
    const VkClearValue clear[2] = { { .color = { .float32 = { 0.2f, 0.3f, 0.5f, 1 } } }, { .depthStencil = { reversed ? 0.0f : 1.0f, 0 } } };
    const VkRenderPassBeginInfo bi = { .sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, .renderPass = pass, .framebuffer = framebuffers[image], .renderArea = { { 0, 0 }, { W, H } }, .clearValueCount = 2, .pClearValues = clear };
    if (bend) {
      const float time = 1;
      const VkMemoryBarrier made = { .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT, .dstAccessMask = VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT };
      vkCmdBindPipeline(c, VK_PIPELINE_BIND_POINT_COMPUTE, bending);
      vkCmdBindDescriptorSets(c, VK_PIPELINE_BIND_POINT_COMPUTE, bendLayout, 0, 1, &bendSet, 0, NULL);
      vkCmdPushConstants(c, bendLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0, 4, &time);
      vkCmdDispatch(c, 1, 1, 1);
      vkCmdPipelineBarrier(c, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_VERTEX_INPUT_BIT, 0, 1, &made, 0, NULL, 0, NULL);
    }
    vkCmdBeginRenderPass(c, &bi, VK_SUBPASS_CONTENTS_INLINE);
    const VkViewport view = { 0, flipped ? H : 0, W, flipped ? -H : H, 0, 1 };
    const VkRect2D all = { { 0, 0 }, { W, H } };
    vkCmdSetViewport(c, 0, 1, &view);
    vkCmdSetScissor(c, 0, 1, &all);
    const VkDeviceSize zero = 0, cornersAt = 37888 - 32768;
    vkCmdBindPipeline(c, VK_PIPELINE_BIND_POINT_GRAPHICS, scene);
    vkCmdBindVertexBuffers(c, 0, 1, &geometry.buffer, &zero);
    vkCmdBindIndexBuffer(c, geometry.buffer, 4096, VK_INDEX_TYPE_UINT16);
    vkCmdBindDescriptorSets(c, VK_PIPELINE_BIND_POINT_GRAPHICS, sceneLayout, 0, 1, &sets[slot], 0, NULL);
    for (int o = 0; o < kObjects; ++o) {
      const uint32_t at = (uint32_t)(kStep * ((1 + kObjects) * slot + 1 + o));
      vkCmdBindDescriptorSets(c, VK_PIPELINE_BIND_POINT_GRAPHICS, sceneLayout, 1, 1, &sets[3], 1, &at);
      vkCmdBindVertexBuffers(c, 0, 1, bend && o == 1 ? &bent.buffer : &geometry.buffer, &zero);
      vkCmdDrawIndexed(c, 36, 1, 0, 0, 0);
    }
    // The display: a bar and a part of it. The second one needs the state that the first left behind.
    const VkViewport upright = { 0, 0, W, H, 0, 1 };
    const float bar[2][8] = { { -0.95f, -0.92f, -0.35f, -0.82f, 0.2f, 0.22f, 0.3f, 1 }, { -0.94f, -0.905f, -0.54f, -0.835f, 0.9f, 0.1f, 0.1f, 1 } };
    vkCmdBindPipeline(c, VK_PIPELINE_BIND_POINT_GRAPHICS, hud);
    vkCmdSetViewport(c, 0, 1, &upright);
    vkCmdBindVertexBuffers(c, 0, 1, &geometry.buffer, &cornersAt);
    for (int k = 0; k < 2; ++k) {
      vkCmdPushConstants(c, hudLayout, VK_SHADER_STAGE_VERTEX_BIT, 0, 32, bar[k]);
      vkCmdDraw(c, 4, 1, 0, 0);
    }
    vkCmdEndRenderPass(c);
    if (own) {
      const VkImageCopy r = { .srcSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 }, .dstSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 }, .extent = { W, H, 1 } };
      const VkMemoryBarrier made = { .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, .dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT };
      vkCmdPipelineBarrier(c, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &made, 0, NULL, 0, NULL);
      turn(c, images[image], VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
      vkCmdCopyImage(c, ownImage, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, images[image], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &r);
      turn(c, images[image], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR);
    }
    copyOut(c, images[image], out.buffer);
    finish(c, acquired[frame % 8], drawn[image]);
    if (frame == frames - 1 && argc > 2) {
      CHECK(vkQueueWaitIdle(g_queue));
      save(argv[2], out.map);
    }
    const VkPresentInfoKHR present = { .sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR, .waitSemaphoreCount = 1, .pWaitSemaphores = &drawn[image], .swapchainCount = 1, .pSwapchains = &swapchain, .pImageIndices = &image };
    CHECK(vkQueuePresentKHR(g_queue, &present));
    CHECK(vkQueueWaitIdle(g_queue));
    if (pace) {
      usleep((useconds_t)atoi(pace) * 1000);
    }
  }
  // What was shown last comes back when the same image is handed out again.
  for (uint32_t last = image, k = 0; argc > 3 && k < 8; ++k) {
    CHECK(vkAcquireNextImageKHR(g_device, swapchain, UINT64_MAX, acquired[(frames + (int)k) % 8], VK_NULL_HANDLE, &image));
    const VkCommandBuffer c = begin();
    if (image == last) {
      copyOut(c, images[image], out.buffer);
    } else {
      turn(c, images[image], VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR);
    }
    finish(c, acquired[(frames + (int)k) % 8], VK_NULL_HANDLE);
    CHECK(vkQueueWaitIdle(g_queue));
    if (image == last) {
      save(argv[3], out.map);
      break;
    }
    const VkPresentInfoKHR present = { .sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR, .swapchainCount = 1, .pSwapchains = &swapchain, .pImageIndices = &image };
    CHECK(vkQueuePresentKHR(g_queue, &present));
  }
  CHECK(vkDeviceWaitIdle(g_device));
  printf("%d frames\n", frames);
  fflush(stdout);
  _exit(0);
}
