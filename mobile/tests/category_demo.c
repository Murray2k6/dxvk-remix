// Small scenes for single texture categories. usage: category_demo lightmap|terrain|culled|ball|screen|light|cutout|moving|tiles FRAMES OUT.ppm
// REMIX_DEMO_SET="FRAME KEY VALUE" changes a setting of the ray tracer before that frame.
// REMIX_DEMO_PACE=MILLISECONDS waits after each frame but the last two.
// REMIX_DEMO_SHEET=1 puts the ground and the objects on one sheet of 4 x 4 pictures and into one draw, as games with blocks do.
#define _GNU_SOURCE
#include <dlfcn.h>
#include <remix_mobile.h>
#include <EGL/egl.h>
#include <GLES3/gl3.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

enum { kWidth = 640, kHeight = 360 };
static GLuint program, unit;
static float vertices[20000][7];   // position, texture coordinates, coordinates in the lightmap
static int count;

static GLuint makeShader(GLenum type, const char* text) {
  const GLuint shader = glCreateShader(type);
  glShaderSource(shader, 1, &text, 0);
  glCompileShader(shader);
  return shader;
}

static GLuint makeTexture(int kind, int r, int g, int b, int a) {
  unsigned char pixels[16 * 16 * 4];
  for (int i = 0; i < 16 * 16; ++i) {
    const int x = i % 16, y = i / 16, c[4] = { r, g, b, kind == 1 ? (x < 8 ? 255 : 0) : kind == 3 ? (x > 4 && x < 11 && y > 4 && y < 11 ? 0 : 255) : a };
    for (int k = 0; k < 4; ++k) pixels[i * 4 + k] = (unsigned char)(kind == 2 && k < 3 ? 100 + x * 5 + y * 4 : c[k]);
  }
  GLuint texture;
  glGenTextures(1, &texture);
  glBindTexture(GL_TEXTURE_2D, texture);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 16, 16, 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
  return texture;
}

static void corner(float x, float y, float z, float u, float v) {
  const float p[7] = { x, y, z, u, v, u * 0.5f, v * 0.5f };
  memcpy(vertices[count++], p, sizeof(p));
}

static void quad(const float* a, const float* b, const float* c, const float* d) {
  corner(a[0], a[1], a[2], 0, 0); corner(b[0], b[1], b[2], 1, 0); corner(c[0], c[1], c[2], 1, 1);
  corner(a[0], a[1], a[2], 0, 0); corner(c[0], c[1], c[2], 1, 1); corner(d[0], d[1], d[2], 0, 1);
}

static float g_slide;
static int g_fromSide;   // the second camera: from the right, looking left
static void draw(int first, int n, GLuint color, GLuint light) {
  const float s = 1.6f, ahead[16] = { s * 9 / 16, 0, 0, 0, 0, s, 0, 0, 0, 0, -1.002f, -1, -g_slide * s * 9 / 16, -1.6f * s, -0.2002f, 0 };
  static const float side[16] = { 0, 0, -1.002f, -1, 0, 1.6f, 0, 0, -0.9f, 0, 0, 0, -4.5f, -1.6f, 4.8098f, 5 };
  const float* p = g_fromSide ? side : ahead;
  glUniformMatrix4fv(glGetUniformLocation(program, "u_viewProjection"), 1, GL_FALSE, p);
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, light);
  glActiveTexture(GL_TEXTURE1);
  glBindTexture(GL_TEXTURE_2D, color);
  glDrawArrays(GL_TRIANGLES, first, n);
}

