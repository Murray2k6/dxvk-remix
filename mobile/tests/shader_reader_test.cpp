// The shader reader on shaders in the style of the engines that mobile games use.
#include "../src/layer/shader_reader.h"
#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>

using namespace rpm;

static int g_failed = 0;
struct Want { const char* sampler; const char* attribute; float uv[6]; int cutout; float alpha; const char* color = ""; bool tints = true, opacity = true, baked = false; };   // attribute null: no mapping expected

static void check(const char* name, const char* vs, const char* fs, std::map<std::string, std::vector<float>> uniforms, const char* preferred, Want w) {
  std::string problem; auto r = ShaderReader::open(vs, fs, &problem);
  if (!r) { std::printf("%-12s cannot be read: %s\n", name, problem.c_str()); ++g_failed; return; }
  ShaderFacts f;
  try {
    f = r->read([&](const std::string& n, float* out, int count) { auto it = uniforms.find(n); if (it == uniforms.end()) return false; std::memcpy(out, it->second.data(), std::min(size_t(count), it->second.size()) * 4); return true; }, preferred, w.color, [](const std::string&) { return 0; });
  } catch (const std::exception& e) { std::printf("%-12s cannot be run: %s\n", name, e.what()); ++g_failed; return; }
  bool ok = f.sampled && f.sampler == w.sampler && f.mapped == (w.attribute != nullptr) && (!w.attribute || f.attribute == w.attribute) && f.cutoutKnown && f.cutout == (w.cutout != 0) && (!w.cutout || std::fabs(f.alphaRef - w.alpha) < 0.01f) && f.vertexColor == w.tints && f.vertexAlpha == w.opacity && f.bakedLight == w.baked;
  if (w.attribute) for (int i = 0; i < 6; ++i) ok &= std::fabs(f.uv[i] - w.uv[i]) < 1e-3f;
  if (!ok) std::printf("vertex color %d, alpha %d\n", f.vertexColor, f.vertexAlpha);
  std::printf("%-12s %s: %s from %s.%c%c, u = %g s + %g t + %g, v = %g s + %g t + %g, %s %.2f;", name, ok ? "ok" : "WRONG", f.sampler.c_str(), f.attribute.c_str(), "xyzw"[f.component[0]], "xyzw"[f.component[1]], f.uv[0], f.uv[1], f.uv[2], f.uv[3], f.uv[4], f.uv[5], f.cutoutKnown ? f.cutout ? "cut below" : "solid" : "cutout not known", f.alphaRef);
  for (auto& n : f.uniforms) std::printf(" %s", n.c_str());
  std::printf("\n"); g_failed += !ok;
}

// How far a shader moves its vertices before the view-projection matrix, or null when it does something else with them.
static void checkMoved(const char* name, const char* place, const double* want) {
  const std::string vs = std::string("uniform vec2 u_origin; uniform mat4 u_viewProjectionMatrix; uniform mat4 u_worldMatrix; attribute vec3 a_position; void main() { ") + place + " gl_Position.z = 2.0 * gl_Position.z - gl_Position.w; }";
  std::string problem; auto r = ShaderReader::open(vs, "precision mediump float; void main() { gl_FragColor = vec4(1.0); }", &problem); double by[3] = {}; std::vector<std::string> names; bool ok = false, moves = false;
  try {
    moves = r && r->moved([](const std::string& n, float* out, int count) { for (int i = 0; i < count; ++i) out[i] = n == "u_origin" ? i ? -675.0f : 1210.0f : i % 5 ? 0.0f : 2.0f; return true; }, "a_position", "u_viewProjectionMatrix", by, names);
    ok = moves == (want != nullptr) && (!want || (by[0] == want[0] && by[1] == want[1] && by[2] == want[2]));
  } catch (const std::exception& e) { problem = e.what(); }
  std::printf("%-12s %s: %s %g %g %g %s\n", name, ok ? "ok" : "WRONG", moves ? "moved by" : "not moved", by[0], by[1], by[2], problem.c_str()); g_failed += !ok;
}

