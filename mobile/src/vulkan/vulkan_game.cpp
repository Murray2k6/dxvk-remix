// Vulkan games. The commands that a game records are written down here, and when it sends them to the GPU, every draw goes to the code that
// reads OpenGL ES games (src/layer/mirror.h). The traced picture is drawn in the game's own render pass, after its scene and below its
// display. See docs/Vulkan.md.
#include "vulkan_game.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>
#include <GLES3/gl32.h>
#include <GLES2/gl2ext.h>
#include "remix_mobile.h"
#include "pacing.h"

#include "mirror.h"
#include "spirv_text.h"

#define XXH_INLINE_ALL
#include "../../../src/util/xxHash/xxhash.h"

namespace rpm { void logf(const char* fmt, ...) __attribute__((format(printf, 1, 2))); int upscalerOfPicture(); }

namespace {

using rpm::logf;
namespace mirror = rpm::mirror;

const uint32_t kOverlayVert[] = {
#include "overlay.vert.inc"
};
const uint32_t kOverlayFrag[] = {
#include "overlay.frag.inc"
};

#define RPM_NEXT(X) X(AllocateMemory) X(FreeMemory) X(MapMemory) X(UnmapMemory) X(CreateBuffer) X(DestroyBuffer) X(BindBufferMemory) X(GetBufferMemoryRequirements) \
  X(CreateImage) X(DestroyImage) X(CreateImageView) X(DestroyImageView) X(CreateSampler) X(DestroySampler) X(CreateShaderModule) X(DestroyShaderModule) \
  X(CreateDescriptorSetLayout) X(DestroyDescriptorSetLayout) X(CreatePipelineLayout) X(DestroyPipelineLayout) X(CreateDescriptorPool) X(DestroyDescriptorPool) X(AllocateDescriptorSets) X(UpdateDescriptorSets) \
  X(CreateRenderPass) X(DestroyRenderPass) X(CreateFramebuffer) X(DestroyFramebuffer) X(CreateGraphicsPipelines) X(DestroyPipeline) \
  X(CreateCommandPool) X(DestroyCommandPool) X(AllocateCommandBuffers) X(FreeCommandBuffers) X(BeginCommandBuffer) X(EndCommandBuffer) \
  X(CreateFence) X(DestroyFence) X(WaitForFences) X(ResetFences) X(CreateSemaphore) X(DestroySemaphore) X(DeviceWaitIdle) \
  X(QueueSubmit) X(GetDeviceQueue) X(CmdBindPipeline) X(CmdBindDescriptorSets) X(CmdBindVertexBuffers) X(CmdBindIndexBuffer) X(CmdPushConstants) X(CmdSetViewport) X(CmdSetScissor) \
  X(CmdSetLineWidth) X(CmdSetDepthBias) X(CmdSetBlendConstants) X(CmdSetDepthBounds) X(CmdSetStencilCompareMask) X(CmdSetStencilWriteMask) X(CmdSetStencilReference) \
  X(CmdDraw) X(CmdDrawIndexed) X(CmdDrawIndirect) X(CmdDrawIndexedIndirect) X(CmdBeginRenderPass) X(CmdNextSubpass) X(CmdEndRenderPass) X(CmdCopyBuffer) X(CmdUpdateBuffer) X(CmdCopyBufferToImage) X(CmdClearAttachments) X(CmdExecuteCommands) X(CmdPipelineBarrier)
// Missing on some devices. The names of the extensions stand for those of later versions too.
#define RPM_LATER(X) X(GetDeviceQueue2, ) X(QueueSubmit2, KHR) X(BindBufferMemory2, KHR) X(CreateRenderPass2, KHR) X(CmdBeginRenderPass2, KHR) X(CmdNextSubpass2, KHR) X(CmdEndRenderPass2, KHR) X(CmdBeginRendering, KHR) X(CmdEndRendering, KHR) \
  X(CmdCopyBuffer2, KHR) X(CmdCopyBufferToImage2, KHR) X(CreateDescriptorUpdateTemplate, KHR) X(DestroyDescriptorUpdateTemplate, KHR) X(UpdateDescriptorSetWithTemplate, KHR) X(CmdBindVertexBuffers2, EXT)
#define RPM_SWAPCHAIN(X) X(CreateSwapchainKHR) X(DestroySwapchainKHR) X(GetSwapchainImagesKHR) X(QueuePresentKHR)

struct Next {
#define X(name) PFN_vk##name name = nullptr;
  RPM_NEXT(X) RPM_SWAPCHAIN(X)
#undef X
#define X(name, vendor) PFN_vk##name##vendor name = nullptr;
  RPM_LATER(X)
#undef X
};

// ---------------------------------------------------------------- what the game made

struct Memory { VkDeviceSize size = 0; uint32_t type = 0; uint8_t* map = nullptr; };
struct Buffer { uint64_t serial = 0; VkDeviceSize size = 0; VkBufferUsageFlags usage = 0; VkDeviceMemory memory = VK_NULL_HANDLE; VkDeviceSize offset = 0; std::vector<uint8_t> copy; uint32_t written = 0; bool readBack = false; uint64_t wantedAt = 0; };   // readBack: the GPU fills it, and it can be copied out
struct Image { uint64_t serial = 0; VkFormat format = VK_FORMAT_UNDEFINED; uint32_t width = 0, height = 0, layers = 1; bool screen = false, plain = false; uint32_t texture = 0; bool failed = false, target = false; };
struct View { VkImage image = VK_NULL_HANDLE; VkFormat format = VK_FORMAT_UNDEFINED; };
struct Sampler { bool nearest = false, clampU = false, clampV = false; };
struct SetLayout { struct Binding { VkDescriptorType type; uint32_t count; std::vector<VkSampler> fixed; }; std::map<uint32_t, Binding> bindings; };
struct Descriptor { VkBuffer buffer = VK_NULL_HANDLE; VkDeviceSize offset = 0, range = 0; VkImageView view = VK_NULL_HANDLE; VkSampler sampler = VK_NULL_HANDLE; };
struct Set { std::shared_ptr<SetLayout> layout; std::map<uint32_t, std::vector<Descriptor>> bindings; };
struct Layout { std::vector<std::shared_ptr<SetLayout>> sets; };
struct Subpass { std::vector<uint32_t> colors; };
struct RenderPass { std::vector<Subpass> subpasses; std::vector<bool> shown, depthCleared; std::vector<VkFormat> formats; int depth = -1; };
struct Framebuffer { std::vector<VkImageView> views; uint32_t width = 0, height = 0; };
struct Swapchain { VkFormat format = VK_FORMAT_UNDEFINED; uint32_t width = 0, height = 0; std::vector<VkImage> images; int turn = 0; };   // turn: see mirror::endFrame()
struct Module { std::vector<uint32_t> words; };

enum Class { kUnknown, kScene, kFlat, kPostProcess };
struct Pipeline {
  struct Stage { std::shared_ptr<Module> module; std::string entry; std::map<uint32_t, std::vector<uint8_t>> constants; } vertex, fragment;
  struct Attribute { uint32_t location, binding, offset; VkFormat format; }; std::vector<Attribute> attributes;
  struct Binding { uint32_t stride = 0; bool perInstance = false; }; std::map<uint32_t, Binding> bindings;
  VkPrimitiveTopology topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST; VkSampleCountFlagBits samples = VK_SAMPLE_COUNT_1_BIT;
  bool blend = false, depthTest = false, depthWrite = false, reversed = false, colorWrite = true, upsideDown = false, ownViewport = false; VkCullModeFlags cull = 0; VkFrontFace front = VK_FRONT_FACE_COUNTER_CLOCKWISE; VkBlendFactor src = VK_BLEND_FACTOR_ONE, dst = VK_BLEND_FACTOR_ZERO;
  bool translated = false; uint32_t program = 0; std::vector<rpm::ShaderText::Resource> buffers, textures; int pushSlot = -1;
  std::atomic<int> seenAs{ kUnknown };
};

// ---------------------------------------------------------------- what the game recorded

struct BoundSet { VkDescriptorSet set = VK_NULL_HANDLE; VkPipelineLayout layout = VK_NULL_HANDLE; std::vector<uint32_t> offsets; };
struct State {
  std::shared_ptr<Pipeline> pipeline; struct Vertices { VkBuffer buffer = VK_NULL_HANDLE; VkDeviceSize offset = 0; int64_t stride = -1; } vertices[16];
  VkBuffer indices = VK_NULL_HANDLE; VkDeviceSize indexOffset = 0; VkIndexType indexType = VK_INDEX_TYPE_UINT16; std::array<BoundSet, 8> sets; std::array<uint8_t, 256> push{}; bool upsideDown = false; int area[4] = {};
};
struct Pass {
  bool on = false, screen = false, hasColor = false, secondary = false, linear = false; VkImage color = VK_NULL_HANDLE; VkRenderPass renderPass = VK_NULL_HANDLE; uint32_t subpass = 0, width = 0, height = 0; std::shared_ptr<RenderPass> info; std::vector<VkImageView> views;
  std::vector<VkFormat> formats; VkFormat depth = VK_FORMAT_UNDEFINED, stencil = VK_FORMAT_UNDEFINED;   // without a render pass object
};
struct Event {
  enum Kind { kDraw, kCopyBuffer, kUpdateBuffer, kFillImage, kPass, kDepthCleared, kExecute } kind; std::shared_ptr<const State> state; std::shared_ptr<const Pass> pass;
  uint32_t count = 0, instances = 0, first = 0; int32_t baseVertex = 0; bool indexed = false; VkBuffer from = VK_NULL_HANDLE, to = VK_NULL_HANDLE; VkImage image = VK_NULL_HANDLE; VkCommandBuffer other = VK_NULL_HANDLE;
  std::vector<VkBufferCopy> buffers; std::vector<VkBufferImageCopy> images; std::vector<uint8_t> bytes; VkDeviceSize at = 0;
};
struct Commands {
  std::vector<Event> events; State state; std::shared_ptr<const State> shared; Pass pass; std::shared_ptr<const Pass> sharedPass; VkPipeline bound = VK_NULL_HANDLE;
  struct Push { VkPipelineLayout layout; VkShaderStageFlags stages; uint32_t offset, size; }; std::vector<Push> pushes; std::vector<VkViewport> viewports; std::vector<VkRect2D> scissors; std::map<int, std::function<void()>> dynamic; VkRect2D scene{};   // scene: where this pass has 3D objects
  void changed() { shared.reset(); }
};

// ---------------------------------------------------------------- one device

struct OwnBuffer { VkBuffer handle = VK_NULL_HANDLE; VkDeviceMemory memory = VK_NULL_HANDLE; VkDeviceSize size = 0; uint8_t* map = nullptr; };
struct Slot { VkCommandBuffer commands = VK_NULL_HANDLE; VkFence fence = VK_NULL_HANDLE; bool busy = false; OwnBuffer staging; VkSemaphore done = VK_NULL_HANDLE; VkDescriptorSet set = VK_NULL_HANDLE; VkFramebuffer framebuffer = VK_NULL_HANDLE; VkImageView view = VK_NULL_HANDLE; };
struct Device {
  VkDevice handle = VK_NULL_HANDLE; void* key = nullptr; VkPhysicalDevice gpu = VK_NULL_HANDLE; VkResult (VKAPI_PTR* setLoaderData)(VkDevice, void*) = nullptr; Next n; VkPhysicalDeviceMemoryProperties memoryTypes{}; std::map<VkQueue, uint32_t> families; std::vector<VkQueueFamilyProperties> queues;
  std::unordered_map<VkDeviceMemory, Memory> memory; std::unordered_map<VkBuffer, Buffer> buffers; std::unordered_map<VkImage, Image> images; std::unordered_map<VkImageView, View> views; std::unordered_map<VkSampler, Sampler> samplers;
  std::unordered_map<VkDescriptorSetLayout, std::shared_ptr<SetLayout>> setLayouts; std::unordered_map<VkPipelineLayout, Layout> layouts; std::unordered_map<VkDescriptorSet, Set> sets; std::unordered_map<VkShaderModule, std::shared_ptr<Module>> modules;
  std::unordered_map<VkPipeline, std::shared_ptr<Pipeline>> pipelines; std::unordered_map<VkRenderPass, std::shared_ptr<RenderPass>> renderPasses; std::unordered_map<VkFramebuffer, Framebuffer> framebuffers; std::unordered_map<VkSwapchainKHR, Swapchain> swapchains;
  std::unordered_map<VkDescriptorUpdateTemplate, std::vector<VkDescriptorUpdateTemplateEntry>> templates; std::unordered_map<VkCommandBuffer, std::unique_ptr<Commands>> commands;
  // The picture on its way into the game's frame.
  VkDescriptorSetLayout ownSetLayout = VK_NULL_HANDLE; VkPipelineLayout ownLayout = VK_NULL_HANDLE; VkDescriptorPool ownPool = VK_NULL_HANDLE; VkShaderModule vert = VK_NULL_HANDLE, frag = VK_NULL_HANDLE; bool ownFailed = false;
  OwnBuffer picture; VkDescriptorSet pictureSet = VK_NULL_HANDLE; uint64_t shownFrame = 0; bool shown = false; VkCommandPool pool = VK_NULL_HANDLE; uint32_t poolFamily = ~0u; std::array<Slot, 4> uploads; uint32_t nextUpload = 0;
  // What the GPU made itself, such as characters bent by a compute shader, comes back a frame later.
  struct Reading { Slot slot; std::vector<std::pair<VkBuffer, uint64_t>> buffers; }; std::array<Reading, 3> readings; uint32_t nextReading = 0; std::set<VkBuffer> wanted;
  std::map<std::string, VkPipeline> overlays; VkRenderPass menuPass = VK_NULL_HANDLE; VkFormat menuFormat = VK_FORMAT_UNDEFINED; std::unordered_map<VkImage, Slot> menus; std::vector<std::pair<uint64_t, std::function<void()>>> later;
};

std::recursive_mutex g_lock; using Lock = std::lock_guard<std::recursive_mutex>;
std::vector<std::unique_ptr<Device>> g_devices;
uint64_t g_serial = 1, g_frame = 1; uint32_t g_sceneDraws = 0, g_lastSceneDraws = 0; bool g_injected = false, g_wantsPicture = false, g_inScene = false;
// Where the display goes: 3D objects by the image they are drawn into, and flat draws after them into the same image and on the screen.
std::map<uint32_t, uint32_t> g_sceneIn, g_flatIn; int g_displayInScene = 0; int g_width = 0, g_height = 0;

// Handles that the loader dispatches begin with a pointer that they share with their device.
Device* deviceOf(const void* handle) {
  void* const key = *static_cast<void* const*>(handle);
  for (auto& d : g_devices) if (d->key == key) return d.get();
  return nullptr;
}
// The functions of the wrapper are only handed out for a game's device, or behind Guarded, so there always is one.
#define RPM_DEVICE(handle) Lock l(g_lock); Device& d = *deviceOf(handle)

// Says once for each place why the picture or the menu does not reach the screen.
bool failed(const char* what, int result = 0) { static std::set<std::string> told; if (told.insert(what).second) logf("Vulkan: %s (%d)", what, result); return false; }

template <typename M, typename K> auto* find(M& m, K k) { auto it = m.find(k); return it == m.end() ? nullptr : &it->second; }

// ---------------------------------------------------------------- the thread with the OpenGL ES context

class Reader {
public:
  // Runs f there and waits. Returns false when there is no context.
  bool run(const std::function<void()>& f) {
    std::unique_lock<std::mutex> l(m_lock);
    if (!m_started) { m_started = true; std::thread([this] { work(); }).detach(); }
    m_task = &f; m_wake.notify_all(); m_done.wait(l, [&] { return !m_task; });
    return m_works;
  }
private:
  void work() {
    m_works = mirror::start();
    for (std::unique_lock<std::mutex> l(m_lock);;) { m_wake.wait(l, [&] { return m_task != nullptr; }); if (m_works) (*m_task)(); m_task = nullptr; m_done.notify_all(); }
  }
  std::mutex m_lock; std::condition_variable m_wake, m_done; const std::function<void()>* m_task = nullptr; bool m_started = false; std::atomic<bool> m_works{ false };
};
Reader& g_reader = *new Reader;                                       // never destroyed: a game that ends does not wait for our threads
std::vector<uint32_t> g_deadTextures, g_deadPrograms;

// ---------------------------------------------------------------- reading what the game's buffers hold

// The bytes of a buffer from an offset on. Null when only the GPU knows them.
const uint8_t* bytesOf(Device& d, VkBuffer handle, VkDeviceSize offset, VkDeviceSize size, Buffer** out = nullptr) {
  Buffer* b = find(d.buffers, handle); if (!b || offset + size > b->size) return nullptr; if (out) *out = b;
  if (Memory* m = find(d.memory, b->memory); m && m->map) return m->map + b->offset + offset;
  return b->copy.empty() ? nullptr : b->copy.data() + offset;
}
void writeCopy(Device& d, VkBuffer handle, VkDeviceSize offset, VkDeviceSize size, const uint8_t* from) {
  Buffer* b = find(d.buffers, handle); if (!b || !from || offset + size > b->size) return;
  if (Memory* m = find(d.memory, b->memory); m && m->map) return;       // read from there, after the GPU has copied
  constexpr VkBufferUsageFlags kRead = VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT | VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT;
  if (!(b->usage & kRead)) return;
  if (b->copy.empty()) b->copy.resize(size_t(b->size)); std::memcpy(b->copy.data() + offset, from, size_t(size)); ++b->written;
}

// A part of a buffer that a draw reads. A game can write to its memory at any time without telling anybody, and reading all of it for every
// frame is far too slow on a phone. So samples show whether it changed, and all of it is read again now and then.
struct Range { uint32_t id = 0, version = 0, written = 0, low = 0, high = 0; uint64_t quick = 0, full = 0, checked = 0, used = 0, readAt = 0; };
std::map<std::array<uint64_t, 4>, Range> g_ranges; uint32_t g_nextRange = 1; size_t g_readBudget = 0;

Range& look(const Buffer& b, uint64_t what, VkDeviceSize offset, const uint8_t* p, size_t size, bool& changed) {
  Range& r = g_ranges[{ b.serial, what, offset, size }]; changed = false; r.used = g_frame; const bool fresh = !r.id; if (fresh) r.id = g_nextRange++;
  if (r.checked == g_frame && !fresh) return r;
  r.checked = g_frame;
  if (!b.copy.empty() && !fresh && r.written == b.written) return r;
  r.written = b.written; constexpr size_t kPiece = 32, kPieces = 16; uint64_t quick = size;
  if (size <= kPiece * kPieces) quick = XXH3_64bits_withSeed(p, size, quick); else for (size_t i = 0; i < kPieces; ++i) quick = XXH3_64bits_withSeed(p + (size - kPiece) / (kPieces - 1) * i, kPiece, quick);
  if (!fresh && quick == r.quick && (r.readAt + 60 > g_frame || g_readBudget < size)) return r;
  g_readBudget -= std::min(g_readBudget, size); r.quick = quick; r.readAt = g_frame; const uint64_t full = XXH3_64bits(p, size); if (fresh || full != r.full) { r.full = full; ++r.version; changed = true; }
  return r;
}

// ---------------------------------------------------------------- formats

struct VertexFormat { int size; GLenum type; bool normalized, integer; };
VertexFormat vertexFormat(VkFormat f) {
  switch (f) {
    case VK_FORMAT_R32_SFLOAT: return { 1, GL_FLOAT, false, false }; case VK_FORMAT_R32G32_SFLOAT: return { 2, GL_FLOAT, false, false }; case VK_FORMAT_R32G32B32_SFLOAT: return { 3, GL_FLOAT, false, false }; case VK_FORMAT_R32G32B32A32_SFLOAT: return { 4, GL_FLOAT, false, false };
    case VK_FORMAT_R16_SFLOAT: return { 1, GL_HALF_FLOAT, false, false }; case VK_FORMAT_R16G16_SFLOAT: return { 2, GL_HALF_FLOAT, false, false }; case VK_FORMAT_R16G16B16_SFLOAT: return { 3, GL_HALF_FLOAT, false, false }; case VK_FORMAT_R16G16B16A16_SFLOAT: return { 4, GL_HALF_FLOAT, false, false };
    case VK_FORMAT_R8G8B8A8_UNORM: return { 4, GL_UNSIGNED_BYTE, true, false }; case VK_FORMAT_R8G8B8A8_SNORM: return { 4, GL_BYTE, true, false }; case VK_FORMAT_R8G8B8A8_USCALED: return { 4, GL_UNSIGNED_BYTE, false, false }; case VK_FORMAT_R8G8B8A8_SSCALED: return { 4, GL_BYTE, false, false };
    case VK_FORMAT_R8G8_UNORM: return { 2, GL_UNSIGNED_BYTE, true, false }; case VK_FORMAT_R8G8_SNORM: return { 2, GL_BYTE, true, false }; case VK_FORMAT_R8G8B8_SNORM: return { 3, GL_BYTE, true, false }; case VK_FORMAT_R8G8B8_UNORM: return { 3, GL_UNSIGNED_BYTE, true, false };
    case VK_FORMAT_R16G16_UNORM: return { 2, GL_UNSIGNED_SHORT, true, false }; case VK_FORMAT_R16G16_SNORM: return { 2, GL_SHORT, true, false }; case VK_FORMAT_R16G16B16A16_UNORM: return { 4, GL_UNSIGNED_SHORT, true, false }; case VK_FORMAT_R16G16B16A16_SNORM: return { 4, GL_SHORT, true, false };
    case VK_FORMAT_R16G16_SSCALED: return { 2, GL_SHORT, false, false }; case VK_FORMAT_R16G16B16A16_SSCALED: return { 4, GL_SHORT, false, false }; case VK_FORMAT_R16G16_USCALED: return { 2, GL_UNSIGNED_SHORT, false, false };
    case VK_FORMAT_A2B10G10R10_UNORM_PACK32: return { 4, GL_UNSIGNED_INT_2_10_10_10_REV, true, false }; case VK_FORMAT_A2B10G10R10_SNORM_PACK32: return { 4, GL_INT_2_10_10_10_REV, true, false };
    case VK_FORMAT_R8G8B8A8_UINT: return { 4, GL_UNSIGNED_BYTE, false, true }; case VK_FORMAT_R16G16B16A16_UINT: return { 4, GL_UNSIGNED_SHORT, false, true }; case VK_FORMAT_R16G16B16A16_SINT: return { 4, GL_SHORT, false, true }; case VK_FORMAT_R16G16_SINT: return { 2, GL_SHORT, false, true };
    case VK_FORMAT_R32_UINT: return { 1, GL_UNSIGNED_INT, false, true }; case VK_FORMAT_R32_SINT: return { 1, GL_INT, false, true }; case VK_FORMAT_R32G32_UINT: return { 2, GL_UNSIGNED_INT, false, true }; case VK_FORMAT_R32G32B32A32_UINT: return { 4, GL_UNSIGNED_INT, false, true };
    default: return { 0, 0, false, false };
  }
}

// How a picture comes out of a buffer. format 0: blocks of the given size.
struct TextureFormat { GLenum internal = 0, format = 0, type = 0; int block = 1, blockHeight = 1; size_t bytes = 0; };
TextureFormat textureFormat(VkFormat f) {
  static const int kAstc[14][2] = { { 4, 4 }, { 5, 4 }, { 5, 5 }, { 6, 5 }, { 6, 6 }, { 8, 5 }, { 8, 6 }, { 8, 8 }, { 10, 5 }, { 10, 6 }, { 10, 8 }, { 10, 10 }, { 12, 10 }, { 12, 12 } };
  if (f >= VK_FORMAT_ASTC_4x4_UNORM_BLOCK && f <= VK_FORMAT_ASTC_12x12_SRGB_BLOCK) { const int i = (f - VK_FORMAT_ASTC_4x4_UNORM_BLOCK) / 2; return { GLenum(((f - VK_FORMAT_ASTC_4x4_UNORM_BLOCK) & 1 ? GL_COMPRESSED_SRGB8_ALPHA8_ASTC_4x4 : GL_COMPRESSED_RGBA_ASTC_4x4) + i), 0, 0, kAstc[i][0], kAstc[i][1], 16 }; }
  switch (f) {
    case VK_FORMAT_R8G8B8A8_UNORM: return { GL_RGBA8, GL_RGBA, GL_UNSIGNED_BYTE, 1, 1, 4 }; case VK_FORMAT_R8G8B8A8_SRGB: return { GL_SRGB8_ALPHA8, GL_RGBA, GL_UNSIGNED_BYTE, 1, 1, 4 };
    case VK_FORMAT_B8G8R8A8_UNORM: return { GL_RGBA8, GL_BGRA_EXT, GL_UNSIGNED_BYTE, 1, 1, 4 }; case VK_FORMAT_B8G8R8A8_SRGB: return { GL_SRGB8_ALPHA8, GL_BGRA_EXT, GL_UNSIGNED_BYTE, 1, 1, 4 };   // turned around below
    case VK_FORMAT_R8_UNORM: return { GL_R8, GL_RED, GL_UNSIGNED_BYTE, 1, 1, 1 }; case VK_FORMAT_R8G8_UNORM: return { GL_RG8, GL_RG, GL_UNSIGNED_BYTE, 1, 1, 2 }; case VK_FORMAT_R8G8B8_UNORM: return { GL_RGB8, GL_RGB, GL_UNSIGNED_BYTE, 1, 1, 3 };
    case VK_FORMAT_R5G6B5_UNORM_PACK16: return { GL_RGB565, GL_RGB, GL_UNSIGNED_SHORT_5_6_5, 1, 1, 2 }; case VK_FORMAT_R4G4B4A4_UNORM_PACK16: return { GL_RGBA4, GL_RGBA, GL_UNSIGNED_SHORT_4_4_4_4, 1, 1, 2 }; case VK_FORMAT_R5G5B5A1_UNORM_PACK16: return { GL_RGB5_A1, GL_RGBA, GL_UNSIGNED_SHORT_5_5_5_1, 1, 1, 2 };
    case VK_FORMAT_R16G16B16A16_SFLOAT: return { GL_RGBA16F, GL_RGBA, GL_HALF_FLOAT, 1, 1, 8 };
    case VK_FORMAT_ETC2_R8G8B8_UNORM_BLOCK: return { GL_COMPRESSED_RGB8_ETC2, 0, 0, 4, 4, 8 }; case VK_FORMAT_ETC2_R8G8B8_SRGB_BLOCK: return { GL_COMPRESSED_SRGB8_ETC2, 0, 0, 4, 4, 8 };
    case VK_FORMAT_ETC2_R8G8B8A1_UNORM_BLOCK: return { GL_COMPRESSED_RGB8_PUNCHTHROUGH_ALPHA1_ETC2, 0, 0, 4, 4, 8 }; case VK_FORMAT_ETC2_R8G8B8A1_SRGB_BLOCK: return { GL_COMPRESSED_SRGB8_PUNCHTHROUGH_ALPHA1_ETC2, 0, 0, 4, 4, 8 };
    case VK_FORMAT_ETC2_R8G8B8A8_UNORM_BLOCK: return { GL_COMPRESSED_RGBA8_ETC2_EAC, 0, 0, 4, 4, 16 }; case VK_FORMAT_ETC2_R8G8B8A8_SRGB_BLOCK: return { GL_COMPRESSED_SRGB8_ALPHA8_ETC2_EAC, 0, 0, 4, 4, 16 };
    case VK_FORMAT_BC1_RGB_UNORM_BLOCK: case VK_FORMAT_BC1_RGBA_UNORM_BLOCK: return { GL_COMPRESSED_RGBA_S3TC_DXT1_EXT, 0, 0, 4, 4, 8 }; case VK_FORMAT_BC3_UNORM_BLOCK: return { 0x83F3, 0, 0, 4, 4, 16 };
    default: return {};
  }
}
// Whether numbers in such an image stand for light, and not for what the eye sees.
bool isLinear(VkFormat f) { return f == VK_FORMAT_R8G8B8A8_SRGB || f == VK_FORMAT_B8G8R8A8_SRGB || f == VK_FORMAT_A8B8G8R8_SRGB_PACK32 || f == VK_FORMAT_R16G16B16A16_SFLOAT || f == VK_FORMAT_B10G11R11_UFLOAT_PACK32 || f == VK_FORMAT_R16G16B16_SFLOAT || f == VK_FORMAT_R32G32B32A32_SFLOAT; }

GLenum blendFactor(VkBlendFactor f) {
  static const GLenum k[] = { GL_ZERO, GL_ONE, GL_SRC_COLOR, GL_ONE_MINUS_SRC_COLOR, GL_DST_COLOR, GL_ONE_MINUS_DST_COLOR, GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_DST_ALPHA, GL_ONE_MINUS_DST_ALPHA, GL_CONSTANT_COLOR, GL_ONE_MINUS_CONSTANT_COLOR, GL_CONSTANT_ALPHA, GL_ONE_MINUS_CONSTANT_ALPHA, GL_SRC_ALPHA_SATURATE };
  return size_t(f) < std::size(k) ? k[f] : GL_ONE;
}

// ---------------------------------------------------------------- handing a frame over. All of this runs on the reader's thread.

// What to call the inputs of a shader without names. Formats say a lot: colors are four bytes, coordinates are two numbers.
std::map<uint32_t, std::string> attributeNames(const Pipeline& p) {
  std::map<uint32_t, std::string> names; std::vector<Pipeline::Attribute> sorted = p.attributes; std::sort(sorted.begin(), sorted.end(), [](auto& a, auto& b) { return a.location < b.location; });
  bool position = false, normal = false, color = false, tangent = false; int coordinates = 0;
  for (const auto& a : sorted) {
    const VertexFormat f = vertexFormat(a.format); std::string name = "a_other" + std::to_string(a.location); const auto binding = p.bindings.find(a.binding);
    if (binding != p.bindings.end() && binding->second.perInstance) name = "a_instance" + std::to_string(a.location);
    else if (f.integer) name = "a_blendindices" + std::to_string(a.location);
    else if (!position && f.size >= 3 && (f.type == GL_FLOAT || f.type == GL_HALF_FLOAT || (f.type == GL_SHORT))) { name = "a_position"; position = true; }
    else if (f.size == 2) name = "a_texcoord" + std::to_string(coordinates++);
    else if (f.size == 4 && f.type == GL_UNSIGNED_BYTE && f.normalized) { name = color ? "a_color1" : "a_color"; color = true; }
    else if (f.size >= 3 && !normal) { name = "a_normal"; normal = true; }
    else if (f.size == 4 && !tangent) { name = "a_tangent"; tangent = true; }
    else if (f.size >= 3) name = "a_texcoord" + std::to_string(coordinates++);
    names[a.location] = name;
  }
  return names;
}

void translate(Pipeline& p) {
  p.translated = true; if (!p.vertex.module || !p.fragment.module) return;
  rpm::ShaderSlots slots; rpm::ShaderInput in; in.words = p.vertex.module->words.data(); in.count = p.vertex.module->words.size(); in.entry = p.vertex.entry.c_str(); in.constants = p.vertex.constants; in.attributes = attributeNames(p);
  const rpm::ShaderText v = rpm::shaderText(in, slots); in.words = p.fragment.module->words.data(); in.count = p.fragment.module->words.size(); in.entry = p.fragment.entry.c_str(); in.constants = p.fragment.constants; in.fragment = true;
  const rpm::ShaderText f = rpm::shaderText(in, slots); std::string problem = !v.text.empty() ? f.problem : v.problem;
  if (!v.text.empty() && !f.text.empty()) p.program = mirror::makeProgram(v.text, f.text, problem);
  if (!p.program) { static int told = 0; if (++told <= 20) logf("Vulkan: a shader was not translated: %.300s", problem.c_str()); if (std::getenv("REMIX_MOBILE_VULKAN_TEXT")) logf("%s\n%s", v.text.c_str(), f.text.c_str()); return; }
  if (std::getenv("REMIX_MOBILE_VULKAN_TEXT")) logf("program %u\n%s\n%s", p.program, v.text.c_str(), f.text.c_str());
  p.buffers = v.buffers; p.textures = v.textures; for (const auto& r : f.buffers) p.buffers.push_back(r); for (const auto& r : f.textures) p.textures.push_back(r); p.pushSlot = std::max(v.pushSlot, f.pushSlot);
}

uint32_t targetTexture(Image& i) {                                     // stands for an image that the game draws into
  if (i.target && i.texture) return i.texture;
  if (i.texture) g_deadTextures.push_back(i.texture);
  i.target = true; i.texture = mirror::makeTexture(GL_RGBA8, 4, 4, 1); return i.texture;
}

void fillImage(Device& d, const Event& e) {
  Image* i = find(d.images, e.image); if (!i || i->screen || !i->plain || i->failed) return;
  const TextureFormat f = textureFormat(i->format); if (!f.internal) return;
  for (const VkBufferImageCopy& r : e.images) {
    if (r.imageSubresource.mipLevel || !(r.imageSubresource.aspectMask & VK_IMAGE_ASPECT_COLOR_BIT)) continue;
    if (i->target) { g_deadTextures.push_back(i->texture); i->texture = 0; i->target = false; }
    if (!i->texture) { i->texture = mirror::makeTexture(f.internal, i->width, i->height, i->layers); if (!i->texture) { i->failed = true; static int told = 0; if (++told < 5) logf("Vulkan: a texture of format %d, %u x %u, was left out", int(i->format), i->width, i->height); return; } }
    const int w = int(r.imageExtent.width), h = int(r.imageExtent.height), across = (w + f.block - 1) / f.block, down = (h + f.blockHeight - 1) / f.blockHeight, line = int(r.bufferRowLength ? r.bufferRowLength : r.imageExtent.width), lines = int(r.bufferImageHeight ? r.bufferImageHeight : r.imageExtent.height);
    const size_t row = size_t((line + f.block - 1) / f.block) * f.bytes, layer = row * size_t((lines + f.blockHeight - 1) / f.blockHeight), need = row * size_t(down - 1) + size_t(across) * f.bytes; if (w < 1 || h < 1) continue;
    for (uint32_t k = 0; k < r.imageSubresource.layerCount && r.imageSubresource.baseArrayLayer + k < i->layers; ++k) {
      const uint8_t* p = bytesOf(d, e.from, r.bufferOffset + k * layer, need); if (!p) continue;
      std::vector<uint8_t> tight(size_t(across) * f.bytes * size_t(down)); for (int y = 0; y < down; ++y) std::memcpy(tight.data() + size_t(y) * size_t(across) * f.bytes, p + size_t(y) * row, size_t(across) * f.bytes);
      if (f.format == GL_BGRA_EXT) for (size_t x = 0; x < tight.size(); x += 4) std::swap(tight[x], tight[x + 2]);
      mirror::fillTexture(i->texture, r.imageSubresource.baseArrayLayer + k, r.imageOffset.x, r.imageOffset.y, w, h, f.format == GL_BGRA_EXT ? GL_RGBA : f.format, f.type, 0, tight.size(), tight.data());
    }
  }
}

const Descriptor* descriptor(Device& d, const State& s, uint32_t set, uint32_t binding, uint32_t* moved = nullptr) {
  if (set >= s.sets.size()) return nullptr;
  const BoundSet& bound = s.sets[set]; Set* o = find(d.sets, bound.set); auto* list = o ? find(o->bindings, binding) : nullptr; if (!list || list->empty()) return nullptr;
  if (moved && o->layout) {
    uint32_t at = 0; for (auto& [number, b] : o->layout->bindings) { const bool dynamic = b.type == VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC || b.type == VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC; if (number == binding) { if (dynamic && at < bound.offsets.size()) *moved = bound.offsets[at]; break; } if (dynamic) at += b.count; }
  }
  return &(*list)[0];
}

uint32_t targetOf(Device& d, const Pass& p, Image** image = nullptr) {
  Image* i = find(d.images, p.color); if (image) *image = i;
  return !i || i->screen ? 0 : uint32_t(i->serial);
}

void handOver(Device& d, const Event& e) {
  const State& s = *e.state; if (!s.pipeline || !e.count || !e.instances || !e.pass) return;
  Pipeline& p = *s.pipeline; if (!p.translated) translate(p); if (!p.program) return;
  mirror::Draw out; out.program = p.program; out.instances = int(e.instances); out.count = int(e.count);
  switch (p.topology) { case VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST: out.mode = GL_TRIANGLES; break; case VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP: out.mode = GL_TRIANGLE_STRIP; break; case VK_PRIMITIVE_TOPOLOGY_TRIANGLE_FAN: out.mode = GL_TRIANGLE_FAN; break; default: out.mode = GL_LINES; break; }
  constexpr uint32_t kBlocks = 0x40000000u; uint32_t low = e.first, high = e.first + e.count - 1; bool changed;
  if (e.indexed) {
    const size_t size = s.indexType == VK_INDEX_TYPE_UINT32 ? 4 : s.indexType == VK_INDEX_TYPE_UINT16 ? 2 : 1; Buffer* b = nullptr; const VkDeviceSize at = s.indexOffset + VkDeviceSize(e.first) * size;
    const uint8_t* bytes = bytesOf(d, s.indices, at, e.count * size, &b); if (!bytes) return;
    Range& r = look(*b, 1000 + size, at, bytes, e.count * size, changed);
    if (changed) {
      std::vector<uint8_t> own(bytes, bytes + e.count * size); r.low = ~0u; r.high = 0;
      for (uint32_t k = 0; k < e.count; ++k) { uint32_t x = 0; std::memcpy(&x, own.data() + k * size, size); if (x == (size == 4 ? ~0u : size == 2 ? 0xffffu : 0xffu)) continue; r.low = std::min(r.low, x); r.high = std::max(r.high, x); }
    }
    if (r.low > r.high) return;
    low = r.low; high = r.high; out.indexType = size == 4 ? GL_UNSIGNED_INT : size == 2 ? GL_UNSIGNED_SHORT : GL_UNSIGNED_BYTE; out.indexBuffer = r.id; out.baseVertex = e.baseVertex; mirror::setBuffer(r.id, bytes, e.count * size, r.version);
    if (int64_t(low) + e.baseVertex < 0) return;
    low = uint32_t(int64_t(low) + e.baseVertex); high = uint32_t(int64_t(high) + e.baseVertex);
  } else out.first = int(e.first);
  std::map<uint32_t, uint32_t> streams;
  for (const auto& [number, binding] : p.bindings) {
    if (number >= std::size(s.vertices) || binding.perInstance) continue;
    const State::Vertices& v = s.vertices[number]; const uint32_t stride = v.stride >= 0 ? uint32_t(v.stride) : binding.stride; uint32_t end = 0; Buffer* b = find(d.buffers, v.buffer); if (!b) continue;
    for (const auto& a : p.attributes) if (a.binding == number) { const VertexFormat f = vertexFormat(a.format); end = std::max(end, a.offset + uint32_t(f.size) * (f.type == GL_FLOAT || f.type == GL_INT || f.type == GL_UNSIGNED_INT ? 4 : f.type == GL_UNSIGNED_BYTE || f.type == GL_BYTE ? 1 : 2)); }
    const VkDeviceSize from = v.offset + VkDeviceSize(low) * stride, to = std::min(v.offset + VkDeviceSize(high) * stride + end, b->size); if (to <= from) continue;
    if (Memory* m = b->readBack ? find(d.memory, b->memory) : nullptr; m && !m->map) { b->wantedAt = g_frame; d.wanted.insert(v.buffer); }
    const uint8_t* bytes = bytesOf(d, v.buffer, from, to - from); if (!bytes) continue;
    const Range& r = look(*b, stride, from, bytes, size_t(to - from), changed); streams[number] = r.id; mirror::setBuffer(r.id, bytes - (from - v.offset), size_t(to - v.offset), r.version);
  }
  for (const auto& a : p.attributes) if (auto b = streams.find(a.binding); b != streams.end()) {
    const VertexFormat f = vertexFormat(a.format); if (!f.size) continue; const State::Vertices& v = s.vertices[a.binding];
    out.attributes.push_back({ int(a.location), b->second, f.size, f.type, f.normalized, f.integer, v.stride >= 0 ? uint32_t(v.stride) : p.bindings[a.binding].stride, 0, a.offset });
  }
  for (const auto& r : p.buffers) {
    uint32_t moved = 0; const Descriptor* u = descriptor(d, s, r.set, r.binding, &moved); if (!u) continue; Buffer* b = find(d.buffers, u->buffer); if (!b || u->offset + moved >= b->size) continue;
    const VkDeviceSize at = u->offset + moved, size = std::min(u->range == VK_WHOLE_SIZE ? b->size - at : u->range, b->size - at); const uint8_t* bytes = bytesOf(d, u->buffer, at, size); if (!bytes) continue;
    mirror::setBuffer(kBlocks + r.slot, bytes, size_t(size), 0); out.blocks.push_back({ r.slot, kBlocks + r.slot, 0, size_t(size) });
  }
  if (p.pushSlot >= 0) { mirror::setBuffer(kBlocks + uint32_t(p.pushSlot), s.push.data(), s.push.size(), 0); out.blocks.push_back({ uint32_t(p.pushSlot), kBlocks + uint32_t(p.pushSlot), 0, s.push.size() }); }
  for (const auto& r : p.textures) {
    const Descriptor* t = descriptor(d, s, r.set, r.binding); View* v = t ? find(d.views, t->view) : nullptr; Image* i = v ? find(d.images, v->image) : nullptr;
    const Descriptor* own = r.samplerSet == ~0u ? t : descriptor(d, s, r.samplerSet, r.samplerBinding); const Sampler* k = own ? find(d.samplers, own->sampler) : nullptr;
    out.textures.push_back({ r.slot, i && !i->failed ? i->texture : 0, i && i->layers > 1, k && k->nearest, k && k->clampU, k && k->clampV });
  }
  out.blend = p.blend; out.src = blendFactor(p.src); out.dst = blendFactor(p.dst); out.depthTest = p.depthTest; out.depthWrite = p.depthWrite; out.reversedDepth = p.reversed; out.colorWrite = p.colorWrite; out.flipped = !(p.ownViewport ? p.upsideDown : s.upsideDown);
  out.cull = p.cull != 0; out.cullFace = p.cull == VK_CULL_MODE_FRONT_BIT ? GL_FRONT : p.cull == VK_CULL_MODE_FRONT_AND_BACK ? GL_FRONT_AND_BACK : GL_BACK; out.frontFace = p.front == VK_FRONT_FACE_CLOCKWISE ? GL_CW : GL_CCW;
  std::copy(s.area, s.area + 4, out.viewport);
  Image* target = nullptr; out.target = targetOf(d, *e.pass, &target); out.hasColor = e.pass->hasColor; if (!out.hasColor && !out.target) out.target = 0x7fffffffu; else if (out.target && target) out.targetTexture = target->texture;
  switch (mirror::draw(out)) { case mirror::Seen::kScene: p.seenAs = kScene; ++g_sceneIn[out.target]; break; case mirror::Seen::kFlat: p.seenAs = kFlat; if (!out.target || g_sceneIn.count(out.target)) ++g_flatIn[out.target]; break; case mirror::Seen::kPostProcess: p.seenAs = kPostProcess; break; default: break; }
}

void replay(Device& d, VkCommandBuffer handle, int depth = 0) {
  auto it = d.commands.find(handle); if (it == d.commands.end() || depth > 2) return;
  for (const Event& e : it->second->events) switch (e.kind) {
    case Event::kDraw: handOver(d, e); break;
    case Event::kCopyBuffer: for (const VkBufferCopy& r : e.buffers) writeCopy(d, e.to, r.dstOffset, r.size, bytesOf(d, e.from, r.srcOffset, r.size)); break;
    case Event::kUpdateBuffer: writeCopy(d, e.to, e.at, e.bytes.size(), e.bytes.data()); break;
    case Event::kFillImage: fillImage(d, e); break;
    case Event::kPass: if (Image* i = nullptr; targetOf(d, *e.pass, &i) && i) mirror::drawnInto(targetTexture(*i)); break;
    case Event::kDepthCleared: mirror::depthCleared(targetOf(d, *e.pass)); break;
    case Event::kExecute: replay(d, e.other, depth + 1); break;
  }
}

// ---------------------------------------------------------------- the picture in the game's frame

uint32_t memoryType(const Device& d, uint32_t allowed, VkMemoryPropertyFlags want) {
  for (uint32_t i = 0; i < d.memoryTypes.memoryTypeCount; ++i) if (allowed >> i & 1 && (d.memoryTypes.memoryTypes[i].propertyFlags & want) == want) return i;
  return ~0u;
}
void destroy(Device& d, OwnBuffer& b) { if (b.handle) d.n.DestroyBuffer(d.handle, b.handle, nullptr); if (b.memory) d.n.FreeMemory(d.handle, b.memory, nullptr); b = {}; }
bool reserve(Device& d, OwnBuffer& b, VkDeviceSize size, bool host) {
  if (b.size >= size) return true;
  destroy(d, b); VkBufferCreateInfo ci{ VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO }; ci.size = size; ci.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
  if (d.n.CreateBuffer(d.handle, &ci, nullptr, &b.handle) != VK_SUCCESS) return false;
  VkMemoryRequirements r; d.n.GetBufferMemoryRequirements(d.handle, b.handle, &r); VkMemoryAllocateInfo ai{ VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO }; ai.allocationSize = r.size;
  ai.memoryTypeIndex = memoryType(d, r.memoryTypeBits, host ? VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT : VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT); void* map = nullptr;
  if (ai.memoryTypeIndex == ~0u || d.n.AllocateMemory(d.handle, &ai, nullptr, &b.memory) != VK_SUCCESS || d.n.BindBufferMemory(d.handle, b.handle, b.memory, 0) != VK_SUCCESS || (host && d.n.MapMemory(d.handle, b.memory, 0, VK_WHOLE_SIZE, 0, &map) != VK_SUCCESS)) { destroy(d, b); return failed(host ? "no memory that both sides can use" : "no memory for the picture", int(ai.memoryTypeIndex)); }
  b.map = static_cast<uint8_t*>(map); b.size = size; return true;
}

struct Header { int32_t size[2], origin[2], part[2], turn, pad; };
struct Target { float size[2], origin[2]; uint32_t linear; };

VkDescriptorSet setFor(Device& d, VkDescriptorSet set, VkBuffer buffer) {
  if (!set) { VkDescriptorSetAllocateInfo ai{ VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO }; ai.descriptorPool = d.ownPool; ai.descriptorSetCount = 1; ai.pSetLayouts = &d.ownSetLayout; if (d.n.AllocateDescriptorSets(d.handle, &ai, &set) != VK_SUCCESS) return VK_NULL_HANDLE; }
  VkDescriptorBufferInfo bi{ buffer, 0, VK_WHOLE_SIZE }; VkWriteDescriptorSet w{ VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET }; w.dstSet = set; w.descriptorCount = 1; w.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER; w.pBufferInfo = &bi;
  d.n.UpdateDescriptorSets(d.handle, 1, &w, 0, nullptr); return set;
}

// The objects that do not depend on the size of the screen.
bool prepare(Device& d) {
  if (d.ownLayout) return true;
  if (d.ownFailed) return failed("the picture cannot be prepared");
  d.ownFailed = true;
  VkDescriptorSetLayoutBinding b{ 0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr }; VkDescriptorSetLayoutCreateInfo li{ VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO }; li.bindingCount = 1; li.pBindings = &b;
  VkDescriptorPoolSize size{ VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 64 }; VkDescriptorPoolCreateInfo pi{ VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO }; pi.maxSets = 64; pi.poolSizeCount = 1; pi.pPoolSizes = &size;
  VkShaderModuleCreateInfo vi{ VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, nullptr, 0, sizeof(kOverlayVert), kOverlayVert }, fi{ VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, nullptr, 0, sizeof(kOverlayFrag), kOverlayFrag };
  if (d.n.CreateDescriptorSetLayout(d.handle, &li, nullptr, &d.ownSetLayout) != VK_SUCCESS || d.n.CreateDescriptorPool(d.handle, &pi, nullptr, &d.ownPool) != VK_SUCCESS || d.n.CreateShaderModule(d.handle, &vi, nullptr, &d.vert) != VK_SUCCESS || d.n.CreateShaderModule(d.handle, &fi, nullptr, &d.frag) != VK_SUCCESS) return false;
  VkPushConstantRange push{ VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(Target) }; VkPipelineLayoutCreateInfo ci{ VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO }; ci.setLayoutCount = 1; ci.pSetLayouts = &d.ownSetLayout; ci.pushConstantRangeCount = 1; ci.pPushConstantRanges = &push;
  VkPipelineLayout layout = VK_NULL_HANDLE; if (d.n.CreatePipelineLayout(d.handle, &ci, nullptr, &layout) != VK_SUCCESS) return false;
  d.ownLayout = layout; d.ownFailed = false; return true;
}

VkPipeline overlayFor(Device& d, const Pass& p, VkSampleCountFlagBits samples, uint32_t colors) {
  std::string key; auto add = [&](const auto& v) { key.append(reinterpret_cast<const char*>(&v), sizeof(v)); }; add(p.renderPass); add(p.subpass); add(samples); add(colors); for (VkFormat f : p.formats) add(f); add(p.depth); add(p.stencil);
  if (auto it = d.overlays.find(key); it != d.overlays.end()) return it->second;
  VkPipelineShaderStageCreateInfo stages[2] = { { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_VERTEX_BIT, d.vert, "main", nullptr }, { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_FRAGMENT_BIT, d.frag, "main", nullptr } };
  VkPipelineVertexInputStateCreateInfo vi{ VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO }; VkPipelineInputAssemblyStateCreateInfo ia{ VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO, nullptr, 0, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, VK_FALSE };
  VkPipelineViewportStateCreateInfo vp{ VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO }; vp.viewportCount = vp.scissorCount = 1; VkPipelineRasterizationStateCreateInfo rs{ VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO }; rs.lineWidth = 1;
  VkPipelineMultisampleStateCreateInfo ms{ VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO }; ms.rasterizationSamples = samples; VkPipelineDepthStencilStateCreateInfo ds{ VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO };
  std::vector<VkPipelineColorBlendAttachmentState> blend(std::max(colors, 1u)); blend[0] = { VK_TRUE, VK_BLEND_FACTOR_ONE, VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA, VK_BLEND_OP_ADD, VK_BLEND_FACTOR_ONE, VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA, VK_BLEND_OP_ADD, 15 };
  VkPipelineColorBlendStateCreateInfo cb{ VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO }; cb.attachmentCount = colors; cb.pAttachments = blend.data();
  const VkDynamicState dynamic[] = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR }; VkPipelineDynamicStateCreateInfo dy{ VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO, nullptr, 0, 2, dynamic };
  VkPipelineRenderingCreateInfoKHR rendering{ VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO_KHR }; rendering.colorAttachmentCount = uint32_t(p.formats.size()); rendering.pColorAttachmentFormats = p.formats.data(); rendering.depthAttachmentFormat = p.depth; rendering.stencilAttachmentFormat = p.stencil;
  VkGraphicsPipelineCreateInfo gi{ VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO }; gi.pNext = p.renderPass ? nullptr : &rendering; gi.stageCount = 2; gi.pStages = stages; gi.pVertexInputState = &vi; gi.pInputAssemblyState = &ia; gi.pViewportState = &vp; gi.pRasterizationState = &rs; gi.pMultisampleState = &ms; gi.pDepthStencilState = &ds; gi.pColorBlendState = &cb; gi.pDynamicState = &dy; gi.layout = d.ownLayout; gi.renderPass = p.renderPass; gi.subpass = p.subpass;
  VkPipeline made = VK_NULL_HANDLE; const VkResult r = d.n.CreateGraphicsPipelines(d.handle, VK_NULL_HANDLE, 1, &gi, nullptr, &made); if (r != VK_SUCCESS) { logf("Vulkan: the picture cannot be drawn in this pass (%d)", int(r)); made = VK_NULL_HANDLE; }
  return d.overlays[key] = made;
}

