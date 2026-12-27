#version 450
// The object, the camera and the lens each on their own, the first two without what never changes. PPSSPP has them like this.
layout(set = 0, binding = 0) uniform Camera { mat4 projection; mat3x4 view; vec4 light; } camera;
layout(set = 1, binding = 0) uniform Object { mat3x4 world; vec4 color; } object;
layout(location = 0) in vec3 position;
layout(location = 1) in vec3 normal;
layout(location = 2) in vec2 coordinates;
layout(location = 3) in vec4 color;
layout(location = 0) out vec2 uv;
layout(location = 1) out vec4 shade;
void main() {
  vec3 inWorld = vec4(position, 1.0) * object.world;
  vec3 inView = vec4(inWorld, 1.0) * camera.view;
  gl_Position = camera.projection * vec4(inView, 1.0);
  gl_Position.z = floor(gl_Position.z / gl_Position.w * 65535.0) / 65535.0 * gl_Position.w;   // as the PSP rounds it
  uv = coordinates;
  shade = vec4(color.rgb * object.color.rgb * (0.3 + 0.7 * max(dot(vec4(normal, 0.0) * object.world, camera.light.xyz), 0.0)), color.a);
}
