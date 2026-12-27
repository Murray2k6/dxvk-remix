#version 450
layout(push_constant) uniform Box { vec4 place; vec4 color; } box;
layout(location = 0) in vec2 corner;
layout(location = 0) out vec4 color;
void main() {
  gl_Position = vec4(mix(box.place.xy, box.place.zw, corner), 0.0, 1.0);
  color = box.color;
}
