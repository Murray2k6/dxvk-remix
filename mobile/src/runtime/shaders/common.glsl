// Shared by every pass. Layouts match the Gpu* structs in renderer.cpp.
#extension GL_EXT_nonuniform_qualifier : require
#ifndef SOFT_RT
#extension GL_EXT_buffer_reference : require
#extension GL_EXT_buffer_reference_uvec2 : require
#endif
#extension GL_EXT_samplerless_texture_functions : require

const float PI = 3.14159265358979;
const uint NO_TEXTURE = 0xffffffffu;

const uint ALPHA_OPAQUE = 0u, ALPHA_TEST = 1u, ALPHA_BLEND = 2u, ALPHA_ADDITIVE = 3u;
const uint MAT_ALPHA_MASK = 3u, MAT_CLAMP_U = 4u, MAT_CLAMP_V = 8u, MAT_ALBEDO_LINEAR = 16u, MAT_NEAREST = 32u,
  MAT_UNLIT = 64u, MAT_GLOW = 128u, MAT_PREMULTIPLIED = 256u,   // shows its own colors whatever the light is; its bright parts give light
  MAT_HEX_TILING = 512u, MAT_WATER = 1024u, MAT_GROUND = 2048u,  // hides that it repeats; has waves and mirrors; is painted onto what lies under it
  MAT_EYE = 65536u, MAT_VIEW_MODEL = 131072u,                    // is an eye; is a hand or a weapon in front of the camera
  MAT_SHARP = 4096u, MAT_SCREEN = 8192u, MAT_PARTICLE = 32768u;                      // motion does not blur it; shows the world as another camera sees it; fades in front of surfaces
const uint MASK_WORLD = 1u, MASK_SKY = 2u, MASK_ADDITIVE = 4u, MASK_EYE = 16u;   // the eye has a mask of its own: some objects cast no shadow, others show only in reflections
const uint MODE_DIRECT = 1u, MODE_INDIRECT = 2u, MODE_ROULETTE = 4u, MODE_WHITE = 8u;
const uint FLAG_HAS_SKY = 1u, FLAG_HAS_ADDITIVE = 2u, FLAG_RESET = 4u, FLAG_NUMOS = 8u;

struct Surface { uvec2 vertices; uvec2 indices; uint material; uint flags; uint pad0, pad1; vec4 prev0, prev1, prev2; };
struct Material { vec4 albedo; vec4 tint; vec4 emissive; float roughness, metallic, alphaRef, vertexColor; uint texAlbedo, texEmissive, texRoughness, texMetallic; uint flags, texNormal; float seconds, hexCells; vec4 uvRow0, uvRow1; };
struct Light { vec4 posRadius; vec4 radianceType; vec4 dir; vec4 xAxis; vec4 yAxis; vec4 shapeDir; };

