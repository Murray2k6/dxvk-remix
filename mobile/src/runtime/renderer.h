// Vulkan ray query path tracer behind the Remix API. One frame in flight; every method runs under the API lock.
#pragma once
#include <array>
#include <chrono>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>
#include <vulkan/vulkan.h>
#include "bvh.h"
#include "numos_sky.h"
#include "fog.h"
#include "super_resolution.h"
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
  uint32_t pins = 0; bool dead = false;  // kept for an export after the game has destroyed it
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
  uint32_t pins = 0; bool dead = false;
};

// A picture on its way back from the GPU.
struct TextureRead {
  Texture* texture = nullptr;
  Buffer buffer;
  Image between;                         // for formats that have to be unpacked
  uint64_t frame = 0;                    // the one that copies it. 0: not yet
  bool failed = false, swap = false;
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
  uint32_t large[4];                     // the picture that GSR 2 makes: its size, and where it begins in the output
  float lamps[4], lampsMore[4], fogMedium[4], fogScatter[4], fogReach[4], fogNoise[4], fogNoiseMore[4], focus[4], matter[4], water[4], murk[4], waves[4], eyes[4], cache[4]; uint32_t debug[4]; float debugRange[4], debugMore[4]; uint32_t debugAt[4]; float grade[3][4];   // see common.glsl
};
static_assert(sizeof(GpuSurface) == 80 && sizeof(GpuMaterial) == 128 && sizeof(GpuLight) == 96, "std430 layouts");

enum : uint32_t { kNoTexture = 0xffffffffu, kAlphaOpaque = 0, kAlphaTest = 1, kAlphaBlend = 2, kAlphaAdditive = 3,
                  kMatClampU = 4, kMatClampV = 8, kMatAlbedoLinear = 16, kMatNearest = 32, kMatUnlit = 64, kMatGlow = 128, kMatPremultiplied = 256, kMatHexTiling = 512, kMatWater = 1024, kMatEye = 65536, kMatViewModel = 131072, kMatGround = 2048, kMatSharp = 4096, kMatScreen = 8192, kMatTerrain = 16384 /* only the CPU tells these apart */, kMatParticle = 32768,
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
  bool superResolution = false;          // Remix Plus SR makes the large picture, and not Snapdragon GSR 2
  float sharpness = 0.5f;                // of Remix Plus SR
  uint32_t largeWidth = 0, largeHeight = 0;   // the size of the picture that an upscaler makes of the one in full detail, or of the traced one (0: not)
  bool still = false;                    // the camera has not moved
  bool pick = false; uint32_t pickX = 0, pickY = 0;   // asks which material the eye sees at this pixel
  bool fog = false;                      // light the volume of fog
  bool seen = false;                     // keep what the eye sees for seenSurfaces()
  bool debugFresh = false;               // starts to collect values for the debug view from the beginning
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
  bool readTriangle(const Mesh& mesh, size_t surface, uint32_t triangle, Vertex (&out)[3]) const;
  // Data holds all mips, tightly packed. With one mip of an uncompressed format, the chain is generated.
  Texture* createTexture(uint32_t w, uint32_t h, uint32_t mips, VkFormat format, const void* data, size_t size);
  void destroyTexture(Texture* texture);
  bool formatSupported(VkFormat format) const;

