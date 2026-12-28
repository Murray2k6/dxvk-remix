// The main function of the pass in debug_view.glsl.
vec3 tracedLight(ivec2 q) { return FROM_PONG != 0 ? imageLoad(pong, q).rgb : imageLoad(ping, q).rgb; }
vec3 tracedColor(ivec2 q) {
  vec3 a = imageLoad(inAlbedo, q).rgb, base = imageLoad(inBase, q).rgb;
  return (F.counts.w & FLAG_NUMOS) != 0u ? base : tracedLight(q) * a * a + base;
}
vec4 gray(float v) { return vec4(vec3(v), 1.0); }
vec4 arrow(vec3 n) { return vec4(n * 0.5 + 0.5, 1.0); }

// A checkerboard with 16 texels in a square, over what the texture gives. Its color tells the size: blue is small, red is 4096.
vec4 checkers(uint tex, vec3 under) {
  if (tex == NO_TEXTURE) return vec4(0.2, 0.2, 0.2, 1.0);
  vec2 size = sizeOfTexture(tex);
  ivec2 square = ivec2(floor(seen.uv * size / 16.0));
  return vec4(mix(under, turbo(log2(max(size.x, size.y)) / 12.0), ((square.x + square.y) & 1) == 0 ? 0.7 : 0.25), 1.0);
}

// The views that need light follow one path from the surface, as the picture does.
bool lightValue(uint view, Hit h, vec3 d, out vec4 value) {
  value = vec4(0.0, 0.0, 0.0, 1.0);
  vec3 v = -d, org = offsetOrigin(h), demod = max(h.albedo, vec3(0.02)), split[2], share = mix(vec3(h.gloss), h.albedo, h.metallic);
  float away[2];
  for (uint k = 0u; k < 2u; ++k) {
    lobes = k + 1u;
    lightDistance = 0.0;
    split[k] = distantLight(h, v, org) + localLight(h, v, org);
    away[k] = lightDistance;
  }
  lobes = 3u;
  Hit cur = h, first;
  vec3 dir = d, throughput = vec3(1.0), sum = vec3(0.0), l, firstThroughput = vec3(0.0);
  float firstAway = 0.0, firstShare = 0.0;
  bool firstMirrored = false, met = false;
  uint bounces = 0u;
  interactions = 0u;
  for (; bounces < max(F.size.z, 1u); ++bounces) {
    if (!scatter(cur, -dir, l, throughput)) break;
    if (bounces == 0u) {
      firstMirrored = mirrored;
      firstShare = lobeShare;
      firstThroughput = throughput;
    }
    if (!traceSurface(offsetOrigin(cur), l, MASK_WORLD, RAY_NONE, 0.05, cur)) {
      sum += min(throughput * sky(l), vec3(F.glow.w));
      break;
    }
    if (bounces == 0u) {
      first = cur;
      met = true;
      firstAway = cur.t;
    }
    dir = l;
    vec3 o = offsetOrigin(cur);
    sum += min(throughput * (cur.emission + distantLight(cur, -dir, o) + localLight(cur, -dir, o)), vec3(F.glow.w));
  }
  vec3 soft = firstMirrored ? vec3(0.0) : sum, sharp = firstMirrored ? sum : vec3(0.0);
  float e = F.params.x;
  switch (view) {
  case 100u: value.rgb = split[0] * e; break;
  case 101u: value.rgb = split[1] * e; break;
  case 102u: value.rgb = split[0] / demod * e; break;
  case 103u: value.rgb = split[1] / max(share, vec3(0.02)) * e; break;
  case 104u: value = gray(away[0]); break;
  case 105u: value = gray(away[1]); break;
  case 106u: value.rgb = soft * e; break;
  case 107u: value.rgb = sharp * e; break;
  case 108u: value.rgb = soft / demod * e; break;
  case 109u: value.rgb = sharp / max(share, vec3(0.02)) * e; break;
  case 110u: value = gray(firstMirrored ? 0.0 : firstAway); break;
  case 111u: value = gray(firstMirrored ? firstAway : 0.0); break;
  case 155u: value.rgb = (split[0] + split[1]) * e; break;
  case 150u: case 156u: value.rgb = sum * e; break;
  case 157u: case 161u: value.rgb = (split[0] + split[1] + sum) * e; break;
  case 26u: case 525u: value = gray(met ? first.roughness : 0.0); break;
  case 92u: value.rgb = met ? first.albedo : vec3(0.0); break;
  case 96u: value.rgb = met ? mix(vec3(first.gloss), first.albedo, first.metallic) : vec3(0.0); break;
  case 61u: value = gray(float(interactions)); break;
  case 63u: value = gray(float(bounces)); break;
  case 300u: value = gray(firstMirrored ? 1.0 : 0.0); break;
  case 521u: value.rgb = firstThroughput; break;
  case 522u: value = gray(firstMirrored ? firstShare : 1.0 - firstShare); break;
  default: return false;
  }
  return true;
}