void drawOverlay(Device& d, VkCommandBuffer c, VkPipeline pipeline, VkDescriptorSet set, const VkRect2D& all, bool linear) {
  const float x = float(all.offset.x), y = float(all.offset.y), width = float(all.extent.width), height = float(all.extent.height); const VkViewport view{ x, y, width, height, 0, 1 }; const Target t{ { width, height }, { x, y }, linear };
  d.n.CmdBindPipeline(c, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline); d.n.CmdSetViewport(c, 0, 1, &view); d.n.CmdSetScissor(c, 0, 1, &all);
  d.n.CmdBindDescriptorSets(c, VK_PIPELINE_BIND_POINT_GRAPHICS, d.ownLayout, 0, 1, &set, 0, nullptr); d.n.CmdPushConstants(c, d.ownLayout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(t), &t); d.n.CmdDraw(c, 3, 1, 0, 0);
}

// Records the picture into the game's pass, and gives the game its state back.
void inject(Device& d, VkCommandBuffer handle, Commands& c) {
  // Something flat between two objects is not the display yet, so most of the scene of the last frame has to be there.
  if (g_injected || !g_wantsPicture || !g_sceneDraws || g_sceneDraws * 10 < g_lastSceneDraws * 9 || !c.pass.on || !d.pictureSet || !c.pass.width || !(g_inScene ? c.scene.extent.width != 0 : c.pass.screen)) return;
  const VkSampleCountFlagBits samples = c.state.pipeline ? c.state.pipeline->samples : VK_SAMPLE_COUNT_1_BIT;
  const uint32_t colors = c.pass.info ? uint32_t(c.pass.info->subpasses[c.pass.subpass].colors.size()) : uint32_t(c.pass.formats.size()); const VkPipeline p = overlayFor(d, c.pass, samples, colors); if (!p) return;
  drawOverlay(d, handle, p, d.pictureSet, g_inScene ? c.scene : VkRect2D{ { 0, 0 }, { c.pass.width, c.pass.height } }, c.pass.linear); g_injected = true;
  if (c.bound) d.n.CmdBindPipeline(handle, VK_PIPELINE_BIND_POINT_GRAPHICS, c.bound);
  if (!c.viewports.empty()) d.n.CmdSetViewport(handle, 0, uint32_t(c.viewports.size()), c.viewports.data()); if (!c.scissors.empty()) d.n.CmdSetScissor(handle, 0, uint32_t(c.scissors.size()), c.scissors.data());
  for (auto& [what, again] : c.dynamic) again();
  for (uint32_t i = 0; i < c.state.sets.size(); ++i) if (const BoundSet& s = c.state.sets[i]; s.set) d.n.CmdBindDescriptorSets(handle, VK_PIPELINE_BIND_POINT_GRAPHICS, s.layout, i, 1, &s.set, uint32_t(s.offsets.size()), s.offsets.data());
  for (const auto& push : c.pushes) d.n.CmdPushConstants(handle, push.layout, push.stages, push.offset, push.size, c.state.push.data() + push.offset);
}

