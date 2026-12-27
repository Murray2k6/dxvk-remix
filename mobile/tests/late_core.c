// A program that draws a menu, then loads a library and starts it within the same frame, like an emulator with its cores.
// The library draws a scene into an image, with a matrix whose name says nothing: a sky dome, the depth cleared, a floor and a wall
// with holes marked by a color. With LATE_CAMERAS set, the floor has the camera in its own matrix, and the wall another depth range,
// as in games for the PSP. With LATE_SCREEN set, the vertices are already
// projected when OpenGL gets them, as from emulators of the N64, and LATE_WALK moves and turns the camera. usage: late_core LIBRARY FRAMES OUT.ppm
#include <GLES3/gl3.h>
#include <math.h>
#include <stdint.h>
#include <stdlib.h>

#ifdef LATE_CORE
static GLuint screenProgram, splitProgram, worldProgram, skyProgram, worldTexture, skyTexture, buffers[2];
static float g_world[(80 * 80 + 1) * 6][5];

static GLuint makeProgram(const char* vs, const char* fs) {
  const GLuint program = glCreateProgram();
  for (int i = 0; i < 2; ++i) {
    const GLuint shader = glCreateShader(i ? GL_FRAGMENT_SHADER : GL_VERTEX_SHADER);
    glShaderSource(shader, 1, i ? &fs : &vs, 0);
    glCompileShader(shader);
    glAttachShader(program, shader);
  }
  glBindAttribLocation(program, 0, "position");
  glBindAttribLocation(program, 1, "uv");
  glLinkProgram(program);
  return program;
}

static GLuint makeTexture(int width, int height, const uint8_t* pixels, GLenum wrap) {
  GLuint texture;
  glGenTextures(1, &texture);
  glBindTexture(GL_TEXTURE_2D, texture);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, wrap);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, wrap);
  return texture;
}

enum { kRings = 12, kSides = 24, kDome = kRings * kSides * 6 };

static void domePoint(float* v, int ring, int side) {
  const float up = (ring / (float)kRings - 0.5f) * 3.14159f, around = side * 6.28318f / kSides;
  v[0] = cosf(up) * cosf(around);
  v[1] = sinf(up);
  v[2] = cosf(up) * sinf(around);
  v[3] = 0;
  v[4] = ring / (float)kRings;
}

__attribute__((visibility("default"))) void coreStart(void) {
  static const char* const kWorldVs = "attribute vec4 position; attribute vec2 uv; uniform mat4 stuff; varying vec2 at; void main() { gl_Position = stuff * position; at = uv; }";
  static const char* const kWorldFs = "precision mediump float; uniform sampler2D picture; varying vec2 at; void main() { vec3 c = vec3(texture2D(picture, at)); if (c == vec3(1.0, 0.0, 1.0)) discard; gl_FragColor = vec4(c, 1.0); }";
  static const char* const kSkyFs = "precision mediump float; uniform sampler2D picture; uniform float hour; varying vec2 at; void main() { gl_FragColor = texture2D(picture, vec2(hour, at.t)); }";
  worldProgram = makeProgram(kWorldVs, kWorldFs);
  skyProgram = makeProgram(kWorldVs, kSkyFs);
  screenProgram = makeProgram("attribute vec4 position; attribute vec2 uv; varying vec2 at; void main() { gl_Position = position; at = uv; }", kWorldFs);
  splitProgram = makeProgram("attribute vec4 position; attribute vec2 uv; uniform mat4 u_world, u_view, u_proj; varying vec2 at; void main() { gl_Position = u_proj * u_view * u_world * position; at = uv; }", kWorldFs);

  uint8_t pixels[32 * 32 * 4];
  for (int i = 0; i < 32 * 32; ++i) {
    const int hole = (i / 4 + i / 128) & 1, wall = i % 32 >= 16;
    const uint8_t c[4] = { hole && wall ? 255 : wall ? 190 : 90, hole && wall ? 0 : wall ? 170 : 150, hole && wall ? 255 : wall ? 150 : 70, 255 };
    for (int k = 0; k < 4; ++k) pixels[i * 4 + k] = c[k];
  }
  worldTexture = makeTexture(32, 32, pixels, GL_CLAMP_TO_EDGE);
  for (int i = 0; i < 64; ++i) {
    const uint8_t c[4] = { (uint8_t)(200 - 3 * (i / 2)), (uint8_t)(210 - 2 * (i / 2)), 230, 255 };
    for (int k = 0; k < 4; ++k) pixels[i * 4 + k] = c[k];
  }
  skyTexture = makeTexture(2, 32, pixels, GL_CLAMP_TO_EDGE);

  static float dome[kDome][5];
  int n = 0;
  for (int r = 0; r < kRings; ++r) for (int s = 0; s < kSides; ++s) {
    static const int corner[6][2] = { { 0, 0 }, { 1, 0 }, { 1, 1 }, { 0, 0 }, { 1, 1 }, { 0, 1 } };
    for (int k = 0; k < 6; ++k) domePoint(dome[n++], r + corner[k][0], s + corner[k][1]);
  }
  // A floor of many tiles, so that the world has more triangles than the sky, and a wall on it.
  enum { kTiles = 80 };
  float (*const world)[5] = g_world;
  int m = 0;
  for (int t = 0; t <= kTiles * kTiles; ++t) {
    static const float quad[6][2] = { { 0, 0 }, { 0, 1 }, { 1, 1 }, { 0, 0 }, { 1, 1 }, { 1, 0 } };
    for (int k = 0; k < 6; ++k) {
      const float u = quad[k][0], v = quad[k][1];
      float* p = world[m++];
      if (t < kTiles * kTiles) { p[0] = (t % kTiles - kTiles / 2 + u) * 0.5f; p[1] = 0; p[2] = -(t / kTiles + v) * 0.5f + 2; p[3] = 0.02f + u * 0.4f; p[4] = v; }
      else { p[0] = -2 + 4 * u; p[1] = 2.5f * v; p[2] = -6; p[3] = 0.52f + u * 0.46f; p[4] = v; }
    }
  }
  glGenBuffers(2, buffers);
  glBindBuffer(GL_ARRAY_BUFFER, buffers[0]);
  glBufferData(GL_ARRAY_BUFFER, sizeof(dome), dome, GL_STATIC_DRAW);
  glBindBuffer(GL_ARRAY_BUFFER, buffers[1]);
  glBufferData(GL_ARRAY_BUFFER, sizeof(g_world), g_world, GL_STATIC_DRAW);
}

