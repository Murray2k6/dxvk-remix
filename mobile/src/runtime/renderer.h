// Vulkan ray query path tracer behind the Remix API. One frame in flight; every method runs under the API lock.
#pragma once
#include <array>
#include <chrono>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>
#include <vulkan/vulkan.h>
#include "bvh.h"
#include "numos_sky.h"
#include "upscaler.h"

namespace rpm {

enum class MemKind { Gpu, Upload, Readback };

struct Allocation { VkDeviceMemory memory = VK_NULL_HANDLE; VkDeviceSize offset = 0, size = 0; void* map = nullptr; uint32_t pool = 0, block = 0; };
struct Buffer { VkBuffer handle = VK_NULL_HANDLE; VkDeviceAddress address = 0; void* map = nullptr; VkDeviceSize size = 0; Allocation mem; };
struct Image { VkImage handle = VK_NULL_HANDLE; VkImageView view = VK_NULL_HANDLE; Allocation mem; };

struct Vertex { float pos[3]; uint32_t normal; float uv[2]; uint32_t color; uint32_t pad; };
static_assert(sizeof(Vertex) == 32, "matches VertexRef in pathtrace.comp");

struct SurfaceRange { uint32_t firstVertex, vertexCount, firstIndex, indexCount; };

struct Mesh {
  Buffer geometry;                       // vertices, then indices
  VkDeviceSize indexOffset = 0;
  std::vector<SurfaceRange> surfaces;
  Buffer asBuffer;
  VkAccelerationStructureKHR blas = VK_NULL_HANDLE;
  VkDeviceAddress blasAddress = 0;
  uint32_t triangles = 0;
  bool ready = false;                    // rays can hit it
  // Where the shader finds the vertices and indices: addresses and bytes with ray tracing hardware, words of the scene buffer without.
  uint64_t vertexBase = 0, indexBase = 0; uint32_t vertexStep = 32, indexStep = 4;
  std::vector<Vertex> softVertices; std::vector<uint32_t> softIndices;   // until the tree is built
  uint32_t nodesAt = 0, trianglesAt = 0, words = 0, root = Tree::kNone; Box bounds;
};

struct Texture {
  Image image;
  VkFormat format = VK_FORMAT_UNDEFINED;
  uint32_t width = 0, height = 0, mips = 1, slot = 0;
  bool linear = false;                   // the format decodes sRGB, or the data is linear
  uint32_t texelsAt = 0, texelWords = 0; bool srgb = false;  // without ray tracing hardware
};

struct GpuSurface  { uint32_t vertices[2], indices[2], material, flags, pad[2]; float prev[3][4]; };
struct GpuMaterial { float albedo[4], tint[4], emissive[4]; float roughness, metallic, alphaRef, vertexColor; uint32_t texAlbedo, texEmissive, texRoughness, texMetallic, flags, texNormal = kNone; float seconds = 0, hexCells = 0; static constexpr uint32_t kNone = 0xffffffffu; float uvRow0[4], uvRow1[4]; };
struct GpuLight    { float posRadius[4], radianceType[4], dir[4], xAxis[4], yAxis[4], shapeDir[4]; };
struct GpuFrame {
  float camToWorld[16], prevViewProj[16], projXY[4], camera[4], skyZenith[4], skyHorizon[4], params[4];
  uint32_t size[4], counts[4];
  float worldUp[4];
  float skySun[4], skyMoon[4];           // towards the light; the fourth of skySun scales positions to the cloud shadow map
  float meter[4];                        // auto exposure: weight of the middle, sky brightness that starts and ends to count, weight of the sky
  float lens[4], glow[4], surface[4], surface2[4]; uint32_t modes[4];   // see common.glsl
  uint32_t tables[4], soft[4];           // without ray tracing hardware: where things begin in the scene buffer
  uint32_t detail[4];                    // the picture in full detail: its size, and where it begins in the output
  uint32_t pick[4];                      // the pixel whose material is asked for, and where the answer goes
  float jitter[4];                       // see common.glsl
  uint32_t before[4];                    // the traced size of the last frame, when it was another one
};
static_assert(sizeof(GpuSurface) == 80 && sizeof(GpuMaterial) == 128 && sizeof(GpuLight) == 96, "std430 layouts");

enum : uint32_t { kNoTexture = 0xffffffffu, kAlphaOpaque = 0, kAlphaTest = 1, kAlphaBlend = 2, kAlphaAdditive = 3,
                  kMatClampU = 4, kMatClampV = 8, kMatAlbedoLinear = 16, kMatNearest = 32, kMatUnlit = 64, kMatGlow = 128, kMatPremultiplied = 256, kMatHexTiling = 512, kMatWater = 1024, kMatGround = 2048, kMatSharp = 4096, kMatScreen = 8192,
                  kMaskWorld = 1, kMaskSky = 2, kMaskAdditive = 4, kMaskEye = 16 /* what the eye's own rays look for */, kMaskNumos = 8 /* what every NUMOS ray looks for */, kFlagHasSky = 1, kFlagHasAdditive = 2, kFlagReset = 4, kFlagNumos = 8, kModeDirect = 1, kModeIndirect = 2, kModeRoulette = 4, kModeWhite = 8 };

struct InstanceInput {
  Mesh* mesh; uint32_t firstSurface; float transform[3][4]; uint32_t mask; bool opaque, doubleSided;
};
struct FrameInput {
  GpuFrame frame;                        // size and counts are completed by render()
  std::vector<GpuSurface> surfaces; std::vector<GpuMaterial> materials; std::vector<GpuLight> lights; std::vector<InstanceInput> instances;
  uint32_t width, height, denoisePasses;
  uint32_t detailWidth = 0, detailHeight = 0; // the size in which surfaces are drawn once more, with the light of the traced picture (0: not)
  bool sync;
  bool upscale = false, still = false;   // Snapdragon GSR 2 makes the picture of the size detailWidth x detailHeight. still: the camera has not moved
  bool pick = false; uint32_t pickX = 0, pickY = 0;   // asks which material the eye sees at this pixel
  bool tagged = false;                   // some material needs the larger version of the shaders
  uint32_t care = 0;                     // how often this GPU gave up before: the more, the smaller the jobs it gets
  bool numos = false; SkyInput sky;      // the sky's camera, settings and weather
  float exposure = 1;                    // the picture is multiplied by this
  int fallbackLight = -1;                // index of a distant light to leave out when the sky has a sun of its own
};

// What the newest finished frame measured for auto exposure, in units of the scene's light.
struct Meter { bool valid = false; float mean = 0, coverage = 0; };

// hardware: the GPU has ray queries. Otherwise the box trees of bvh.h are walked in a compute shader, which any Vulkan GPU can do.
struct DeviceInfo { bool supported = false, hardware = false, images = false; std::string name, missing; uint32_t apiVersion = 0, vendorId = 0, deviceId = 0, maxTextures = 0; };

class Renderer {
public:
  static DeviceInfo probe();
  bool init(std::string& error);
  void shutdown();
  // Where finished shaders are kept, so that the next start does not have to build them again.
  static void setCacheFile(const std::string& path);
  static void leaveRayHardware();        // from the next start on
  // Builds the shaders on threads of its own, because a phone can take many seconds for them. The first call starts that.
  // Returns whether render() can be called.
  bool ready(bool wait);
  // Returns whether the GPU is done with the last frame, after waiting for it for up to this long.
  bool idleWithin(uint32_t milliseconds);
  bool lost() const { return m_lost; }
  // Returns whether the GPU never came back from a frame. Nothing may wait for it any more, not even to clean up.
  bool stuck() const { return m_stuck; }
  bool hardware() const { return !m_soft; }