bool ownCommands(Device& d, uint32_t family, Slot& s) {
  if (d.poolFamily != family) { if (d.pool) return failed("commands on two kinds of queue"); VkCommandPoolCreateInfo pi{ VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, nullptr, VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT, family }; if (d.n.CreateCommandPool(d.handle, &pi, nullptr, &d.pool) != VK_SUCCESS) return false; d.poolFamily = family; }
  if (!s.commands) {
    VkCommandBufferAllocateInfo ai{ VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, nullptr, d.pool, VK_COMMAND_BUFFER_LEVEL_PRIMARY, 1 }; VkFenceCreateInfo fi{ VK_STRUCTURE_TYPE_FENCE_CREATE_INFO }; VkSemaphoreCreateInfo si{ VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO };
    if (d.n.AllocateCommandBuffers(d.handle, &ai, &s.commands) != VK_SUCCESS || d.n.CreateFence(d.handle, &fi, nullptr, &s.fence) != VK_SUCCESS || d.n.CreateSemaphore(d.handle, &si, nullptr, &s.done) != VK_SUCCESS) { s.commands = VK_NULL_HANDLE; return failed("no command buffer"); }
    if (d.setLoaderData) d.setLoaderData(d.handle, s.commands); else *reinterpret_cast<void**>(s.commands) = d.key;
  }
  if (s.busy) { d.n.WaitForFences(d.handle, 1, &s.fence, VK_TRUE, 2000000000ull); d.n.ResetFences(d.handle, 1, &s.fence); s.busy = false; }
  VkCommandBufferBeginInfo bi{ VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, nullptr, VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT, nullptr }; return d.n.BeginCommandBuffer(s.commands, &bi) == VK_SUCCESS;
}