static void drawPart(const float* matrix, int camera, int first, int count) {
  static const float kNone[16] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 };
  const float n = 0.1f, f = camera ? 1000 : 100, p[16] = { matrix[0], 0, 0, 0, 0, matrix[5], 0, 0, 0, 0, -(f + n) / (f - n), -1, 0, 0, -2 * f * n / (f - n), 0 };
  const float eye[16] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, matrix[12] / matrix[0], matrix[13] / matrix[5], -matrix[15], 1 };
  glUniformMatrix4fv(glGetUniformLocation(splitProgram, "u_proj"), 1, GL_FALSE, p);
  glUniformMatrix4fv(glGetUniformLocation(splitProgram, "u_view"), 1, GL_FALSE, camera ? eye : kNone);
  glUniformMatrix4fv(glGetUniformLocation(splitProgram, "u_world"), 1, GL_FALSE, camera ? kNone : eye);
  glDrawArrays(GL_TRIANGLES, first, count);
}

// Projects the world on the CPU, in parts as a console would draw them. The shader learns nothing about the camera.
static int g_frame;
static void drawProjected(float back, float turn) {
  static float out[(80 * 80 + 1) * 6][6];
  const int count = (80 * 80 + 1) * 6;
  const float s = 1.5f, c = cosf(turn), d = sinf(turn);
  for (int i = 0; i < count; ++i) {
    const float *v = g_world[i], x = v[0], y = v[1] - 1.6f, z = v[2] - back, right = c * x + d * z, ahead = -d * x + c * z, w = -ahead;
    const float p[6] = { right * s * 9 / 16, y * s, (ahead * -(100.1f / 99.9f) - 20 / 99.9f), w, v[3], v[4] };
    for (int k = 0; k < 6; ++k) out[i][k] = p[k];
  }
  glUseProgram(screenProgram);
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, worldTexture);
  glUniform1i(glGetUniformLocation(screenProgram, "picture"), 0);
  glBindBuffer(GL_ARRAY_BUFFER, 0);
  glEnableVertexAttribArray(0);
  glEnableVertexAttribArray(1);
  glVertexAttribPointer(0, 4, GL_FLOAT, GL_FALSE, 24, out[0]);
  glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 24, &out[0][4]);
  for (int at = 0; at < count; at += 80 * 6 * 4) glDrawArrays(GL_TRIANGLES, at, count - at < 80 * 6 * 4 ? count - at : 80 * 6 * 4);
}

static void draw(GLuint program, GLuint texture, GLuint buffer, int count, int stride, int size, const float* eye) {
  const float n = 0.1f, f = 100, s = 1.5f;
  // projection * translation(-eye)
  const float p[16] = { s * 9 / 16, 0, 0, 0, 0, s, 0, 0, 0, 0, -(f + n) / (f - n), -1, -eye[0] * s * 9 / 16, -eye[1] * s, eye[2] * (f + n) / (f - n) - 2 * f * n / (f - n), eye[2] };
  glUseProgram(program);
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, texture);
  glUniform1i(glGetUniformLocation(program, "picture"), 0);
  glUniform1f(glGetUniformLocation(program, "hour"), 0.25f);
  glUniformMatrix4fv(glGetUniformLocation(program, "stuff"), 1, GL_FALSE, p);
  glBindBuffer(GL_ARRAY_BUFFER, buffer);
  glEnableVertexAttribArray(0);
  glEnableVertexAttribArray(1);
  glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, stride, 0);
  glVertexAttribPointer(1, size, GL_FLOAT, GL_FALSE, stride, (void*)12);   // with 4 numbers, the last vertex ends behind the buffer
  if (program == splitProgram) {
    drawPart(p, 0, 0, count - 6);
    drawPart(p, 1, count - 6, 6);
  } else {
    glDrawArrays(GL_TRIANGLES, 0, count);
  }
}