vec4 valueOf(uint view, ivec2 q) {
  ivec2 size = ivec2(F.size.xy);
  vec2 at = (vec2(q) + 0.5) / vec2(size);
  uint number = uint(q.y * size.x + q.x);
  switch (view) {                                      // what needs no ray
  case 23u: case 921u: { vec3 a = imageLoad(inAlbedo, q).rgb; return vec4(a * a, 1.0); }
  case 13u: case 21u: { vec4 m = imageLoad(inMotion, q); return vec4(abs(m.xy) / 16.0, 0.0, 1.0); }
  case 41u: return vec4(rnd(), rnd(), rnd(), 1.0);
  case 42u: return gray(fract(52.9829189 * fract(dot(vec2(q) + 5.588238 * float(F.counts.z & 63u), vec2(0.06711056, 0.00583715)))));
  case 43u: return gray(valueNoise(vec2(q) / 16.0));
  case 44u: return gray((valueNoise(vec2(q) / 32.0) * 8.0 + valueNoise(vec2(q) / 16.0) * 4.0 + valueNoise(vec2(q) / 8.0) * 2.0 + valueNoise(vec2(q) / 4.0)) / 15.0);
  case 47u: return gray(float((q.x + q.y) & 1));
  case 48u: {                                          // the slices of the fog, side by side
    if (!(F.fogReach.x > 0.0)) return vec4(0.0, 0.0, 0.0, 1.0);
    const float across = 8.0;
    float down = ceil(float(FOG_CELLS.z) / across);
    vec2 tile = at * vec2(across, down);
    float slice = floor(tile.y) * across + floor(tile.x);
    return vec4(textureLod(sampler3D(fogVolume, samplers[3]), vec3(fract(tile), (slice + 0.5) / float(FOG_CELLS.z + 1)), 0.0).rgb * F.params.x, 1.0);
  }
  case 120u: return vec4(tracedLight(q) * F.params.x, 1.0);
  case 200u: return vec4(tracedColor(q) * F.params.x, 1.0);
  case 202u: return vec4(tracedColor(q), 1.0);
  case 201u: return vec4(finish(motionBlur(depthOfField(tracedColor(q), q, 1.0), q, 1.0), at * 2.0 - 1.0, q), 1.0);
  case 260u: { vec3 c = tracedColor(q); return vec4(any(isnan(c)) ? 1.0 : 0.0, 0.0, any(isinf(c)) ? 1.0 : 0.0, 1.0); }
  case 270u: return gray(q.x == int(F.counts.z % uint(size.x)) ? 1.0 : 0.0);
  default: break;
  }

  vec3 viewDir = viewRay(at), o = F.camToWorld[3].xyz, d = normalize(mat3(F.camToWorld) * viewDir), base;
  Hit h;
  float through;
  bool hit = look(o, d, 2.0 * F.camera.y, h, base, through);
  uint asked = interactions;
  switch (view) {                                      // what is there without a surface too
  case 8u: return arrow(d);
  case 49u: case 51u: {
    if (!(F.fogReach.x > 0.0)) return vec4(0.0, 0.0, 0.0, 1.0);
    vec4 fog = fogUpTo(o, d, hit ? h.t : 1e30, !hit);
    return view == 49u ? vec4(fog.rgb * F.params.x, 1.0) : gray(fog.a);
  }
  case 60u: return gray(float(asked));
  case 64u: return gray(float(unordered));
  case 66u: return gray(float(asked + unordered));
  case 163u: return vec4(base * F.params.x, 1.0);
  case 164u: return layerCount > 0 ? arrow(layers[0].normal) : vec4(0.0, 0.0, 0.0, 1.0);
  case 165u: return layerCount > 0 ? vec4(hashColor(layers[0].flags >> 16), 1.0) : vec4(0.0, 0.0, 0.0, 1.0);
  case 166u: return gray(through);
  case 181u: { for (int i = 0; i < layerCount; ++i) if ((layers[i].flags & MAT_PARTICLE) != 0u) return gray(1.0); break; }
  case 40u: { vec3 sum = vec3(0.0); for (int i = 0; i < layerCount; ++i) if ((layers[i].flags & MAT_PARTICLE) != 0u) sum += layers[i].emission; return vec4(sum * F.params.x, 1.0); }
  case 7u: return gray(unordered > 0u ? 1.0 : 0.0);
  default: break;
  }
  if (!hit) return vec4(0.0);

  Material m = materialAt(h.material);
  vec3 f0 = mix(vec3(h.gloss), h.albedo, h.metallic);
  uint alpha = m.flags & MAT_ALPHA_MASK;
  switch (view) {
  case 1u: return gray(float(seen.triangle));
  case 276u: return vec4(hashColor(seen.triangle + 1u), 1.0);
  case 277u: return vec4(hashColor(surfaceAt(seen.surface).vertices.x + 1u), 1.0);
  case 10u: return vec4(hashColor(seen.surface + 1u), 1.0);
  case 2u: return vec4(1.0 - seen.bary.x - seen.bary.y, seen.bary, 1.0);
  case 3u: return gray(seen.front ? 1.0 : 0.0);
  case 4u: return gray(distance(h.pos, h.prevPos) < 1e-4 * h.t ? 1.0 : 0.0);
  case 5u: return gray(alpha == ALPHA_OPAQUE ? 1.0 : 0.0);
  case 9u: return gray(seen.cone);
  case 11u: return vec4(h.pos, 1.0);
  case 12u: return vec4(fract(seen.uv), 0.0, 1.0);
  case 52u: {
    if ((m.flags & MAT_EYE) == 0u) return vec4(h.albedo, 1.0);
    float out_ = length(fract(seen.uv) - 0.5);
    return vec4(mix(h.albedo, out_ < 0.01 ? vec3(1.0) : out_ < F.eyes.x ? vec3(1, 0, 0) : out_ < F.eyes.x + 0.04 ? vec3(0, 0, 1) : vec3(0, 1, 0), 0.5), 1.0);
  }
  case 55u: return vec4(abs(seen.perPixelU) * 10.0, 0.0, 1.0);
  case 56u: return vec4(abs(seen.perPixelV) * 10.0, 0.0, 1.0);
  case 14u: case 15u: return arrow(h.geoNormal);
  case 24u: return arrow(seen.vertexNormal);
  case 16u: case 17u: return arrow(h.normal);
  case 272u: return arrow(seen.tangent);
  case 273u: return arrow(seen.bitangent);
  case 18u: return vec4(seen.vertexColor.rgb, 1.0);
  case 19u: return gray(seen.vertexColor.a);
  case 22u: return vec4(h.water ? vec3(0.1, 0.3, 1.0) : alpha == ALPHA_TEST ? vec3(1.0, 0.8, 0.1) : alpha != ALPHA_OPAQUE ? vec3(0.1, 0.9, 0.9) : (m.flags & MAT_UNLIT) != 0u ? vec3(1.0, 0.2, 1.0) : vec3(0.2, 0.8, 0.2), 1.0);
  case 32u: return vec4(seen.raw, 1.0);
  case 33u: return checkers(m.texAlbedo, seen.raw);
  case 34u: return checkers(m.texNormal, h.normal * 0.5 + 0.5);
  case 35u: return checkers(m.texRoughness, vec3(h.roughness));
  case 25u: return gray(h.roughness * h.roughness);
  case 89u: return gray(h.roughness);
  case 90u: { float c = max(dot(h.normal, -d), 1e-3); return vec4(f0 + (vec3(mix(F.matter.y, 1.0, h.metallic)) - f0) * schlick(c), 1.0); }
  case 94u: return vec4(mix(vec3(0.04), h.albedo, h.metallic), 1.0);
  case 95u: return vec4(f0, 1.0);
  case 29u: return gray(h.alpha);
  case 30u: return vec4(h.emission * F.params.x, 1.0);
  case 180u: return gray(any(greaterThan(h.emission, vec3(0.0))) ? 1.0 : 0.0);
  case 181u: return gray((m.flags & MAT_PARTICLE) != 0u ? 1.0 : 0.0);
  case 36u: return gray(h.t);
  case 271u: return gray(h.t / length(viewDir));
  case 38u: return gray(luminance(h.emission) * seen.area * F.params.x);
  case 39u: return gray(seen.area);
  case 220u: return h.inHand ? vec4(finish(tracedColor(q), at * 2.0 - 1.0, q), 1.0) : vec4(0.0);
  case 600u: return gray((m.flags & 16384u) != 0u ? 1.0 : 0.0);
  case 820u: return gray((m.flags & MAT_SCREEN) != 0u ? 1.0 : 0.0);
  case 860u: return arrow(normalize(h.pos - h.prevPos + vec3(1e-9)));
  default: break;
  }
#ifndef SOFT_RT
  if (view >= 580u && view <= 585u) {                  // the light cache, where a path would read it
    if (!(F.cache.x > 0.0)) return vec4(0.0);
    uint cell = cacheCell(h.pos, h.geoNormal, false);
    vec3 known;
    bool good = cell != kNoCell && cacheRead(h.pos, h.geoNormal, known);
    if (view == 580u) return good ? vec4(0.0, 1.0, 0.0, 1.0) : cell != kNoCell ? vec4(0.5, 0.5, 0.5, 1.0) : vec4(1.0, 0.0, 0.0, 1.0);
    if (view == 582u) return good ? vec4(known * F.params.x, 1.0) : vec4(0.0);
    float size = cacheCellSize(h.pos);
    ivec3 place = ivec3(floor(h.pos / size));
    if (view == 584u) return vec4(hashColor(uint(place.x) * 73856093u ^ uint(place.y) * 19349663u ^ uint(place.z) * 83492791u), 1.0);
    if (view == 585u) return gray(cell == kNoCell ? 0.0 : float(cacheCells[cell].z >> 16) / F.cache.y);
  }
#endif
  vec4 light;
  return lightValue(view, h, d, light) ? light : vec4(0.0);
}

