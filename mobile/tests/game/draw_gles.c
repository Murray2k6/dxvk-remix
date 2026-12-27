#include "game.h"

#include <EGL/egl.h>
#include <GLES3/gl3.h>
#include <android/log.h>
#include <stdlib.h>
#include <string.h>

#define LOG(...) __android_log_print(ANDROID_LOG_INFO, "ShellBeach", __VA_ARGS__)

static EGLDisplay g_display;
static EGLSurface g_surface;
static EGLContext g_context;
static GLuint g_scene, g_bars, g_textures[kTextures], g_barBuffer, g_barArray;
static GLint g_viewProjection, g_world, g_color, g_light;
static struct { GLuint array; GLsizei indices; } g_meshes[kMeshes];

static const char kSceneVert[] = "#version 300 es\n"
  "uniform mat4 u_viewProjection; uniform mat4 u_world; uniform vec4 u_color; uniform vec3 u_light;\n"
  "layout(location = 0) in vec3 a_position; layout(location = 1) in vec3 a_normal; layout(location = 2) in vec2 a_texcoord; layout(location = 3) in vec4 a_color;\n"
  "out vec2 v_uv; out vec4 v_shade;\n"
  "void main() {\n"
  "  gl_Position = u_viewProjection * (u_world * vec4(a_position, 1.0));\n"
  "  v_uv = a_texcoord;\n"
  "  v_shade = vec4(a_color.rgb * u_color.rgb * (0.3 + 0.7 * max(dot(mat3(u_world) * a_normal, u_light), 0.0)), a_color.a * u_color.a);\n"
  "}\n";
static const char kSceneFrag[] = "#version 300 es\nprecision mediump float; uniform sampler2D u_mainTex; in vec2 v_uv; in vec4 v_shade; out vec4 result;\nvoid main() { result = texture(u_mainTex, v_uv) * v_shade; }\n";
static const char kBarsVert[] = "#version 300 es\nlayout(location = 0) in vec2 a_place; layout(location = 1) in vec4 a_color; out vec4 v_color;\nvoid main() { gl_Position = vec4(a_place, 0.0, 1.0); v_color = a_color; }\n";
static const char kBarsFrag[] = "#version 300 es\nprecision mediump float; in vec4 v_color; out vec4 result;\nvoid main() { result = v_color; }\n";

static GLuint program(const char* vert, const char* frag) {
  const GLuint p = glCreateProgram();
  const char* const text[2] = { vert, frag };
  for (int k = 0; k < 2; ++k) {
    const GLuint s = glCreateShader(k ? GL_FRAGMENT_SHADER : GL_VERTEX_SHADER);
    glShaderSource(s, 1, &text[k], NULL);
    glCompileShader(s);
    glAttachShader(p, s);
  }
  glLinkProgram(p);
  GLint ok;
  glGetProgramiv(p, GL_LINK_STATUS, &ok);
  if (!ok) {
    char log[400];
    glGetProgramInfoLog(p, sizeof(log), NULL, log);
    LOG("shader: %s", log);
  }
  return p;
}

static int start(void* window) {
  const EGLint want[] = { EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT, EGL_SURFACE_TYPE, EGL_WINDOW_BIT, EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_DEPTH_SIZE, 16, EGL_NONE }, version[] = { EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE };
  EGLConfig config;
  EGLint n;
  g_display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
  if (!eglInitialize(g_display, NULL, NULL) || !eglChooseConfig(g_display, want, &config, 1, &n) || !n) {
    return 0;
  }
  g_surface = eglCreateWindowSurface(g_display, config, (EGLNativeWindowType)window, NULL);
  g_context = eglCreateContext(g_display, config, EGL_NO_CONTEXT, version);
  if (g_context == EGL_NO_CONTEXT || !eglMakeCurrent(g_display, g_surface, g_surface, g_context)) {
    return 0;
  }
  LOG("OpenGL ES draws with %s", (const char*)glGetString(GL_RENDERER));
  g_scene = program(kSceneVert, kSceneFrag);
  g_bars = program(kBarsVert, kBarsFrag);
  g_viewProjection = glGetUniformLocation(g_scene, "u_viewProjection"); g_world = glGetUniformLocation(g_scene, "u_world"); g_color = glGetUniformLocation(g_scene, "u_color"); g_light = glGetUniformLocation(g_scene, "u_light");
  uint8_t* const pixels = malloc(kTextureSize * kTextureSize * 4);
  glGenTextures(kTextures, g_textures);
  for (int t = 0; t < kTextures; ++t) {
    gameTexture(t, pixels);
    glBindTexture(GL_TEXTURE_2D, g_textures[t]);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, kTextureSize, kTextureSize, 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
    glGenerateMipmap(GL_TEXTURE_2D);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
  }
  free(pixels);
  Mesh meshes[kMeshes];
  gameMeshes(meshes);
  for (int m = 0; m < kMeshes; ++m) {
    GLuint buffers[2];
    glGenVertexArrays(1, &g_meshes[m].array);
    glBindVertexArray(g_meshes[m].array);
    glGenBuffers(2, buffers);
    glBindBuffer(GL_ARRAY_BUFFER, buffers[0]);
    glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)(meshes[m].vertexCount * sizeof(Vertex)), meshes[m].vertices, GL_STATIC_DRAW);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, buffers[1]);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, (GLsizeiptr)(meshes[m].indexCount * 2), meshes[m].indices, GL_STATIC_DRAW);
    for (GLuint a = 0; a < 4; ++a) {
      glEnableVertexAttribArray(a);
    }
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(Vertex), (void*)offsetof(Vertex, p));
    glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, sizeof(Vertex), (void*)offsetof(Vertex, n));
    glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, sizeof(Vertex), (void*)offsetof(Vertex, uv));
    glVertexAttribPointer(3, 4, GL_UNSIGNED_BYTE, GL_TRUE, sizeof(Vertex), (void*)offsetof(Vertex, c));
    g_meshes[m].indices = (GLsizei)meshes[m].indexCount;
    free(meshes[m].vertices);
    free(meshes[m].indices);
  }
  glGenVertexArrays(1, &g_barArray);
  glBindVertexArray(g_barArray);
  glGenBuffers(1, &g_barBuffer);
  glBindBuffer(GL_ARRAY_BUFFER, g_barBuffer);
  glEnableVertexAttribArray(0);
  glEnableVertexAttribArray(1);
  glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 24, (void*)0);
  glVertexAttribPointer(1, 4, GL_FLOAT, GL_FALSE, 24, (void*)8);
  return glGetError() == GL_NO_ERROR;
}