  Mesh* createMesh(const std::vector<Vertex>& vertices, const std::vector<uint32_t>& indices, std::vector<SurfaceRange> surfaces);
  void destroyMesh(Mesh* mesh);
  bool readMesh(const Mesh& mesh, std::vector<Vertex>& vertices, std::vector<uint32_t>& indices) const;   // of a mesh with one surface
  // Data holds all mips, tightly packed. With one mip of an uncompressed format, the chain is generated.
  Texture* createTexture(uint32_t w, uint32_t h, uint32_t mips, VkFormat format, const void* data, size_t size);
  void destroyTexture(Texture* texture);
  bool formatSupported(VkFormat format) const;

  void waitIdle() { finishFrame(); }
  // Copies for a capture. The GPU has to be idle, and a texture has to have been drawn with once.
  bool readMesh(const Mesh& mesh, std::vector<Vertex>& vertices, std::vector<uint32_t>& indices);
  bool readTexture(const Texture& texture, uint32_t& width, uint32_t& height, std::vector<uint8_t>& rgba);
  SkyStatus skyStatus() const { return m_sky ? m_sky->status() : SkyStatus(); }
  const Meter& meter() const { return m_meter; }
  void buildMeshes(uint32_t triangleBudget);           // starts the frame: picks the meshes to build this time
  bool render(FrameInput& input);