// Brings the newest traced picture to the GPU, before the commands of the game that show it.
void uploadPicture(Device& d, VkQueue queue) {
  auto family = d.families.find(queue); if (family == d.families.end()) { failed("commands on a queue that was not seen before"); return; }
  if (!(d.queues[family->second].queueFlags & VK_QUEUE_GRAPHICS_BIT) || !g_width || !prepare(d)) return;
  remixapi_MobileFrame f{}; f.structSize = sizeof(f); const bool have = g_wantsPicture && remixapi_mobile_GetFrame(&f) == REMIXAPI_ERROR_CODE_SUCCESS && f.pixels;
  if (have ? d.shown && f.frameIndex == d.shownFrame : !d.shown && d.pictureSet) return;
  const VkDeviceSize most = sizeof(Header) + VkDeviceSize(g_width) * VkDeviceSize(g_height) * 4, bytes = have ? VkDeviceSize(f.width) * f.height * 4 : 0;
  if (sizeof(Header) + bytes > most) return;
  if (d.picture.size < most) {                                         // the game's recorded frames can still use the old one
    if (d.picture.handle) { d.n.DeviceWaitIdle(d.handle); g_injected = true; }
    if (!reserve(d, d.picture, most, false)) { d.ownFailed = true; return; }
    d.pictureSet = setFor(d, d.pictureSet, d.picture.handle); if (!d.pictureSet) return;
  }
  Slot& s = d.uploads[d.nextUpload++ % d.uploads.size()]; if (!ownCommands(d, family->second, s)) return;
  if (!reserve(d, s.staging, most, true)) { d.n.EndCommandBuffer(s.commands); return; }
  const Header h = { { have ? int32_t(f.width) : 0, have ? int32_t(f.height) : 0 }, { 0, 0 }, { int32_t(f.width), int32_t(f.height) }, 0, rpm::upscalerOfPicture() }; std::memcpy(s.staging.map, &h, sizeof(h)); if (have) std::memcpy(s.staging.map + sizeof(h), f.pixels, size_t(bytes));
  VkBufferMemoryBarrier b{ VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER, nullptr, VK_ACCESS_SHADER_READ_BIT, VK_ACCESS_TRANSFER_WRITE_BIT, VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, d.picture.handle, 0, VK_WHOLE_SIZE }; const VkBufferCopy r{ 0, 0, sizeof(h) + bytes };
  d.n.CmdPipelineBarrier(s.commands, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 1, &b, 0, nullptr); d.n.CmdCopyBuffer(s.commands, s.staging.handle, d.picture.handle, 1, &r); std::swap(b.srcAccessMask, b.dstAccessMask);
  d.n.CmdPipelineBarrier(s.commands, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, nullptr, 1, &b, 0, nullptr); d.n.EndCommandBuffer(s.commands);
  VkSubmitInfo si{ VK_STRUCTURE_TYPE_SUBMIT_INFO }; si.commandBufferCount = 1; si.pCommandBuffers = &s.commands; if (d.n.QueueSubmit(queue, 1, &si, s.fence) == VK_SUCCESS) { s.busy = true; d.shown = have; d.shownFrame = f.frameIndex; }
}