  void waitIdle() { finishFrame(); }
  // Copies for a capture. The GPU has to be idle, and a texture has to have been drawn with once.
  bool readMesh(const Mesh& mesh, std::vector<Vertex>& vertices, std::vector<uint32_t>& indices);
  bool readTexture(const Texture& texture, uint32_t& width, uint32_t& height, std::vector<uint8_t>& rgba);
  // Pinned meshes and textures stay until they are unpinned, also when they are destroyed meanwhile.
  void pin(Mesh* mesh) { ++mesh->pins; }
  void pin(Texture* texture) { ++texture->pins; }
  void unpin(Mesh* mesh);
  void unpin(Texture* texture);
  // Reads a texture back along with the next frames, a few of them per frame, so that nothing has to wait for the GPU.
  std::shared_ptr<TextureRead> readLater(Texture* texture);
  bool endOfRead(const TextureRead& read) const { return read.failed || m_soft || m_lost || (read.frame && m_done.index >= read.frame); }
  bool takeRead(TextureRead& read, uint32_t& width, uint32_t& height, std::vector<uint8_t>& rgba);
  void endRead(TextureRead& read);
  SkyStatus skyStatus() const { return m_sky ? m_sky->status() : SkyStatus(); }
  const Meter& meter() const { return m_meter; }
  void buildMeshes(uint32_t triangleBudget);           // starts the frame: picks the meshes to build this time
  void buildNow(Mesh* mesh);                           // before all others, for this frame
  bool render(FrameInput& input);
  // What the last frame saw, as in SeenSurfaces of particles.h. Null when that frame was not asked for it.
  const uint32_t* seenSurfaces(uint32_t& width, uint32_t& height) const;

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
  // The same for Remix Plus SR.
  bool superResolutionReady(bool wait);
  bool superResolutionSupported();
  // The shaders that the settings can need beside those of every frame.
  struct Prewarm { bool tagged = false, detail = false, fog = false, upscaler = false, superResolution = false; };
  void prewarm(const Prewarm& wish, bool wait);
  bool shadersKept() const;                                             // the shaders of the last run are there, so the start is quick
  bool buildingFog() const { return m_fog && m_fog->building(); }
  bool buildingTagged() const { return m_taggedBuild != nullptr; }      // the shaders for marked surfaces are on their way
  uint32_t submittedDetail() const { return m_pending.detailWidth; }   // the width of that frame's picture in full detail, or of the one that GSR 2 makes, or 0
  void buildGently() { m_gentle = true; }                               // for a GPU that gave up: one tree after the other, and simple ones
  float gpuMs() const { return m_gpuMs; }
  // How long each step of the last frame took on the GPU, in the order of the frame.
  const std::vector<std::pair<const char*, float>>& stepTimes() const { return m_stepMs; }
  // After the GPU gave up: the step it was in, and what the driver reports.
  std::string trouble() const;
  const std::string& error() const { return m_error; }   // the last call that failed, and with what
  uint64_t memoryBytes() const { return m_memoryBytes; }
  uint32_t pendingBuilds() const { return uint32_t(m_unbuilt.size()); }
  uint32_t maxTextures() const { return m_maxTextures; }

private:
  struct Range { VkDeviceSize offset, size; };
  struct Block { VkDeviceMemory memory; VkDeviceSize size; void* map; std::vector<Range> free; };
  struct Pool { uint32_t type; bool image; std::vector<Block> blocks; };
  struct Upload { Texture* texture; Buffer staging; std::vector<VkBufferImageCopy> regions; bool generate; };
  struct FrameId { uint64_t index = 0; uint32_t width = 0, height = 0, detailWidth = 0, detailHeight = 0, detailAt = 0, seenAt = 0; };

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
  // Marks the end of a step of the frame on the GPU.
  void step(const char* name);
  std::string stepOnGpu() const;
  std::string driverFault() const;
  void later(std::function<void()> fn) { m_trash.push_back(std::move(fn)); }
  void recordUploads();
  void recordReads();
  std::vector<std::shared_ptr<TextureRead>> m_reads;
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

  // The steps of the frame that the GPU has, each with a time from the GPU itself.
  static constexpr uint32_t kMostSteps = 190;
  std::vector<const char*> m_steps;
  std::vector<std::pair<const char*, float>> m_stepMs;
  std::unique_ptr<std::mutex> m_stepLock = std::make_unique<std::mutex>();
  uint64_t m_lastTick = 0;                                              // when the frame before ended
  // What the driver can say about a lost device, and which buffers had which addresses.
  PFN_vkGetDeviceFaultInfoEXT m_faultInfo = nullptr;
  struct Held { VkDeviceSize size; uint64_t freed; VkBufferUsageFlags usage; };
  std::map<VkDeviceAddress, Held> m_addresses;

