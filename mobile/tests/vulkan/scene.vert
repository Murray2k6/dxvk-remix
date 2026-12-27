#version 450
layout(set = 0, binding = 0) uniform Camera { mat4 viewProjection; vec4 light; } camera;
layout(set = 1, binding = 0) uniform Object { mat4 world; vec4 color; } object;
layout(location = 0) in vec3 position;
layout(location = 1) in vec3 normal;
layout(location = 2) in vec2 coordinates;
layout(location = 3) in vec4 color;
layout(location = 0) out vec2 uv;
layout(location = 1) out vec4 shade;
void main() {
  gl_Position = camera.viewProjection * (object.world * vec4(position, 1.0));
  uv = coordinates;
  shade = vec4(color.rgb * object.color.rgb * (0.3 + 0.7 * max(dot(mat3(object.world) * normal, camera.light.xyz), 0.0)), color.a * object.color.a);
}