int main(int argc, char** argv) {
  if (argc < 4) return 2;
  EGLDisplay display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
  eglInitialize(display, 0, 0);
  const EGLint wanted[] = { EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT, EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_DEPTH_SIZE, 24, EGL_NONE };
  EGLConfig config;
  EGLint found;
  eglChooseConfig(display, wanted, &config, 1, &found);
  const EGLint size[] = { EGL_WIDTH, kWidth, EGL_HEIGHT, kHeight, EGL_NONE }, version[] = { EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE };
  eglBindAPI(EGL_OPENGL_ES_API);
  EGLSurface surface = eglCreatePbufferSurface(display, config, size);
  eglMakeCurrent(display, surface, surface, eglCreateContext(display, config, 0, version));

  const int lightmap = !strcmp(argv[1], "lightmap"), terrain = !strcmp(argv[1], "terrain"), culled = !strcmp(argv[1], "culled"), ball = !strcmp(argv[1], "ball");
  const int screen = !strcmp(argv[1], "screen"), lamp = !strcmp(argv[1], "light"), cutout = !strcmp(argv[1], "cutout"), moving = !strcmp(argv[1], "moving");
  // Both textures have names that say nothing. The first one is the lightmap.
  program = glCreateProgram();
  glAttachShader(program, makeShader(GL_VERTEX_SHADER, "attribute vec3 position; attribute vec2 uvA, uvB; uniform mat4 u_viewProjection; varying vec2 a, b; void main() { gl_Position = u_viewProjection * vec4(position, 1.0); a = uvA; b = uvB; }"));
  glAttachShader(program, makeShader(GL_FRAGMENT_SHADER, lightmap ? "precision mediump float; uniform sampler2D tex0, tex1; varying vec2 a, b; void main() { gl_FragColor = vec4(texture2D(tex0, b).rgb * texture2D(tex1, a).rgb * 2.0, 1.0); }"
    : lamp ? "precision mediump float; uniform sampler2D tex1; uniform vec3 lightPosition, lightColor; varying vec2 a, b; void main() { gl_FragColor = vec4(texture2D(tex1, a).rgb * (0.2 + lightColor / (1.0 + dot(lightPosition, lightPosition))), 1.0); }"
    : cutout ? "precision mediump float; uniform sampler2D tex1; varying vec2 a, b; void main() { vec4 c = texture2D(tex1, a); if (c.a < 0.5) discard; gl_FragColor = c; }"
    : "precision mediump float; uniform sampler2D tex1; varying vec2 a, b; void main() { gl_FragColor = texture2D(tex1, a); }"));
  glBindAttribLocation(program, 0, "position");
  glBindAttribLocation(program, 1, "uvA");
  glBindAttribLocation(program, 2, "uvB");
  glLinkProgram(program);
  glUseProgram(program);
  glUniform1i(glGetUniformLocation(program, "tex0"), 0);
  glUniform1i(glGetUniformLocation(program, "tex1"), 1);

  glUniform3f(glGetUniformLocation(program, "lightPosition"), 1.5f, 1.2f, -4.5f);
  glUniform3f(glGetUniformLocation(program, "lightColor"), 1, 0.3f, 0.1f);

  const float y = 0, floorAt[4][3] = { { -6, y, 1 }, { 6, y, 1 }, { 6, y, -14 }, { -6, y, -14 } };
  quad(floorAt[0], floorAt[1], floorAt[2], floorAt[3]);
  const int first = count;
  if (terrain) quad(floorAt[0], floorAt[1], floorAt[2], floorAt[3]);
  if (cutout) for (int k = 0; k < 400; ++k) {                                // a curtain with one large hole
    const float x = (k % 20) * 0.2f, h = (k / 20) * 0.13f;
    corner(-2 + x, 0.2f + h, -5, x / 4, h / 2.6f); corner(-1.8f + x, 0.2f + h, -5, x / 4 + 0.05f, h / 2.6f); corner(-1.8f + x, 0.33f + h, -5, x / 4 + 0.05f, h / 2.6f + 0.05f);
    corner(-2 + x, 0.2f + h, -5, x / 4, h / 2.6f); corner(-1.8f + x, 0.33f + h, -5, x / 4 + 0.05f, h / 2.6f + 0.05f); corner(-2 + x, 0.33f + h, -5, x / 4, h / 2.6f + 0.05f);
  }
  if (screen) {                                                              // a pillar on the left, and a screen on the right
    const float pillar[8][3] = { { -2.3f, 0, -4.7f }, { -1.7f, 0, -4.7f }, { -1.7f, 1.6f, -4.7f }, { -2.3f, 1.6f, -4.7f }, { -2.3f, 0, -5.3f }, { -1.7f, 0, -5.3f }, { -1.7f, 1.6f, -5.3f }, { -2.3f, 1.6f, -5.3f } };
    quad(pillar[0], pillar[1], pillar[2], pillar[3]); quad(pillar[1], pillar[5], pillar[6], pillar[2]); quad(pillar[4], pillar[0], pillar[3], pillar[7]); quad(pillar[5], pillar[4], pillar[7], pillar[6]);
  }
  const int last = count;
  if (screen) { const float glass[4][3] = { { 0.2f, 0.4f, -4 }, { 2.2f, 0.4f, -4 }, { 2.2f, 2.4f, -4 }, { 0.2f, 2.4f, -4 } }; quad(glass[0], glass[1], glass[2], glass[3]); }
  if (culled) {                                                              // a slab above the view
    const float slab[4][3] = { { -1, 9, -6 }, { 1, 9, -6 }, { 1, 9, -9 }, { -1, 9, -9 } };
    quad(slab[0], slab[1], slab[2], slab[3]);
    quad(slab[1], slab[0], slab[3], slab[2]);
  }
  if (ball) for (int r = 0; r < 5; ++r) for (int k = 0; k < 8; ++k) {
    float p[4][3];
    for (int c = 0; c < 4; ++c) {
      const float up = ((r + (c > 1)) / 5.0f - 0.5f) * 3.14159f, round = -(k + (c == 1 || c == 2)) * 0.785398f;
      p[c][0] = 1.2f * cosf(up) * cosf(round); p[c][1] = 1.4f + 1.2f * sinf(up); p[c][2] = -4.5f + 1.2f * cosf(up) * sinf(round);
    }
    quad(p[0], p[1], p[2], p[3]);
  }
  if (!terrain && !culled && !ball && !screen && !cutout) { const float block[4][3] = { { -0.4f, 0, -5 }, { 0.4f, 0, -5 }, { 0.4f, 0.8f, -5 }, { -0.4f, 0.8f, -5 } }; quad(block[0], block[1], block[2], block[3]); }
  const int sheet = getenv("REMIX_DEMO_SHEET") != 0;
  for (int i = 0; sheet && i < count; ++i) {                                // picture 0 for the ground, 5 for the rest
    vertices[i][3] = (vertices[i][3] + (i < first ? 0 : 1)) / 4;
    vertices[i][4] = (vertices[i][4] + (i < first ? 0 : 1)) / 4;
  }
  glGenBuffers(1, &unit);
  glBindBuffer(GL_ARRAY_BUFFER, unit);
  glBufferData(GL_ARRAY_BUFFER, count * (GLsizeiptr)sizeof(vertices[0]), vertices, GL_STATIC_DRAW);
  for (GLuint i = 0; i < 3; ++i) {
    glEnableVertexAttribArray(i);
    glVertexAttribPointer(i, i ? 2 : 3, GL_FLOAT, GL_FALSE, sizeof(vertices[0]), (void*)(size_t)(i ? 4 + i * 8 : 0));
  }
  const GLuint ground = makeTexture(!strcmp(argv[1], "tiles") ? 2 : 0, 170, 60, 50, 255), light = makeTexture(2, 0, 0, 0, 255), other = terrain ? makeTexture(1, 60, 170, 70, 0) : cutout ? makeTexture(3, 200, 180, 90, 0) : makeTexture(0, 200, 180, 90, 255);
  GLuint both = 0;
  if (sheet) {
    static unsigned char pixels[64 * 64 * 4];
    for (int i = 0; i < 64 * 64; ++i) {
      const int gold = i % 64 >= 16 && i / 64 >= 16;
      const unsigned char c[4] = { gold ? 200 : 170, gold ? 180 : 60, gold ? 90 : 50, 255 };
      memcpy(pixels + i * 4, c, 4);
    }
    glGenTextures(1, &both);
    glBindTexture(GL_TEXTURE_2D, both);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 64, 64, 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
  }
  glEnable(GL_DEPTH_TEST);
  glDepthFunc(GL_LEQUAL);
  GLuint picture = 0, target = 0, depth = 0;
  if (screen) {
    picture = makeTexture(0, 0, 0, 0, 255);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 128, 128, 0, GL_RGBA, GL_UNSIGNED_BYTE, 0);
    glGenRenderbuffers(1, &depth);
    glBindRenderbuffer(GL_RENDERBUFFER, depth);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT16, 128, 128);
    glGenFramebuffers(1, &target);
    glBindFramebuffer(GL_FRAMEBUFFER, target);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, picture, 0);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, depth);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
  }
  const int frames = atoi(argv[2]);
  int setAt = -1;
  char key[64] = "", value[64] = "";
  if (getenv("REMIX_DEMO_SET")) sscanf(getenv("REMIX_DEMO_SET"), "%d %63s %63s", &setAt, key, value);
  for (int i = 0; i < frames; ++i) {
    if (getenv("REMIX_DEMO_PACE") && i && i < frames - 1) usleep((useconds_t)atoi(getenv("REMIX_DEMO_PACE")) * 1000);
    PFN_remixapi_InitializeLibrary start = i == setAt ? (PFN_remixapi_InitializeLibrary)dlsym(RTLD_DEFAULT, "remixapi_InitializeLibrary") : 0;
    if (start) {
      remixapi_InitializeLibraryInfo info = { REMIXAPI_STRUCT_TYPE_INITIALIZE_LIBRARY_INFO, 0, REMIXAPI_VERSION_MAKE(REMIXAPI_VERSION_MAJOR, REMIXAPI_VERSION_MINOR, REMIXAPI_VERSION_PATCH) };
      remixapi_Interface remix;
      if (start(&info, &remix) || remix.SetConfigVariable(key, value)) return 3;
    }
    glClearColor(0.4f, 0.6f, 0.9f, 1);
    if (moving) g_slide = i * 0.12f - frames * 0.12f;
    if (screen) {
      g_fromSide = 1;
      glBindFramebuffer(GL_FRAMEBUFFER, target);
      glViewport(0, 0, 128, 128);
      glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
      draw(0, first, ground, light);
      draw(first, last - first, other, light);
      glBindFramebuffer(GL_FRAMEBUFFER, 0);
      glViewport(0, 0, kWidth, kHeight);
      g_fromSide = 0;
    }
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    draw(0, sheet ? count : first, sheet ? both : ground, light);
    if (terrain) {
      glEnable(GL_BLEND);
      glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    }
    if (!sheet && (!culled || i < frames / 2)) draw(first, (screen ? last : count) - first, other, light);  // later, the game finds that the slab is out of view
    if (screen) draw(last, count - last, picture, light);
    glDisable(GL_BLEND);
    if (i == frames - 1) {
      static unsigned char pixels[kWidth * kHeight * 4];
      eglSwapBuffers(display, surface);
      glReadPixels(0, 0, kWidth, kHeight, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
      FILE* f = fopen(argv[3], "wb");
      fprintf(f, "P6\n%d %d\n255\n", kWidth, kHeight);
      for (int row = kHeight - 1; row >= 0; --row) for (int x = 0; x < kWidth; ++x) fwrite(pixels + (row * kWidth + x) * 4, 1, 3, f);
      fclose(f);
    } else {
      eglSwapBuffers(display, surface);
    }
  }
  return 0;
}
