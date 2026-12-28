// Remembers the light that surfaces give off, in a grid of cells that grow with their distance. It does what SHaRC does on the desktop, with
// code of its own and in one pass: a path that hits a known cell takes its light and ends there. A share of the paths goes on and refreshes it.
// A cell has a key, the light divided by the color of the surface, the number of samples and the frame that used it last.
const uint kCacheCells = 1u << 18;
const uint kNoCell = 0xffffffffu;
layout(set = 0, binding = 21, std430) buffer LightCache { uvec4 cacheCells[]; };

uint cacheMix(uint v) {
  v ^= v >> 16;
  v *= 0x85ebca6bu;
  v ^= v >> 13;
  v *= 0xc2b2ae35u;
  return v ^ (v >> 16);
}
float cacheCellSize(vec3 p) { return exp2(floor(log2(max(distance(p, F.camToWorld[3].xyz), 1e-6)))) / F.cache.x; }

// Finds the cell of a point on a surface that faces this way. With make, a new cell can take a free place or that of a forgotten one.
uint cacheCell(vec3 p, vec3 n, bool make) {
  float size = cacheCellSize(p);
  ivec3 cell = ivec3(floor(p / size));
  vec3 a = abs(n);
  uint side = a.x > a.y && a.x > a.z ? (n.x > 0.0 ? 0u : 1u) : a.y > a.z ? (n.y > 0.0 ? 2u : 3u) : (n.z > 0.0 ? 4u : 5u);
  uint h = cacheMix(uint(cell.x) * 73856093u ^ cacheMix(uint(cell.y) * 19349663u ^ cacheMix(uint(cell.z) * 83492791u ^ floatBitsToUint(size) ^ side)));
  uint key = max(cacheMix(h ^ 0x9e3779b9u ^ uint(cell.x)), 1u);
  for (uint i = 0u; i < 4u; ++i) {
    uint at = (h + i) & (kCacheCells - 1u), held = cacheCells[at].x;
    if (held == key) return at;
    if (make && (held == 0u || F.counts.z - cacheCells[at].w > uint(F.cache.z))) {
      uint before = atomicCompSwap(cacheCells[at].x, held, key);
      if (before == held) {
        cacheCells[at].yz = uvec2(0u);
        cacheCells[at].w = F.counts.z;
        return at;
      }
      if (before == key) return at;
    }
  }
  return kNoCell;
}

// The light of a known cell. Returns false when too few samples are in it.
bool cacheRead(vec3 p, vec3 n, out vec3 light) {
  uint at = cacheCell(p, n, false);
  if (at == kNoCell) return false;
  uvec4 cell = cacheCells[at];
  light = vec3(unpackHalf2x16(cell.y), unpackHalf2x16(cell.z).x);
  cacheCells[at].w = F.counts.z;
  return float(cell.z >> 16) >= F.cache.w;
}

// Two rays can write at the same time. Then one sample is lost, which the next ones make up for.
void cacheAdd(uint at, vec3 light) {
  uvec4 cell = cacheCells[at];
  float samples = min(float(cell.z >> 16) + 1.0, F.cache.y);
  vec3 sum = mix(vec3(unpackHalf2x16(cell.y), unpackHalf2x16(cell.z).x), min(light, vec3(1000.0)), 1.0 / samples);
  cacheCells[at].yzw = uvec3(packHalf2x16(sum.xy), (packHalf2x16(vec2(sum.z, 0.0)) & 0xffffu) | uint(samples) << 16, F.counts.z);
}