// From a value to a color, as the desktop's debug_view_postprocess.comp.slang does it.
vec3 shown(vec4 v) {
  if (any(isnan(v)) || any(isinf(v))) return vec3(any(isnan(v)) ? 1.0 : 0.0, 0.0, any(isinf(v)) ? 1.0 : 0.0);
  if (F.debugMore.y > 0.0) v = round(v * F.debugMore.y) / F.debugMore.y;
  if (F.debug.y == 1u) {                               // one color for each eighth of the range
    const vec3 steps[8] = vec3[8](vec3(0, 0, 0.5), vec3(0, 0, 1), vec3(0, 0.5, 1), vec3(0, 1, 1), vec3(0, 1, 0), vec3(1, 1, 0), vec3(1, 0.5, 0), vec3(1, 0, 0));
    return v.r <= 0.0 ? vec3(0.0) : steps[clamp(int(v.r / max(F.debugRange.y, 1e-9) * 8.0), 0, 7)];
  }
  if (F.debug.y == 2u) return turbo((log2(max(luminance(v.rgb), 1e-9) * 100.0 / 12.5) - F.debugRange.z) / max(F.debugRange.w - F.debugRange.z, 1e-3));
  v = (v - F.debugRange.x) / max(F.debugRange.y - F.debugRange.x, 1e-9);
  vec3 c = v.rgb;
  if (F.debug.z != 0u) c = turbo(F.debug.z == 1u ? luminance(c) : F.debug.z == 2u ? c.r : F.debug.z == 3u ? c.g : F.debug.z == 4u ? c.b : v.a);
  if (F.debug.w != 0u) c = mix(c * 12.92, 1.055 * pow(max(c, vec3(0.0031308)), vec3(1.0 / 2.4)) - 0.055, step(vec3(0.0031308), c));
  return c;
}