  const void* framePixels() const { return m_done.index ? static_cast<const uint32_t*>(m_output[m_done.index & 1].map) + m_done.detailAt : nullptr; }
  uint32_t frameWidth() const { return m_done.detailAt ? m_done.detailWidth : m_done.width; }
  uint32_t frameHeight() const { return m_done.detailAt ? m_done.detailHeight : m_done.height; }
  uint64_t frameIndex() const { return m_done.index; }
  uint64_t submittedFrame() const { return m_next - 1; }
  // Returns whether the frame that asked for a pixel's material is done. The answer is the material's number in that frame plus one.
  // It is 0 when nothing is there.
  bool picked(uint64_t frame, uint32_t& material) const { material = m_picked; return m_pickedFrame == frame; }
  // Whether Snapdragon GSR 2 can be used. The first call starts to build its shaders.
  bool upscalerReady(bool wait);
  bool upscalerSupported();
  bool buildingTagged() const { return m_taggedBuild != nullptr; }      // the shaders for marked surfaces are on their way
  uint32_t submittedDetail() const { return m_pending.detailWidth; }   // the width in which rays draw the surfaces of that frame once more, or 0
  void buildGently() { m_gentle = true; }                               // for a GPU that gave up: one tree after the other, and simple ones
  float gpuMs() const { return m_gpuMs; }
  const std::string& error() const { return m_error; }   // the last call that failed, and with what
  uint64_t memoryBytes() const { return m_memoryBytes; }
  uint32_t pendingBuilds() const { return uint32_t(m_unbuilt.size()); }
  uint32_t maxTextures() const { return m_maxTextures; }

private:
  struct Range { VkDeviceSize offset, size; };
  struct Block { VkDeviceMemory memory; VkDeviceSize size; void* map; std::vector<Range> free; };
  struct Pool { uint32_t type; bool image; std::vector<Block> blocks; };
  struct Upload { Texture* texture; Buffer staging; std::vector<VkBufferImageCopy> regions; bool generate; };
  struct FrameId { uint64_t index = 0; uint32_t width = 0, height = 0, detailWidth = 0, detailHeight = 0, detailAt = 0; };

  bool check(VkResult r, const char* what);
  bool allocate(const VkMemoryRequirements& req, MemKind kind, bool image, Allocation& out);
  void release(Allocation& a);
  bool createBuffer(VkDeviceSize size, VkBufferUsageFlags usage, MemKind kind, Buffer& out, VkDeviceSize alignment = 0);
  void destroyBuffer(Buffer& b);
  bool createImage(uint32_t w, uint32_t h, uint32_t mips, VkFormat format, VkImageUsageFlags usage, Image& out);
  void destroyImage(Image& i);
  bool reserve(Buffer& b, VkDeviceSize size, VkBufferUsageFlags usage, MemKind kind, VkDeviceSize alignment = 0);
  struct PipelineBuild;
  bool createLayouts();
  uint64_t frameTimeLeft() const;
  bool resize(uint32_t w, uint32_t h);
  void dropOldImages();
  void writeFrameDescriptors();
  void finishFrame();
  void later(std::function<void()> fn) { m_trash.push_back(std::move(fn)); }
  void recordUploads();
  bool recordBlasBuilds();
  bool recordTlas(const FrameInput& input);
  bool beginSky(FrameInput& input);
  // Without ray tracing hardware, two large buffers hold the whole scene. These hand out parts of them, in words. ~0u when it is full.
  struct Arena { Buffer buffer; std::vector<std::pair<uint32_t, uint32_t>> free; uint32_t words = 0; };
  uint32_t take(Arena& a, uint32_t words); void give(Arena& a, uint32_t at, uint32_t words); uint32_t* wordsOf(Arena& a) { return static_cast<uint32_t*>(a.buffer.map); }
  bool submitPiece(bool bindSet = true); uint32_t piecesFor(const FrameInput& input) const;
  void buildTrees(uint32_t triangleBudget); Texture* createTexels(uint32_t w, uint32_t h, VkFormat format, const uint8_t* data); bool fillTables(FrameInput& input);
  void barrier(VkPipelineStageFlags src, VkAccessFlags srcAccess, VkPipelineStageFlags dst, VkAccessFlags dstAccess);

