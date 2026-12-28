// The last steps from the scene's light to the screen's colors, for the picture in the traced size and for the one in full detail.
// The bloom lies behind the light meter's sums, at a quarter of the traced size. The position is in traced pixels.
vec3 bloomAt(vec2 p) {
  ivec2 size = ivec2(F.size.xy + 3u) / 4; p = p / 4.0 - 0.5; ivec2 i = ivec2(floor(p)); vec2 f = p - vec2(i); vec3 sum = vec3(0.0);
  for (int k = 0; k < 4; ++k) {
    ivec2 o = ivec2(k & 1, k >> 1), q = clamp(i + o, ivec2(0), size - 1); uint at = F.size.x * F.size.y + 4u + uint(q.y * size.x + q.x) * 2u;
    sum += (o.x == 1 ? f.x : 1.0 - f.x) * (o.y == 1 ? f.y : 1.0 - f.y) * vec3(unpackHalf2x16(pixels[at]), unpackHalf2x16(pixels[at + 1u]).x);
  }
  return sum;
}
// Remix's motion blur: the average along the way that this spot has moved since the last frame. COLOR_AT reads the traced picture. What is
// marked to stay sharp neither blurs nor smears over others.
vec3 motionBlur(vec3 c, ivec2 p, float finer) {
  if (F.detail.w == 0u) return c;
  vec4 moved = imageLoad(inMotion, p); if (moved.w > 0.5) return c;
  vec2 way = moved.xy * float(F.detail.w) * 1e-6; float len = length(way), most = 0.02 * length(vec2(F.size.xy)); if (!(len * finer > 1.0) || !(len < 5e3)) return c;
  if (len > most) way *= most / len;
  float jitter = fract(52.9829189 * fract(dot(vec2(p), vec2(0.06711056, 0.00583715)))); vec3 sum = c; float n = 1.0; ivec2 last = ivec2(F.size.xy) - 1;
  for (int i = 0; i < 6; ++i) { ivec2 q = clamp(p + ivec2(round(way * ((float(i) + jitter) / 6.0 - 0.5))), ivec2(0), last); if (imageLoad(inMotion, q).w > 0.5) continue; sum += COLOR_AT(q); n += 1.0; }
  return mix(c, sum / n, clamp(len * finer - 1.0, 0.0, 1.0));
}
// How large the disk is that the lens makes of a point at this distance, in traced pixels.
float blurOf(vec4 seen, float moved) {
  if (moved > 1.5) return 0.0;                           // hands and weapons stay sharp
  return min(F.focus.y * (seen.w > 0.0 ? abs(seen.w - F.focus.x) / seen.w : 1.0), F.focus.z);
}
// The depth of field of a lens. Every sample whose disk reaches this pixel counts. What is in focus takes nothing from behind it, but disks in
// front of it lie over it. Finer: how many pixels of the picture one traced pixel has.
vec3 depthOfField(vec3 c, ivec2 p, float finer) {
  if (!(F.focus.y > 0.0)) return c;
  vec4 here = imageLoad(inNormal, p);
  float start = 6.2831853 * fract(52.9829189 * fract(dot(vec2(p), vec2(0.06711056, 0.00583715))));
  float own = blurOf(here, imageLoad(inMotion, p).w), depth = here.w > 0.0 ? here.w : 1e30;
  vec3 sum = vec3(0.0);
  float total = 0.0, spill = 0.0;
  ivec2 last = ivec2(F.size.xy) - 1;
  const int kSamples = 40;
  for (int i = 0; i < kSamples; ++i) {
    float share = (float(i) + 0.5) / float(kSamples), away = sqrt(share) * F.focus.z, turn = float(i) * 2.39996323 + start;
    ivec2 q = clamp(p + ivec2(round(away * vec2(cos(turn), sin(turn)))), ivec2(0), last);
    vec4 there = imageLoad(inNormal, q);
    float blur = blurOf(there, imageLoad(inMotion, q).w), z = there.w > 0.0 ? there.w : 1e30;
    bool front = z < depth * 0.98;
    if (!front) blur = min(blur, own);
    float w = clamp(blur - away + 1.0, 0.0, 1.0) * mix(F.focus.w, 1.0, clamp(away / max(blur, 1e-3), 0.0, 1.0)) / max(blur * blur, 1.0);
    if (w <= 0.0) continue;
    sum += COLOR_AT(q) * w;
    total += w;
    if (front) spill += clamp(blur - away + 1.0, 0.0, 1.0) / float(kSamples) * F.focus.z * F.focus.z / max(blur * blur, 1.0);
  }
  if (total <= 0.0) return c;
  return mix(c, sum / total, clamp(max(own * finer - 0.7, spill * 1.5), 0.0, 1.0));
}
vec3 graded(vec3 c) {
  c = vec3(dot(F.grade[0].xyz, c), dot(F.grade[1].xyz, c), dot(F.grade[2].xyz, c));
  return F.grade[0].w != 1.0 ? 0.18 * pow(max(c, vec3(0.0)) / 0.18, vec3(F.grade[0].w)) : c;
}
// Where red (xy) and blue (zw) come from: they bend apart towards the edge, as in Remix's lens effects.
vec4 lensSpread(vec2 middle) {
  float d = dot(middle, middle) * 0.5; vec2 spread = 1.0 + F.lens.x * vec2(1.0, float(F.size.x) / float(F.size.y)) * (1.0 - max(0.0, 1.0 - d * (1.0 - F.lens.y)));
  vec2 half_ = vec2(F.size.xy) * 0.5; return vec4((middle / spread + 1.0) * half_, (middle * spread + 1.0) * half_);
}
// Middle: the position on the screen from -1 to 1.
vec3 finish(vec3 c, vec2 middle, ivec2 p) {
  c *= F.params.x;
  if (F.glow.y > 0.0) c += bloomAt((middle * 0.5 + 0.5) * vec2(F.size.xy)) * F.glow.y * 0.35;
  if (F.lens.z > 0.0) {
    vec2 ndc = middle * (F.size.x > F.size.y ? vec2(float(F.size.x) / float(F.size.y), 1.0) : vec2(1.0, float(F.size.y) / float(F.size.x)));
    float dark = (1.0 - F.glow.x) * smoothstep(F.lens.w, max(length(vec2(max(F.size.x, F.size.y), min(F.size.x, F.size.y))) / float(min(F.size.x, F.size.y)), F.lens.w + 1e-3), length(ndc)); c *= max(0.0, 1.0 - dark * dark * F.lens.z);
  }
  c = max(graded(c), vec3(0.0));
  // Luminance roll-off above 0.6, so mid-tones keep the game's own contrast.
  float peak = max(c.r, max(c.g, c.b));
  if (peak > 0.6) { float t = 0.6 + 0.4 * (1.0 - exp(-(peak - 0.6) / 0.4)); vec3 s = c * (t / peak); c = mix(s, vec3(t), clamp((peak - 1.0) * 0.05, 0.0, 0.6)); }
  c = mix(c * 12.92, 1.055 * pow(max(c, vec3(0.0031308)), vec3(1.0 / 2.4)) - 0.055, step(vec3(0.0031308), c));
  seedRng(uvec2(p), 7u);
  return c + (rnd() - 0.5) / 255.0;
}
