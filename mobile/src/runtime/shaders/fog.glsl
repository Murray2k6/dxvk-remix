// The volume of fog in front of the camera: a grid of cells whose slices get thicker with the distance. See docs/Volumetrics.md.
const ivec3 FOG_CELLS = ivec3(80, 45, 40);

float fogDepth(float slice) { return F.fogReach.x * pow(slice / float(FOG_CELLS.z), F.fogReach.y); }              // along the view
float fogSlice(float depth) { return float(FOG_CELLS.z) * pow(clamp(depth / F.fogReach.x, 0.0, 1.0), 1.0 / F.fogReach.y); }
float fogThickness() { return dot(F.fogMedium.rgb, vec3(1.0 / 3.0)); }

float fogHash(ivec3 p) {
  uvec3 q = uvec3(p) * uvec3(1597334673u, 3812015801u, 2798796415u);
  uint n = (q.x ^ q.y ^ q.z) * 1597334673u;
  return float(n >> 8) * (1.0 / 16777216.0);
}
float fogNoise(vec3 p) {
  ivec3 i = ivec3(floor(p));
  vec3 f = p - vec3(i);
  f = f * f * (3.0 - 2.0 * f);
  vec4 low = vec4(fogHash(i), fogHash(i + ivec3(1, 0, 0)), fogHash(i + ivec3(0, 1, 0)), fogHash(i + ivec3(1, 1, 0)));
  vec4 high = vec4(fogHash(i + ivec3(0, 0, 1)), fogHash(i + ivec3(1, 0, 1)), fogHash(i + ivec3(0, 1, 1)), fogHash(i + ivec3(1, 1, 1)));
  vec4 a = mix(low, high, f.z);
  return mix(mix(a.x, a.y, f.x), mix(a.z, a.w, f.x), f.y);
}
// How much fog there is at a place, as a share of the medium's own.
float fogDensity(vec3 p) {
  float density = 1.0;
  if (F.fogReach.z > 0.0) density = clamp((F.fogReach.z - dot(p, F.worldUp.xyz) * F.fogNoiseMore.w) / (0.1 * F.fogReach.z), 0.0, 1.0);
  if (F.fogNoise.x > 0.0) {
    float sum = 0.0, total = 0.0, amplitude = 1.0, frequency = F.fogNoise.x;
    for (int i = 0; i < int(F.fogNoiseMore.y); ++i) {
      sum += amplitude * fogNoise(p * frequency + F.fogNoiseMore.z);
      total += amplitude;
      amplitude *= F.fogNoise.y;
      frequency *= F.fogNoise.z;
    }
    density *= F.fogNoise.w * pow(sum / max(total, 1e-6), F.fogNoiseMore.x);
  }
  return density;
}