const uvec2 WAVES = uvec2(256u, 128u);                 // the size of the waveform, also in renderer.cpp

void main() {
  ivec2 p = ivec2(gl_GlobalInvocationID.xy) + ivec2(0, int(piece.firstRow)), size = ivec2(F.size.xy), q = p;
  if (any(greaterThanEqual(p, size))) return;
  uint view = F.modes.y;
  if (F.debug.x != 0u) {                               // several views in one picture
    const uint views[9] = uint[9](201u, 23u, 16u, 89u, 30u, 271u, 33u, 34u, 35u);
    int columns = F.debug.x == 1u ? 3 : 2, count = F.debug.x == 1u ? 6 : 3;
    ivec2 tile = size / columns, spot = min(p / tile, ivec2(columns - 1));
    int number = spot.y * columns + spot.x;
    q = min((p - spot * tile) * columns, size - 1);
    view = number < count ? views[number + (F.debug.x == 1u ? 0 : 6)] : 0u;
  }
  seedRng(uvec2(q), F.counts.z);
  vec4 v = view != 0u ? valueOf(view, q) : vec4(0.0);
  uint at = uint(p.y * size.x + p.x);
  if (F.debugAt.x != 0u) {
    uint cell = F.debugAt.x + at * 4u;
    if (F.debugAt.w > 0u) {
      vec4 old = uintBitsToFloat(uvec4(pixels[cell], pixels[cell + 1u], pixels[cell + 2u], pixels[cell + 3u]));
      if (float(F.debugAt.w) >= F.debugMore.z) v = old;
      else v = F.debugMore.w == 1.0 ? min(old, v) : F.debugMore.w == 2.0 ? max(old, v) : old + (v - old) / float(F.debugAt.w + 1u);
    }
    uvec4 bits = floatBitsToUint(v);
    for (uint k = 0u; k < 4u; ++k) pixels[cell + k] = bits[k];
  }
  vec3 c = shown(v);
  if (F.debugAt.y != 0u) {                             // counts the brightness in this column of the picture, and shows the counts of an earlier frame
    vec3 height = (log(max(v.rgb, vec3(1e-9))) / log(10.0) + 4.0) / 8.0;
    uint column = min(uint(p.x) * WAVES.x / uint(size.x), WAVES.x - 1u);
    for (uint k = 0u; k < 3u; ++k)
      if (height[k] >= 0.0 && height[k] < 1.0) atomicAdd(pixels[F.debugAt.y + (uint(height[k] * float(WAVES.y)) * WAVES.x + column) * 3u + k], 1u);
    uvec2 cell = uvec2(p) * WAVES * 2u / uvec2(size);
    if (cell.x < WAVES.x && cell.y < WAVES.y) {        // in the upper left quarter
      uint from = F.debugAt.z + ((WAVES.y - 1u - cell.y) * WAVES.x + cell.x) * 3u;
      c = min(vec3(pixels[from], pixels[from + 1u], pixels[from + 2u]) * 8.0 * float(WAVES.y) / float(size.x * size.y / int(WAVES.x)), vec3(1.0));
      if (cell.y % (WAVES.y / 8u) == 0u) c = mix(c, vec3(1.0), 0.4);
    } else {
      c = clamp(c, 0.0, 1.0);
    }
  }
  if (F.debugMore.x > 0.0) c = mix(unpackUnorm4x8(pixels[at]).rgb, c, any(greaterThan(c, vec3(0.0))) ? F.debugMore.x : 0.0);
  pixels[at] = packUnorm4x8(vec4(clamp(c, 0.0, 1.0), 1.0));
}