layout(set = 0, binding = 0, std140) uniform Frame {
  mat4 camToWorld;
  mat4 prevViewProj;
  vec4 projXY;       // p00, p11, p20, p21 of the D3D9/GL-layout projection
  vec4 camera;       // x = clip w per view z, y = tan of half a pixel, z = p30, w = p31
  vec4 skyZenith;    // rgb linear radiance
  vec4 skyHorizon;
  vec4 params;       // exposure, sky texture brightness, max history, emissive scale
  uvec4 size;        // width, height, bounces, samples per pixel
  uvec4 counts;      // local lights, distant lights, frame index, FLAG_*
  vec4 worldUp;
  vec4 skySun;       // towards the sun; w = scale from world units to the cloud shadow map
  vec4 skyMoon;      // towards the brightest moon
  vec4 meter;        // weight of the middle, sky brightness that starts and ends to count, weight of the sky
  vec4 lens;         // chromatic aberration and what is left of it in the middle, vignette darkness and radius
  vec4 glow;         // vignette softness, bloom strength and threshold, the brightest that one bounce may add
  vec4 surface;      // scale and bias of the roughness, then of the metalness
  vec4 surface2;     // scale and bias of the color, how far the camera sees (0: everywhere), the most likely that a path goes on
  uvec4 modes;       // MODE_*, the debug view, bounces before a path may end early, how far the bloom reaches
  uvec4 tables;      // without ray tracing hardware: where surfaces, materials, lights and instances begin in the scene buffer
  uvec4 soft;        // the same for the upper tree: its first link, its nodes, and the table of textures
  uvec4 detail;      // width and height of the picture in full detail, and where it begins in the output (0: none); w: the motion blur, a share of the way between two frames, in 1/1000000
  uvec4 pick;        // the pixel whose material is asked for, and where the answer goes in the output (0: nothing is asked); w: where to keep what the eye sees at every fourth pixel (0: nowhere)
  vec4 jitter;       // by how much each ray misses the middle of its pixel (for GSR 2), how much larger the pixels of the screen are, and the near plane that GSR 2 is told
  uvec4 before;      // width and height of the last frame, when it was traced in another size (0: it was not)
  uvec4 large;       // width and height of the picture that an upscaler makes, where it begins in the output (0: none), and the height for which textures are read
  vec4 lamps;        // glow textures: the brightness where the glow starts, how far it fades in, its strength, and the exponent for bright parts
  vec4 lampsMore;    // how much of the glow only warm colors have; the share of the distance over which particles fade in front of a surface; how strongly textures become materials
  vec4 fogMedium;    // how much light the fog takes along the unit of the game, and how far it scatters ahead
  vec4 fogScatter;   // the share of that light that it scatters, and the strength of the sun in it
  vec4 fogReach;     // how far the grid reaches (0: no fog), the exponent of its slices, the height of the atmosphere (0: endless), and the weight of a new sample
  vec4 fogNoise;     // the noise's frequency (0: none), what each octave multiplies its strength and its frequency by, and the density
  vec4 fogNoiseMore; // the exponent of the noise, its octaves, its time, and -1 for a world upside down
  vec4 focus;        // depth of field: the distance in focus, the blur of what is endlessly far away in pixels (0: off), the largest blur, and how bright the middle of a blur disk is
  vec4 matter;       // how much of the usual reflection surfaces have that are no metal, and at a flat angle; the strength of normal maps, and how hard hidden repetition changes between its cells
  vec4 water;        // under water: the height of its surface, meters per unit (0: off), the strength of the caustics, and what is left of the sun
  vec4 murk;         // the light that a meter of water takes, and how fine the caustics are
  vec4 waves;        // the time of the caustics; the strength and the speed of the waves, and how many there are
  vec4 eyes;         // the radius of the iris in its texture, how deep it lies, the brightness of the white, and the reflection
  vec4 cache;        // the light cache: how fine its cells are (0: off), the most samples, the frames after which a cell is forgotten, and the fewest samples that count
  uvec4 debug;       // debug views: which group of views is shown together (0: one view), the display (rtx.debugView.displayType), the channel for a color map, and whether the eye's curve is applied
  vec4 debugRange;   // the smallest and the largest value, and the same in stops
  vec4 debugMore;    // how much of the view lies over the picture (0: it takes its place), steps of the values (0: none), the most frames to collect, and how (0 average, 1 smallest, 2 largest)
  uvec4 debugAt;     // where the collected values, the new and the last waveform begin in the output (0: off), and the frames collected so far
  vec4 grade[3];     // the rows of the color grade, and the contrast at the end of the first
} F;

#ifdef SOFT_RT
// A phone may allow only four buffers per shader, so everything about the scene is in one.
layout(set = 0, binding = 2, std430) readonly buffer Scene  { uint scene[]; };
layout(set = 0, binding = 3, std430) readonly buffer Texels { uint texels[]; };
vec4 sceneVec4(uint at) { return uintBitsToFloat(uvec4(scene[at], scene[at + 1u], scene[at + 2u], scene[at + 3u])); }
uint surfaceMaterial(uint i) { return scene[F.tables.x + i * 20u + 4u]; }
Surface surfaceAt(uint i) {
  uint at = F.tables.x + i * 20u;
  return Surface(uvec2(scene[at], scene[at + 1u]), uvec2(scene[at + 2u], scene[at + 3u]), scene[at + 4u], scene[at + 5u], 0u, 0u, sceneVec4(at + 8u), sceneVec4(at + 12u), sceneVec4(at + 16u));
}
Material materialAt(uint i) {
  uint at = F.tables.y + i * 32u; vec4 r = sceneVec4(at + 12u);
  return Material(sceneVec4(at), sceneVec4(at + 4u), sceneVec4(at + 8u), r.x, r.y, r.z, r.w, scene[at + 16u], scene[at + 17u], scene[at + 18u], scene[at + 19u], scene[at + 20u], scene[at + 21u], uintBitsToFloat(scene[at + 22u]), uintBitsToFloat(scene[at + 23u]), sceneVec4(at + 24u), sceneVec4(at + 28u));
}
Light lightAt(uint i) { uint at = F.tables.z + i * 24u; return Light(sceneVec4(at), sceneVec4(at + 4u), sceneVec4(at + 8u), sceneVec4(at + 12u), sceneVec4(at + 16u), sceneVec4(at + 20u)); }
#else
layout(set = 0, binding = 2, std430) readonly buffer Surfaces  { Surface surfaces[]; };
layout(set = 0, binding = 3, std430) readonly buffer Materials { Material materials[]; };
layout(set = 0, binding = 4, std430) readonly buffer Lights    { Light lights[]; };
uint surfaceMaterial(uint i) { return surfaces[i].material; }
Surface surfaceAt(uint i) { return surfaces[i]; }
Material materialAt(uint i) { return materials[i]; }
Light lightAt(uint i) { return lights[i]; }
#endif