// Copies what the last frames made out of the GPU, after the game's own commands. Nothing waits for it.
void readBack(Device& d, VkQueue queue) {
  auto family = d.families.find(queue); if (d.wanted.empty() || family == d.families.end() || !(d.queues[family->second].queueFlags & VK_QUEUE_GRAPHICS_BIT)) return;
  for (auto& r : d.readings) if (r.slot.busy && !r.buffers.empty() && d.n.WaitForFences(d.handle, 1, &r.slot.fence, VK_TRUE, 0) == VK_SUCCESS) {
    VkDeviceSize at = 0; for (auto& [handle, size] : r.buffers) { if (Buffer* b = find(d.buffers, handle); b && b->size == size) { b->copy.assign(r.slot.staging.map + at, r.slot.staging.map + at + size); ++b->written; } at += (size + 15) & ~uint64_t(15); }
    r.buffers.clear();
  }
  auto& r = d.readings[d.nextReading % d.readings.size()]; if (r.slot.busy && !r.buffers.empty()) return;                     // the GPU is behind
  VkDeviceSize total = 0; for (auto it = d.wanted.begin(); it != d.wanted.end();) { Buffer* b = find(d.buffers, *it); if (!b || b->wantedAt + 4 < g_frame || total + b->size > (32u << 20)) { it = d.wanted.erase(it); continue; } r.buffers.push_back({ *it, b->size }); total += (b->size + 15) & ~VkDeviceSize(15); ++it; }
  if (r.buffers.empty() || !ownCommands(d, family->second, r.slot)) { r.buffers.clear(); return; }
  if (!reserve(d, r.slot.staging, total, true)) { r.buffers.clear(); d.n.EndCommandBuffer(r.slot.commands); return; }
  ++d.nextReading; VkMemoryBarrier b{ VK_STRUCTURE_TYPE_MEMORY_BARRIER, nullptr, VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT }; d.n.CmdPipelineBarrier(r.slot.commands, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &b, 0, nullptr, 0, nullptr);
  VkDeviceSize at = 0; for (auto& [handle, size] : r.buffers) { const VkBufferCopy c{ 0, at, size }; d.n.CmdCopyBuffer(r.slot.commands, handle, r.slot.staging.handle, 1, &c); at += (size + 15) & ~uint64_t(15); }
  b.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT; b.dstAccessMask = VK_ACCESS_HOST_READ_BIT; d.n.CmdPipelineBarrier(r.slot.commands, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1, &b, 0, nullptr, 0, nullptr); d.n.EndCommandBuffer(r.slot.commands);
  VkSubmitInfo si{ VK_STRUCTURE_TYPE_SUBMIT_INFO }; si.commandBufferCount = 1; si.pCommandBuffers = &r.slot.commands; if (d.n.QueueSubmit(queue, 1, &si, r.slot.fence) == VK_SUCCESS) r.slot.busy = true; else r.buffers.clear();
}

