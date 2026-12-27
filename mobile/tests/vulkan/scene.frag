#version 450
layout(set = 0, binding = 1) uniform texture2D picture;
layout(set = 0, binding = 2) uniform sampler filtered;
layout(location = 0) in vec2 uv;
layout(location = 1) in vec4 shade;
layout(location = 0, index = 0) out vec4 result;
layout(location = 0, index = 1) out vec4 second;   // as in PPSSPP, for blending
void main() {
  result = texture(sampler2D(picture, filtered), uv) * shade;
  second = vec4(1.0);
}