__attribute__((visibility("default"))) void coreDraw(void) {
  static const float kOrigin[3] = { 0, 0, 0 }, kEye[3] = { 0, 1.6f, 0 };
  glEnable(GL_DEPTH_TEST);
  glClearColor(0, 0, 0, 1);
  glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
  if (getenv("LATE_SCREEN")) {
    const float t = getenv("LATE_WALK") ? g_frame++ : 0;
    drawProjected(t * -0.03f, t * 0.006f);
    glDisable(GL_DEPTH_TEST);
    return;
  }
  draw(skyProgram, skyTexture, buffers[0], kDome, 20, 4, kOrigin);
  glClear(GL_DEPTH_BUFFER_BIT);
  draw(getenv("LATE_CAMERAS") ? splitProgram : worldProgram, worldTexture, buffers[1], (80 * 80 + 1) * 6, 20, 2, kEye);
  glDisable(GL_DEPTH_TEST);
}
#else
#include <EGL/egl.h>
#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>

enum { kWidth = 640, kHeight = 360 };
static GLuint program, buffer;

static GLuint makeShader(GLenum type, const char* text) {
  const GLuint shader = glCreateShader(type);
  glShaderSource(shader, 1, &text, 0);
  glCompileShader(shader);
  return shader;
}

static void show(GLuint texture) {
  static const float quad[] = { -1, -1, 1, -1, -1, 1, 1, 1 };
  glBindFramebuffer(GL_FRAMEBUFFER, 0);
  int view[4] = { 0, 0, kWidth, kHeight };                            // LATE_VIEW="X Y WIDTH HEIGHT": where the picture goes on the screen
  if (getenv("LATE_VIEW")) sscanf(getenv("LATE_VIEW"), "%d %d %d %d", &view[0], &view[1], &view[2], &view[3]);
  glViewport(view[0], view[1], view[2], view[3]);
  glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
  glUseProgram(program);
  glBindTexture(GL_TEXTURE_2D, texture);
  glBindBuffer(GL_ARRAY_BUFFER, buffer);
  glBufferData(GL_ARRAY_BUFFER, sizeof(quad), quad, GL_STREAM_DRAW);
  glEnableVertexAttribArray(0);
  glDisableVertexAttribArray(1);
  glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, 0);
  glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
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
  program = glCreateProgram();
  glAttachShader(program, makeShader(GL_VERTEX_SHADER, "attribute vec2 corner; varying vec2 at; void main() { gl_Position = vec4(corner, 0.0, 1.0); at = corner * 0.5 + 0.5; }"));
  glAttachShader(program, makeShader(GL_FRAGMENT_SHADER, "precision mediump float; uniform sampler2D menu; varying vec2 at; void main() { gl_FragColor = texture2D(menu, at); }"));
  glBindAttribLocation(program, 0, "corner");
  glLinkProgram(program);
  glGenBuffers(1, &buffer);
  for (int i = 0; i < 20; ++i) {
    show(0);
    eglSwapBuffers(display, surface);
  }

  void* core = dlopen(argv[1], RTLD_NOW);
  if (!core) {
    fprintf(stderr, "%s\n", dlerror());
    return 1;
  }
  void (*start)(void) = (void (*)(void))dlsym(core, "coreStart");
  void (*draw)(void) = (void (*)(void))dlsym(core, "coreDraw");
  GLuint image, depth, target;
  glGenTextures(1, &image);
  glBindTexture(GL_TEXTURE_2D, image);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, kWidth, kHeight, 0, GL_RGBA, GL_UNSIGNED_BYTE, 0);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
  glGenRenderbuffers(1, &depth);
  glBindRenderbuffer(GL_RENDERBUFFER, depth);
  glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, kWidth, kHeight);
  glGenFramebuffers(1, &target);
  glBindFramebuffer(GL_FRAMEBUFFER, target);
  glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, image, 0);
  glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, depth);
  start();
  const int frames = atoi(argv[2]);
  for (int i = 0; i < frames; ++i) {
    glBindFramebuffer(GL_FRAMEBUFFER, target);
    glViewport(0, 0, kWidth, kHeight);
    draw();
    show(image);
    if (i == frames - 1) {
      static unsigned char pixels[kWidth * kHeight * 4];
      glReadPixels(0, 0, kWidth, kHeight, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
      FILE* f = fopen(argv[3], "wb");
      fprintf(f, "P6\n%d %d\n255\n", kWidth, kHeight);
      for (int y = kHeight - 1; y >= 0; --y) for (int x = 0; x < kWidth; ++x) fwrite(pixels + (y * kWidth + x) * 4, 1, 3, f);
      fclose(f);
    }
    eglSwapBuffers(display, surface);
  }
  return 0;
}
#endif