// Everything that a game sends to the GPU passes here first.
void submitted(Device& d, VkQueue queue, const std::vector<VkCommandBuffer>& all) {
  bool any = false; for (VkCommandBuffer c : all) if (auto it = d.commands.find(c); it != d.commands.end()) any |= !it->second->events.empty();
  if (any) g_reader.run([&] {
    for (uint32_t t : g_deadTextures) mirror::deleteTexture(t); for (uint32_t p : g_deadPrograms) mirror::deleteProgram(p); g_deadTextures.clear(); g_deadPrograms.clear();
    if (g_width) mirror::size(g_width, g_height);
    for (VkCommandBuffer c : all) replay(d, c);
    g_wantsPicture = mirror::wantsPicture(); g_inScene = mirror::pictureInScene() || g_displayInScene > 8;
  });
  uploadPicture(d, queue);
}

// The menu goes over the finished frame, with a pass of the wrapper's own. Returns the semaphore that says when it is there.
VkSemaphore drawMenu(Device& d, VkQueue queue, const Swapchain& chain, VkImage image, const mirror::Menu& menu, const VkPresentInfoKHR& info) {
  auto family = d.families.find(queue); if (menu.pixels.empty() || (family == d.families.end() && !failed("shown on a queue that was not seen before")) || !(d.queues[family->second].queueFlags & VK_QUEUE_GRAPHICS_BIT) || !prepare(d)) return VK_NULL_HANDLE;
  if (d.menuFormat != chain.format) {
    VkAttachmentDescription a{ 0, chain.format, VK_SAMPLE_COUNT_1_BIT, VK_ATTACHMENT_LOAD_OP_LOAD, VK_ATTACHMENT_STORE_OP_STORE, VK_ATTACHMENT_LOAD_OP_DONT_CARE, VK_ATTACHMENT_STORE_OP_DONT_CARE, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR }; VkAttachmentReference r{ 0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL };
    VkSubpassDescription s{}; s.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS; s.colorAttachmentCount = 1; s.pColorAttachments = &r; VkSubpassDependency dep{ VK_SUBPASS_EXTERNAL, 0, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, 0, VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, 0 };
    VkRenderPassCreateInfo ci{ VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO, nullptr, 0, 1, &a, 1, &s, 1, &dep }; if (d.n.CreateRenderPass(d.handle, &ci, nullptr, &d.menuPass) != VK_SUCCESS) return VK_NULL_HANDLE; d.menuFormat = chain.format;
  }
  Slot& s = d.menus[image]; if (!ownCommands(d, family->second, s)) return VK_NULL_HANDLE;
  auto give = [&] { failed("the menu cannot be drawn"); d.n.EndCommandBuffer(s.commands); return VkSemaphore(VK_NULL_HANDLE); };
  if (!s.framebuffer) {
    VkImageViewCreateInfo vi{ VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO }; vi.image = image; vi.viewType = VK_IMAGE_VIEW_TYPE_2D; vi.format = chain.format; vi.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 }; if (d.n.CreateImageView(d.handle, &vi, nullptr, &s.view) != VK_SUCCESS) return give();
    VkFramebufferCreateInfo fi{ VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO }; fi.renderPass = d.menuPass; fi.attachmentCount = 1; fi.pAttachments = &s.view; fi.width = chain.width; fi.height = chain.height; fi.layers = 1; if (d.n.CreateFramebuffer(d.handle, &fi, nullptr, &s.framebuffer) != VK_SUCCESS) return give();
  }
  const VkBuffer before = s.staging.handle; if (!reserve(d, s.staging, sizeof(Header) + menu.pixels.size(), true)) return give();
  if (s.staging.handle != before || !s.set) s.set = setFor(d, s.set, s.staging.handle); if (!s.set) return give();
  const Header h = { { int32_t(chain.turn & 1 ? chain.height : chain.width), int32_t(chain.turn & 1 ? chain.width : chain.height) }, { menu.x, menu.y }, { menu.width, menu.height }, chain.turn, 0 }; std::memcpy(s.staging.map, &h, sizeof(h)); std::memcpy(s.staging.map + sizeof(h), menu.pixels.data(), menu.pixels.size());
  Pass p; p.renderPass = d.menuPass; const VkPipeline pipeline = overlayFor(d, p, VK_SAMPLE_COUNT_1_BIT, 1); if (!pipeline) return give();
  VkRenderPassBeginInfo bi{ VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, nullptr, d.menuPass, s.framebuffer, { { 0, 0 }, { chain.width, chain.height } }, 0, nullptr }; d.n.CmdBeginRenderPass(s.commands, &bi, VK_SUBPASS_CONTENTS_INLINE); drawOverlay(d, s.commands, pipeline, s.set, { { 0, 0 }, { chain.width, chain.height } }, isLinear(chain.format)); d.n.CmdEndRenderPass(s.commands); d.n.EndCommandBuffer(s.commands);
  const std::vector<VkPipelineStageFlags> stages(info.waitSemaphoreCount, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT);
  VkSubmitInfo si{ VK_STRUCTURE_TYPE_SUBMIT_INFO, nullptr, info.waitSemaphoreCount, info.pWaitSemaphores, stages.data(), 1, &s.commands, 1, &s.done }; if (d.n.QueueSubmit(queue, 1, &si, s.fence) != VK_SUCCESS) return VK_NULL_HANDLE;
  s.busy = true; return s.done;
}

