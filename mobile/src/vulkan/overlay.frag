#version 450
#extension GL_GOOGLE_include_directive : require
// The traced picture or the menu. The pixels lie in a buffer because their size changes, and only the buffer is known when the game records.
layout(set = 0, binding = 0, std430) readonly buffer Picture {
  ivec2 size;        // of the picture that the pixels are a part of, 0: there is none
  ivec2 origin;      // where that part begins
  ivec2 part;
  int turn;          // how many quarters the image is turned clockwise
  int upscaler;      // 1: Snapdragon GSR 1
  uint pixels[];
};
layout(push_constant) uniform Target { vec2 size; vec2 origin; uint linear; } target;   // where to, and linear: the image turns what is written into sRGB by itself
layout(location = 0) out vec4 color;

vec4 at(ivec2 p) {
  p = clamp(p, ivec2(0), size - 1) - origin;
  return any(lessThan(p, ivec2(0))) || any(greaterThanEqual(p, part)) ? vec4(0.0) : unpackUnorm4x8(pixels[p.y * part.x + p.x]);
}

// Snapdragon GSR 1 reads its picture through a sampler. This one lies in a buffer, so two functions stand in for that.
vec4 smoothly(vec2 p) {
  p = p * vec2(size) - 0.5;
  ivec2 corner = ivec2(floor(p));
  vec2 f = p - vec2(corner);
  return mix(mix(at(corner), at(corner + ivec2(1, 0)), f.x), mix(at(corner + ivec2(0, 1)), at(corner + ivec2(1, 1)), f.x), f.y);
}
vec4 gather(vec2 p, int part) {
  ivec2 corner = ivec2(floor(p * vec2(size) - 0.5));
  return vec4(at(corner + ivec2(0, 1))[part], at(corner + ivec2(1, 1))[part], at(corner + ivec2(1, 0))[part], at(corner)[part]);
}
vec4 ViewportInfo[1], in_TEXCOORD0, out_Target0;
#define textureLod(picture, p, level) smoothly(p)
#define textureGather(picture, p, part) gather(p, part)
#include "gsr1_function.inc"

void main() {
  if (size.x < 1) {
    discard;
  }
  vec2 p = (gl_FragCoord.xy - target.origin) / target.size;
  p = turn == 1 ? vec2(p.y, 1.0 - p.x) : turn == 2 ? 1.0 - p : turn == 3 ? vec2(1.0 - p.y, p.x) : p;
  if (upscaler == 1) {
    ViewportInfo[0] = vec4(1.0 / vec2(size), vec2(size));
    in_TEXCOORD0 = vec4(p, 0.0, 1.0);
    sgsr1();
    color = out_Target0;
  } else {
    color = smoothly(p);
  }
  if (target.linear != 0u) {
    color.rgb = mix(color.rgb / 12.92, pow((color.rgb + 0.055) / 1.055, vec3(2.4)), greaterThan(color.rgb, vec3(0.04045)));
  }
}