int main() {
  const double moved[3] = { -1210, 0, 675 }, still[3] = { 0, 0, 0 };
  checkMoved("origin", "gl_Position = u_viewProjectionMatrix * vec4(a_position.x - u_origin.x, a_position.y, a_position.z - u_origin.y, 1.0);", moved);
  checkMoved("origin, var", "vec3 p = a_position; p.xz -= u_origin; gl_Position = u_viewProjectionMatrix * vec4(p, 1.0);", moved);
  checkMoved("no origin", "gl_Position = u_viewProjectionMatrix * vec4(a_position, 1.0);", still);
  checkMoved("world matrix", "gl_Position = u_viewProjectionMatrix * (u_worldMatrix * vec4(a_position, 1.0));", nullptr);
  checkMoved("waves", "gl_Position = u_viewProjectionMatrix * vec4(a_position.x, a_position.y + sin(a_position.x), a_position.z, 1.0);", nullptr);

  // Unity through HLSLcc, with a flip and a cutoff, and a mask texture that is no color.
  check("unity", R"(#version 300 es
#define HLSLCC_ENABLE_UNIFORM_BUFFERS 1
uniform vec4 hlslcc_mtx4x4unity_ObjectToWorld[4]; uniform vec4 hlslcc_mtx4x4unity_MatrixVP[4]; uniform vec4 _MainTex_ST;
in highp vec4 in_POSITION0; in highp vec2 in_TEXCOORD0; out highp vec2 vs_TEXCOORD0; vec4 u_xlat0; vec4 u_xlat1;
void main() {
    u_xlat0 = in_POSITION0.yyyy * hlslcc_mtx4x4unity_ObjectToWorld[1];
    u_xlat0 = hlslcc_mtx4x4unity_ObjectToWorld[0] * in_POSITION0.xxxx + u_xlat0;
    u_xlat1 = u_xlat0.yyyy * hlslcc_mtx4x4unity_MatrixVP[1];
    gl_Position = u_xlat1;
    u_xlat0.xy = vec2(in_TEXCOORD0.x * float(1.0), in_TEXCOORD0.y * float(-1.0) + float(1.0));
    vs_TEXCOORD0.xy = u_xlat0.xy * _MainTex_ST.xy + _MainTex_ST.zw;
    return;
})", R"(#version 300 es
precision highp float; precision highp int;
#if HLSLCC_ENABLE_UNIFORM_BUFFERS
#define UNITY_UNIFORM
#else
#define UNITY_UNIFORM uniform
#endif
uniform mediump vec4 _Color; uniform mediump float _Cutoff; uniform mediump sampler2D _Mask; uniform mediump sampler2D _MainTex;
in highp vec2 vs_TEXCOORD0; layout(location = 0) out mediump vec4 SV_Target0; vec4 u_xlat0; mediump vec4 u_xlat16_0; bool u_xlatb0; mediump float u_xlat16_1; mediump vec4 u_xlat16_2;
void main() {
    u_xlat16_0 = texture(_MainTex, vs_TEXCOORD0.xy); u_xlat16_2 = texture(_Mask, vs_TEXCOORD0.xy);
    u_xlat16_1 = u_xlat16_0.w * _Color.w + (-_Cutoff);
#ifdef UNITY_ADRENO_ES3
    u_xlatb0 = !!(u_xlat16_1<0.0);
#else
    u_xlatb0 = u_xlat16_1<0.0;
#endif
    if(((int(u_xlatb0) * int(0xffffffffu)))!=0){discard;}
    SV_Target0.xyz = u_xlat16_0.xyz * _Color.xyz * u_xlat16_2.www; SV_Target0.w = 1.0;
    return;
})", { { "_MainTex_ST", { 2, 2, 0.25f, 0 } }, { "_Color", { 1, 0.9f, 0.8f, 1 } }, { "_Cutoff", { 0.3f } } }, "_MainTex", { "_MainTex", "in_TEXCOORD0", { 2, 0, 0.25f, 0, -2, 2 }, 1, 0.3f });

  // Names that say nothing. The normal map comes first and is bound to the friendlier name. Cutout is only mentioned.
  check("no names", R"(attribute vec3 a0; attribute vec4 a1; attribute vec4 aColor; uniform mat4 m; uniform vec2 atlas; varying vec2 v0;
void main() { gl_Position = m * vec4(a0 + aColor.xyz * aColor.a, 1.0); v0 = vec2(a1.z, 1.0 - a1.w) / atlas; })", R"(#ifdef GL_ES
precision mediump float;
#endif
uniform sampler2D tex0; uniform sampler2D s1; varying vec2 v0; uniform vec3 sun;
void main() { vec3 n = normalize(texture2D(tex0, v0).xyz * 2.0 - 0.9); float l = max(dot(n, sun), 0.2); vec4 c = texture2D(s1, v0);
#ifdef ALPHA_TEST
  if (c.a < 0.5) discard;
#endif
  gl_FragColor = vec4(c.rgb * l, c.a); /* discard */ })", { { "sun", { 0, 0.6f, 0.8f } }, { "atlas", { 4, 2 } } }, "tex0", { "s1", "a1", { 0.25f, 0, 0, 0, -0.5f, 0.5f }, 0, 0, "aColor", false, false });

  // SPIRV-Cross, as in Unreal and Godot: blocks with an instance name, structs, arrays and functions.
  check("spirv-cross", R"(#version 310 es
struct Item { mat4 model; vec4 uvTransform; };
layout(std140, binding = 1) uniform Items { Item items[4]; int which; } _22;
layout(location = 0) in vec4 _POSITION; layout(location = 1) in vec2 _UV; layout(location = 3) out vec2 _uv; layout(location = 4) out mediump vec3 _light;
vec2 place(vec2 p, Item it) { return (p * it.uvTransform.xy) + it.uvTransform.zw; }
void main() { int i = _22.which; vec4 w = _22.items[i].model * _POSITION; gl_Position = w; _uv = place(_UV, _22.items[i]); _light = vec3(0.5); })", R"(#version 310 es
precision mediump float;
layout(binding = 0) uniform mediump sampler2D _s0; layout(location = 3) in vec2 _uv; layout(location = 4) in vec3 _light; layout(location = 0) out vec4 _out;
void shade(inout vec4 c, in vec3 l) { for (int i = 0; i < 2; i++) { c.xyz *= (l + vec3(0.5)); } }
void main() { vec4 _30 = texture(_s0, vec2(_uv.y, _uv.x)); do { if (_30.w <= 0.004) { discard; } break; } while (false); shade(_30, _light); _out = _30; })",
    { { "Items.which", { 2 } }, { "Items.items[2].uvTransform", { 0.5f, 0.5f, 0, 0.5f } } }, "_s0", { "_s0", "_UV", { 0, 0.5f, 0.5f, 0.5f, 0, 0 }, 1, 0.004f });

  // Irrlicht and Luanti: sunlight in the vertex alpha, a texture matrix, macros, and a loop that needs a value from the picture.
  check("irrlicht", R"(#version 300 es
#define ATTRIBUTE(type, name) in type name
#define VARYING out
ATTRIBUTE(highp vec4, inVertexPosition); ATTRIBUTE(mediump vec2, inTexCoord0); ATTRIBUTE(lowp vec4, inVertexColor); VARYING lowp vec4 varColor; VARYING float night;
uniform mat4 mTexture; uniform mat4 mWorldViewProj; VARYING mediump vec2 varTexCoord;
void main(void) { varTexCoord = (mTexture * vec4(inTexCoord0.xy, 1.0, 1.0)).st; gl_Position = mWorldViewProj * inVertexPosition; varColor = vec4(inVertexColor.rgb * (0.4 + 0.6 * inVertexColor.a), 1.0); night = 1.0 - inVertexColor.a; })", R"(#version 300 es
precision mediump float; uniform sampler2D baseTexture; in mediump vec2 varTexCoord; in lowp vec4 varColor; in float night; out vec4 outColor;
#define gl_FragColor outColor
#define texture2D texture
const float K[2] = float[2](0.5, 1.0);
void main(void) { vec4 base = texture2D(baseTexture, varTexCoord.st).rgba;
#ifdef USE_DISCARD
  if (base.a == 0.0) discard;
#endif
  float s = 0.0; int n = 0; while (s < 1.0 && n < 8) { s += K[1] * 0.25; ++n; }
  gl_FragColor = vec4(base.rgb * varColor.rgb * clamp(s, 0.0, 1.0) * (1.0 - 0.1 * night), base.a); })", { { "mTexture", { 0, 1, 0, 0, -1, 0, 0, 0, 0, 0, 1, 0, 1, 0, 0, 1 } } }, "baseTexture", { "baseTexture", "inTexCoord0", { 0, -1, 1, 1, 0, 0 }, 0, 0, "inVertexColor", true, false, true });
  std::printf(g_failed ? "shader reader: %d WRONG\n" : "shader reader: all shaders understood\n", g_failed);
  return g_failed != 0;
}