void enterSubpass(Device& d, VkCommandBuffer handle, Commands& c, bool first);
#include "vulkan_hooks.inl"

} // namespace

extern "C" void remixVulkanDevice(const RemixVulkanDevice* i) {
  Lock l(g_lock); auto d = std::make_unique<Device>(); d->handle = i->device; d->key = *reinterpret_cast<void**>(i->device); d->gpu = i->gpu; d->setLoaderData = i->setLoaderData;
#define X(name) d->n.name = reinterpret_cast<PFN_vk##name>(i->deviceProc(i->device, "vk" #name));
  RPM_NEXT(X) RPM_SWAPCHAIN(X)
#undef X
#define X(name, vendor) d->n.name = reinterpret_cast<PFN_vk##name##vendor>(i->deviceProc(i->device, "vk" #name)); if (!d->n.name) d->n.name = reinterpret_cast<PFN_vk##name##vendor>(i->deviceProc(i->device, "vk" #name #vendor));
  RPM_LATER(X)
#undef X
  reinterpret_cast<PFN_vkGetPhysicalDeviceMemoryProperties>(i->instanceProc(i->instance, "vkGetPhysicalDeviceMemoryProperties"))(i->gpu, &d->memoryTypes);
  const auto families = reinterpret_cast<PFN_vkGetPhysicalDeviceQueueFamilyProperties>(i->instanceProc(i->instance, "vkGetPhysicalDeviceQueueFamilyProperties")); uint32_t n = 0; families(i->gpu, &n, nullptr); d->queues.resize(n); families(i->gpu, &n, d->queues.data());
  for (uint32_t q = 0; q < i->info->queueCreateInfoCount; ++q) for (uint32_t k = 0; k < i->info->pQueueCreateInfos[q].queueCount; ++k) { VkQueue queue = VK_NULL_HANDLE; if (!i->info->pQueueCreateInfos[q].flags) d->n.GetDeviceQueue(i->device, i->info->pQueueCreateInfos[q].queueFamilyIndex, k, &queue); if (queue) d->families[queue] = i->info->pQueueCreateInfos[q].queueFamilyIndex; }
  g_devices.push_back(std::move(d)); logf("Vulkan: watching the game's device");
}

