// The debug views, with the numbers of the desktop's debug_view_indices.h. The pass follows the camera ray once more for each pixel and shows
// one value of what it finds. It is a shader of its own, so the other passes stay as they are.

// What describe() saw last.
struct Seen {
  vec2 bary, uv, perPixelU, perPixelV;
  vec3 vertexNormal, tangent, bitangent, raw;
  vec4 vertexColor;
  float cone, area, texels;
  uint triangle, surface, flags;
  bool front, still;
} seen;
uint interactions = 0u;                                // candidates that rays had to look at
uint lobes = 3u;                                       // 1: diffuse light, 2: mirrored light
float lightDistance = 0.0;
bool mirrored = false;                                 // which of the two the path followed first
float lobeShare = 0.0;

vec3 hashColor(uint v) {
  v ^= v >> 16; v *= 0x85ebca6bu; v ^= v >> 13; v *= 0xc2b2ae35u; v ^= v >> 16;
  return vec3(v & 255u, v >> 8 & 255u, v >> 16 & 255u) / 255.0;
}
vec3 turbo(float x) {                                  // Google's Turbo color map, as in the desktop's color.slangh
  x = clamp(x, 0.0, 1.0);
  vec4 a = vec4(1.0, x, x * x, x * x * x);
  vec2 b = a.zw * a.z;
  return vec3(dot(a, vec4(0.13572138, 4.61539260, -42.66032258, 132.13108234)) + dot(b, vec2(-152.94239396, 59.28637943)),
              dot(a, vec4(0.09140261, 2.19418839, 4.84296658, -14.18503333)) + dot(b, vec2(4.27729857, 2.82956604)),
              dot(a, vec4(0.10667330, 12.64194608, -60.58204836, 110.36276771)) + dot(b, vec2(-89.90310912, 27.34824973)));
}
float valueNoise(vec2 p) {
  vec2 i = floor(p), f = fract(p);
  f = f * f * (3.0 - 2.0 * f);
  float a = hashColor(uint(int(i.x)) * 73856093u ^ uint(int(i.y)) * 19349663u).x, b = hashColor(uint(int(i.x) + 1) * 73856093u ^ uint(int(i.y)) * 19349663u).x;
  float c = hashColor(uint(int(i.x)) * 73856093u ^ uint(int(i.y) + 1) * 19349663u).x, e = hashColor(uint(int(i.x) + 1) * 73856093u ^ uint(int(i.y) + 1) * 19349663u).x;
  return mix(mix(a, b, f.x), mix(c, e, f.x), f.y);
}