  VkCommandPool m_cmdPool = VK_NULL_HANDLE; VkCommandBuffer m_cmd = VK_NULL_HANDLE; std::vector<VkCommandBuffer> m_cmds; size_t m_cmdUsed = 0; VkFence m_fence = VK_NULL_HANDLE; VkQueryPool m_queries = VK_NULL_HANDLE;
  VkDescriptorSetLayout m_setLayout = VK_NULL_HANDLE; VkPipelineLayout m_layout = VK_NULL_HANDLE; VkDescriptorPool m_descPool = VK_NULL_HANDLE; VkDescriptorSet m_sets[2]{};
  VkSampler m_samplers[8]{};
  std::shared_ptr<PipelineBuild> m_build, m_taggedBuild; void start(PipelineBuild& build); bool readyTagged(bool detail, bool wait); bool m_taggedFailed = false;
  VkPipeline m_taggedTrace = VK_NULL_HANDLE, m_taggedDetail[2]{}; std::chrono::steady_clock::time_point m_submitted{}; bool m_pipelinesReady = false;
  VkPipeline m_trace = VK_NULL_HANDLE, m_temporal = VK_NULL_HANDLE, m_compose[2]{}, m_bloom[4]{}, m_detail[2]{}; std::array<VkPipeline, 5> m_atrous{};

  bool m_gentle = false;
  bool m_soft = false, m_images = true; Arena m_scene, m_texels; uint32_t m_tablesAt = 0, m_tablesWords = 0; Buffer m_screen; std::vector<uint32_t> m_textureTable; bool m_full = false;
  uint32_t m_width = 0, m_height = 0; VkDeviceSize m_outputBytes[2] = {}; bool m_resized = false;
  std::unique_ptr<SuperResolution> m_super;
  std::unique_ptr<Upscaler> m_upscaler; std::unique_ptr<Fog> m_fog; bool m_fogOn = false; bool m_wasUpscaled = false;
  std::unique_ptr<NumosSky> m_sky; Image m_environment, m_cloudShadow; float m_radianceScale = 1, m_pendingScale = 1; Meter m_meter;
  Image m_light, m_albedo, m_base, m_normal[2], m_motion, m_history[2], m_ping, m_pong; bool m_imagesNew = false;
  Image m_oldNormal, m_oldHistory; Buffer m_oldScreen; uint32_t m_oldWidth = 0, m_oldHeight = 0;   // the light of the last frame, when that had another size
  Buffer m_output[2], m_frameBuf, m_surfaceBuf, m_materialBuf, m_lightBuf, m_instanceBuf, m_scratch, m_tlasBuf, m_lightCache;
  bool m_cacheNew = false;
  VkPipeline m_debug[2]{};                                              // the debug views, after an even or an odd number of denoiser passes
  std::shared_ptr<PipelineBuild> m_debugBuild;
  uint32_t m_debugFrames[2]{};                                          // that each output has collected
  bool readyDebug(bool wait);
  VkAccelerationStructureKHR m_tlas = VK_NULL_HANDLE; VkDeviceSize m_tlasSize = 0;

  std::vector<Mesh*> m_unbuilt, m_building; std::vector<Upload> m_uploads; std::vector<uint32_t> m_freeSlots; std::vector<std::function<void()>> m_trash;
  uint32_t m_picked = 0, m_pickAt = 0; uint64_t m_pickedFrame = 0;
  FrameId m_done, m_pending; uint64_t m_next = 1; bool m_inFlight = false, m_lost = false, m_stuck = false, m_resetHistory = true; float m_gpuMs = 0; std::string m_error;
};

void logf(const char* fmt, ...) __attribute__((format(printf, 1, 2)));

} // namespace rpm