extern "C" void remixVulkanDeviceGone(VkDevice device) {
  Lock l(g_lock);
  for (auto it = g_devices.begin(); it != g_devices.end(); ++it) if ((*it)->handle == device) {
    Device& d = **it; const Next& n = d.n; n.DeviceWaitIdle(device);
    auto drop = [&](Slot& s) { destroy(d, s.staging); if (s.fence) n.DestroyFence(device, s.fence, nullptr); if (s.done) n.DestroySemaphore(device, s.done, nullptr); if (s.framebuffer) n.DestroyFramebuffer(device, s.framebuffer, nullptr); if (s.view) n.DestroyImageView(device, s.view, nullptr); };
    for (Slot& s : d.uploads) drop(s); for (auto& r : d.readings) drop(r.slot); for (auto& [image, s] : d.menus) drop(s); destroy(d, d.picture); for (auto& [key, p] : d.overlays) if (p) n.DestroyPipeline(device, p, nullptr);
    if (d.menuPass) n.DestroyRenderPass(device, d.menuPass, nullptr); if (d.pool) n.DestroyCommandPool(device, d.pool, nullptr); if (d.ownPool) n.DestroyDescriptorPool(device, d.ownPool, nullptr); if (d.ownLayout) n.DestroyPipelineLayout(device, d.ownLayout, nullptr);
    if (d.ownSetLayout) n.DestroyDescriptorSetLayout(device, d.ownSetLayout, nullptr); if (d.vert) n.DestroyShaderModule(device, d.vert, nullptr); if (d.frag) n.DestroyShaderModule(device, d.frag, nullptr);
    g_devices.erase(it); return;
  }
}

static const std::unordered_map<std::string, PFN_vkVoidFunction>& allHooks() { static const auto all = hooks(); return all; }
extern "C" PFN_vkVoidFunction remixVulkanProc(const char* name) { const auto& all = allHooks(); const auto it = all.find(name); return it == all.end() ? nullptr : it->second; }
extern "C" PFN_vkVoidFunction remixVulkanGuarded(const char* name, PFN_vkVoidFunction real) { const auto it = guards().find(name); if (it == guards().end()) return nullptr; *it->second.real = real; return it->second.call; }
extern "C" const char* const* remixVulkanNames(uint32_t* count) {
  static const std::vector<const char*> names = [] { std::vector<const char*> n; for (auto& [name, function] : allHooks()) n.push_back(name.c_str()); return n; }();
  *count = uint32_t(names.size()); return names.data();
}