#ifdef SCREEN_BUFFER
// Vulkan promises only four storage images per shader. Phones with fewer than ten keep the picture's layers in one buffer instead, and
// each image's name becomes the number of its layer. The images that are kept from the last frame trade places every frame.
layout(set = 0, binding = 6, std430) buffer Screen { uvec2 screen[]; };
#define OLD_NEW (F.counts.z & 1u)
#define LAYER_LIGHT 0u
#define LAYER_ALBEDO 1u
#define LAYER_BASE 2u
#define LAYER_NORMAL (3u + OLD_NEW)
#define LAYER_PREV_NORMAL (4u - OLD_NEW)
#define LAYER_MOTION 5u
#define LAYER_PREV_HISTORY (7u - OLD_NEW)
#define LAYER_HISTORY (6u + OLD_NEW)
#define LAYER_PING 8u
#define LAYER_PONG 9u
uint layerIndex(uint layer, ivec2 p) { return (layer * F.size.y + uint(p.y)) * F.size.x + uint(p.x); }
vec4 loadLayer(uint layer, ivec2 p) { uvec2 v = screen[layerIndex(layer, p)]; return vec4(unpackHalf2x16(v.x), unpackHalf2x16(v.y)); }
void storeLayer(uint layer, ivec2 p, vec4 v) { screen[layerIndex(layer, p)] = uvec2(packHalf2x16(v.xy), packHalf2x16(v.zw)); }
#define imageLoad(image, p) loadLayer(image, p)
#define imageStore(image, p, v) storeLayer(image, p, v)
#endif

uint rngState;
void seedRng(uvec2 p, uint frame) {
  rngState = p.x * 1973u + p.y * 9277u + frame * 26699u + 1u;
  rngState = (rngState ^ 61u) ^ (rngState >> 16); rngState *= 9u;
  rngState ^= rngState >> 4; rngState *= 0x27d4eb2du; rngState ^= rngState >> 15;
}
float rnd() {
  rngState = rngState * 747796405u + 2891336453u;
  uint w = ((rngState >> ((rngState >> 28u) + 4u)) ^ rngState) * 277803737u;
  return float(((w >> 22u) ^ w) >> 8) * (1.0 / 16777216.0);
}
vec2 rnd2() { float a = rnd(); return vec2(a, rnd()); }
float luminance(vec3 c) { return dot(c, vec3(0.2126, 0.7152, 0.0722)); }
vec3 toLinear(vec3 c) { return mix(c / 12.92, pow((c + 0.055) / 1.055, vec3(2.4)), step(vec3(0.04045), c)); }
void basis(vec3 n, out vec3 t, out vec3 b) {
  float s = n.z >= 0.0 ? 1.0 : -1.0, a = -1.0 / (s + n.z), c = n.x * n.y * a;
  t = vec3(1.0 + s * n.x * n.x * a, s * c, -s * n.x);
  b = vec3(c, s + n.y * n.y * a, -n.y);
}
uvec2 uaddCarryAdd(uvec2 address, uint offset) { uint carry; uint lo = uaddCarry(address.x, offset, carry); return uvec2(lo, address.y + carry); }
// The direction through a point of the picture, from 0 to 1. Row 0 is the top. clip = view * projection with clip.w = camera.x * view.z.
vec3 viewRay(vec2 at) {
  vec2 ndc = at * vec2(2.0, -2.0) + vec2(-1.0, 1.0); float vz = F.camera.x;
  return vec3((ndc.x - F.projXY.z * vz) / F.projXY.x, (ndc.y - F.projXY.w * vz) / F.projXY.y, vz);
}