static void size(int* width, int* height) {
  EGLint w = 1, h = 1;
  eglQuerySurface(g_display, g_surface, EGL_WIDTH, &w);
  eglQuerySurface(g_display, g_surface, EGL_HEIGHT, &h);
  *width = w; *height = h;
}

static void frame(const Scene* s) {
  static float bars[kMaxBars * 6][6];
  int w, h;
  float m[16];
  size(&w, &h);
  viewProjection(s, (float)w / (float)h, 0, m);
  glViewport(0, 0, w, h);
  glClearColor(0.55f, 0.75f, 0.92f, 1);
  glDepthMask(GL_TRUE);
  glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
  glEnable(GL_DEPTH_TEST);
  glDepthFunc(GL_LEQUAL);
  glEnable(GL_CULL_FACE);
  glDisable(GL_BLEND);
  glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
  glUseProgram(g_scene);
  glUniformMatrix4fv(g_viewProjection, 1, GL_FALSE, m);
  glUniform3f(g_light, 0.42f, 0.78f, 0.46f);
  for (int i = 0; i < s->drawCount; ++i) {
    const Draw* const d = &s->draws[i];
    if (d->color[3] < 1) {
      glEnable(GL_BLEND);
      glDisable(GL_CULL_FACE);
      glDepthMask(GL_FALSE);
    }
    glBindTexture(GL_TEXTURE_2D, g_textures[d->texture]);
    glUniformMatrix4fv(g_world, 1, GL_FALSE, d->world);
    glUniform4fv(g_color, 1, d->color);
    glBindVertexArray(g_meshes[d->mesh].array);
    glDrawElements(GL_TRIANGLES, g_meshes[d->mesh].indices, GL_UNSIGNED_SHORT, NULL);
  }
  for (int i = 0; i < s->barCount * 6; ++i) {
    static const uint8_t corners[6][2] = { { 0, 0 }, { 1, 0 }, { 0, 1 }, { 1, 0 }, { 1, 1 }, { 0, 1 } };
    const Bar* const b = &s->bars[i / 6];
    bars[i][0] = (corners[i % 6][0] ? b->x1 : b->x0) * 2 - 1; bars[i][1] = 1 - (corners[i % 6][1] ? b->y1 : b->y0) * 2;
    memcpy(&bars[i][2], b->color, 16);
  }
  glDisable(GL_DEPTH_TEST);
  glDisable(GL_CULL_FACE);
  glEnable(GL_BLEND);
  glUseProgram(g_bars);
  glBindVertexArray(g_barArray);
  glBindBuffer(GL_ARRAY_BUFFER, g_barBuffer);
  glBufferData(GL_ARRAY_BUFFER, s->barCount * 6 * 24, bars, GL_STREAM_DRAW);
  glDrawArrays(GL_TRIANGLES, 0, s->barCount * 6);
  eglSwapBuffers(g_display, g_surface);
}

static void stop(void) {
  eglMakeCurrent(g_display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
  eglDestroySurface(g_display, g_surface);
}

static int shot(const char* path) {
  (void)path;
  return 0;
}

const Renderer kGles = { "OPENGL", start, frame, stop, size, shot };