  VkInstance m_instance = VK_NULL_HANDLE; VkPhysicalDevice m_phys = VK_NULL_HANDLE; VkDevice m_dev = VK_NULL_HANDLE;
  VkQueue m_queue = VK_NULL_HANDLE; uint32_t m_family = 0;
  VkPhysicalDeviceMemoryProperties m_memProps{}; VkPhysicalDeviceProperties m_props{};
  VkDeviceSize m_scratchAlign = 256; uint32_t m_maxTextures = 0;
  std::vector<Pool> m_pools; uint64_t m_memoryBytes = 0;

  PFN_vkCreateAccelerationStructureKHR m_createAS = nullptr; PFN_vkDestroyAccelerationStructureKHR m_destroyAS = nullptr;
  PFN_vkGetAccelerationStructureBuildSizesKHR m_asSizes = nullptr; PFN_vkCmdBuildAccelerationStructuresKHR m_buildAS = nullptr;
  PFN_vkGetAccelerationStructureDeviceAddressKHR m_asAddress = nullptr;
  PFN_vkGetBufferDeviceAddress m_bufferAddress = nullptr; // not exported by libvulkan.so before Android 13

  VkCommandPool m_cmdPool = VK_NULL_HANDLE; VkCommandBuffer m_cmd = VK_NULL_HANDLE; std::vector<VkCommandBuffer> m_cmds; size_t m_cmdUsed = 0; VkFence m_fence = VK_NULL_HANDLE; VkQueryPool m_queries = VK_NULL_HANDLE;
  VkDescriptorSetLayout m_setLayout = VK_NULL_HANDLE; VkPipelineLayout m_layout = VK_NULL_HANDLE; VkDescriptorPool m_descPool = VK_NULL_HANDLE; VkDescriptorSet m_sets[2]{};
  VkSampler m_samplers[8]{};
  std::shared_ptr<PipelineBuild> m_build, m_taggedBuild; void start(PipelineBuild& build); bool readyTagged(bool detail, bool wait); bool m_taggedFailed = false;
  VkPipeline m_taggedTrace = VK_NULL_HANDLE, m_taggedDetail[2]{}; std::chrono::steady_clock::time_point m_submitted{}; bool m_pipelinesReady = false;
  VkPipeline m_trace = VK_NULL_HANDLE, m_temporal = VK_NULL_HANDLE, m_compose[2]{}, m_bloom[4]{}, m_detail[2]{}; std::array<VkPipeline, 5> m_atrous{};

  bool m_gentle = false;
  bool m_soft = false, m_images = true; Arena m_scene, m_texels; uint32_t m_tablesAt = 0, m_tablesWords = 0; Buffer m_screen; std::vector<uint32_t> m_textureTable; bool m_full = false;
  uint32_t m_width = 0, m_height = 0; VkDeviceSize m_outputBytes[2] = {}; bool m_resized = false;
  std::unique_ptr<Upscaler> m_upscaler; bool m_wasUpscaled = false;
  std::unique_ptr<NumosSky> m_sky; Image m_environment, m_cloudShadow; float m_radianceScale = 1, m_pendingScale = 1; Meter m_meter;
  Image m_light, m_albedo, m_base, m_normal[2], m_motion, m_history[2], m_ping, m_pong; bool m_imagesNew = false;
  Image m_oldNormal, m_oldHistory; Buffer m_oldScreen; uint32_t m_oldWidth = 0, m_oldHeight = 0;   // the light of the last frame, when that had another size
  Buffer m_output[2], m_frameBuf, m_surfaceBuf, m_materialBuf, m_lightBuf, m_instanceBuf, m_scratch, m_tlasBuf;
  VkAccelerationStructureKHR m_tlas = VK_NULL_HANDLE; VkDeviceSize m_tlasSize = 0;

  std::vector<Mesh*> m_unbuilt, m_building; std::vector<Upload> m_uploads; std::vector<uint32_t> m_freeSlots; std::vector<std::function<void()>> m_trash;
  uint32_t m_picked = 0, m_pickAt = 0; uint64_t m_pickedFrame = 0;
  FrameId m_done, m_pending; uint64_t m_next = 1; bool m_inFlight = false, m_lost = false, m_stuck = false, m_resetHistory = true; float m_gpuMs = 0; std::string m_error;
};

void logf(const char* fmt, ...) __attribute__((format(printf, 1, 2)));

} // namespace rpm
