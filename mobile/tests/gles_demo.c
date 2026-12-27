/* An ordinary OpenGL ES program that knows nothing about Remix. Run it alone, then with the preload wrapper, and compare.
 * usage: gles_demo unity|ubo|mvp|textures|psp|blocks FRAMES OUT.ppm
 *   unity  ES 3: Unity's uniform names, texture tiling, shadow pass, post-processing pass, skinned mesh, cutout, additive glow, sky, UI
 *   ubo    the same scene with the matrices in a uniform buffer written through glMapBufferRange
 *   mvp    ES 2: one uMVPMatrix, client-side arrays, triangle strips, a 16-bit texture
 *   textures  ES 3.1: seven boxes whose textures arrive in the ways that are easy to miss, such as array layers and drawing into a texture
 *   blocks  ES 2: a block world far from zero, drawn around a point that moves with the player, and objects with one matrix each
 * REMIX_DEMO_WINDOW=NAME adds a second thread with that name. It draws a small window with a context of its own in the middle of each frame,
 * like Android's RenderThread or a web view, and its object names are the same numbers as the game's.
 * REMIX_DEMO_CLOUDS=1 adds a see-through cloud layer to the unity and ubo scenes.
 * REMIX_DEMO_HAND=1 adds a box around the camera that culls both sides, as some games hide the player, and a hand with its own field of view, behind a box that the game draws first.
 * REMIX_DEMO_MIRRORED=1 stores the same scene with z the other way round, as left-handed engines do. The picture stays the same. */
#define _GNU_SOURCE
#include <EGL/egl.h>
#include <dlfcn.h>
#include <GLES3/gl32.h>
#include <math.h>
#include <pthread.h>
#include <semaphore.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static int W = 640, H = 360; /* REMIX_DEMO_SIZE=WxH */
typedef struct { float m[16]; } Mat;
static Mat identity(void) { Mat r = { { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 } }; return r; }
static Mat mul(Mat a, Mat b) { Mat r; for (int c = 0; c < 4; ++c) for (int i = 0; i < 4; ++i) { r.m[c * 4 + i] = 0; for (int k = 0; k < 4; ++k) r.m[c * 4 + i] += a.m[k * 4 + i] * b.m[c * 4 + k]; } return r; }
static Mat translate(float x, float y, float z) { Mat r = identity(); r.m[12] = x; r.m[13] = y; r.m[14] = z; return r; }
static Mat scale(float x, float y, float z) { Mat r = identity(); r.m[0] = x; r.m[5] = y; r.m[10] = z; return r; }
static Mat rotateY(float a) { Mat r = identity(); r.m[0] = r.m[10] = cosf(a); r.m[8] = sinf(a); r.m[2] = -sinf(a); return r; }
static Mat perspective(float fov, float aspect, float n, float f) { Mat r; memset(&r, 0, sizeof r); float t = 1 / tanf(fov / 2); r.m[0] = t / aspect; r.m[5] = t; r.m[10] = (f + n) / (n - f); r.m[11] = -1; r.m[14] = 2 * f * n / (n - f); return r; }
static Mat ortho(float s, float n, float f) { Mat r = identity(); r.m[0] = r.m[5] = 1 / s; r.m[10] = 2 / (n - f); r.m[14] = (f + n) / (n - f); return r; }
static Mat lookAt(const float e[3], const float c[3]) {
  float f[3] = { c[0] - e[0], c[1] - e[1], c[2] - e[2] }, l = sqrtf(f[0] * f[0] + f[1] * f[1] + f[2] * f[2]); for (int i = 0; i < 3; ++i) f[i] /= l;
  float s[3] = { -f[2], 0, f[0] }; l = sqrtf(s[0] * s[0] + s[2] * s[2]); s[0] /= l; s[2] /= l; float u[3] = { s[1] * f[2] - s[2] * f[1], s[2] * f[0] - s[0] * f[2], s[0] * f[1] - s[1] * f[0] };
  Mat r = identity(); for (int i = 0; i < 3; ++i) { r.m[i * 4] = s[i]; r.m[i * 4 + 1] = u[i]; r.m[i * 4 + 2] = -f[i]; } r.m[12] = -(s[0] * e[0] + s[1] * e[1] + s[2] * e[2]); r.m[13] = -(u[0] * e[0] + u[1] * e[1] + u[2] * e[2]); r.m[14] = f[0] * e[0] + f[1] * e[1] + f[2] * e[2]; return r;
}

static GLuint program(const char* vs, const char* fs) {
  GLuint p = glCreateProgram(); const char* src[2] = { vs, fs }; GLenum type[2] = { GL_VERTEX_SHADER, GL_FRAGMENT_SHADER };
  for (int i = 0; i < 2; ++i) { GLuint s = glCreateShader(type[i]); glShaderSource(s, 1, &src[i], NULL); glCompileShader(s); GLint ok; glGetShaderiv(s, GL_COMPILE_STATUS, &ok); if (!ok) { char log[1024]; glGetShaderInfoLog(s, sizeof log, NULL, log); printf("shader: %s\n", log); exit(1); } glAttachShader(p, s); }
  glLinkProgram(p); GLint ok; glGetProgramiv(p, GL_LINK_STATUS, &ok); if (!ok) { printf("link failed\n"); exit(1); } return p;
}
typedef struct { float p[3], n[3], t[2]; } V;
static int cubeMesh(V* v, unsigned short* idx) {
  static const float f[6][3] = { { 1, 0, 0 }, { -1, 0, 0 }, { 0, 1, 0 }, { 0, -1, 0 }, { 0, 0, 1 }, { 0, 0, -1 } }; int n = 0;
  for (int i = 0; i < 6; ++i) { const float* a = f[i]; float u[3] = { a[1], a[2], a[0] }, w[3] = { a[1] * u[2] - a[2] * u[1], a[2] * u[0] - a[0] * u[2], a[0] * u[1] - a[1] * u[0] };
    for (int k = 0; k < 4; ++k) { float s = (k == 1 || k == 2) ? 1 : -1, t = k >= 2 ? 1 : -1; for (int c = 0; c < 3; ++c) { v[i * 4 + k].p[c] = (a[c] + u[c] * s + w[c] * t) * .5f; v[i * 4 + k].n[c] = a[c]; } v[i * 4 + k].t[0] = s * .5f + .5f; v[i * 4 + k].t[1] = t * .5f + .5f; }
    int q[6] = { 0, 1, 2, 0, 2, 3 }; for (int k = 0; k < 6; ++k) idx[n++] = (unsigned short)(i * 4 + q[k]); }
  return n;
}
static GLuint texture(int size, int kind) {
  unsigned char* p = malloc((size_t)(size * size * 4));
  for (int y = 0; y < size; ++y) for (int x = 0; x < size; ++x) { unsigned char* c = p + (y * size + x) * 4; int k = (x * 8 / size + y * 8 / size) & 1; float r = hypotf(x - size / 2.f + .5f, y - size / 2.f + .5f) / (size / 2.f);
    if (kind == 0) { c[0] = k ? 210 : 120; c[1] = k ? 205 : 118; c[2] = k ? 195 : 112; c[3] = 255; }                      /* tiles */
    if (kind == 1) { int e = x % 32 < 2 || y % 16 < 2 || ((y / 16) & 1 && (x + 16) % 32 < 2); c[0] = e ? 180 : 170; c[1] = e ? 170 : 70; c[2] = e ? 160 : 45; c[3] = 255; } /* bricks */
    if (kind == 2) { int bar = x % 16 < 5 || y % 16 < 5; c[0] = 60; c[1] = 140; c[2] = 60; c[3] = bar ? 255 : 0; }         /* fence */
    if (kind == 3) { float g = r < 1 ? 1 - r : 0; c[0] = (unsigned char)(255 * g); c[1] = (unsigned char)(160 * g); c[2] = (unsigned char)(50 * g); c[3] = 255; } /* glow */
    if (kind == 5) { float a = sinf(x * .35f) * sinf(y * .3f + x * .1f); c[0] = c[1] = c[2] = 255; c[3] = (unsigned char)(a > 0 ? 230 * a : 0); } /* clouds */
    if (kind == 4) { c[0] = (unsigned char)(90 + y * 90 / size); c[1] = (unsigned char)(130 + y * 70 / size); c[2] = 225; c[3] = 255; } } /* sky */
  GLuint t; glGenTextures(1, &t); glBindTexture(GL_TEXTURE_2D, t); glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, size, size, 0, GL_RGBA, GL_UNSIGNED_BYTE, p); glGenerateMipmap(GL_TEXTURE_2D); free(p); return t;
}
static void save(const char* path) {
  unsigned char* px = malloc((size_t)(W * H * 4)); glReadPixels(0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, px); FILE* f = fopen(path, "wb"); fprintf(f, "P6 %d %d 255\n", W, H);
  for (int y = H - 1; y >= 0; --y) for (int x = 0; x < W; ++x) fwrite(px + (y * W + x) * 4, 1, 3, f); fclose(f); free(px);
}
/* The second window. It exits with an error if anything but its own drawing shows up in it. */
static struct { EGLDisplay d; EGLConfig cfg; sem_t go, done; int on, stop, bad; pthread_t thread; } win;
static void* windowThread(void* unused) {
  (void)unused; EGLint pa[] = { EGL_WIDTH, 132, EGL_HEIGHT, 216, EGL_NONE }, xa[] = { EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE }; eglBindAPI(EGL_OPENGL_ES_API);
  EGLSurface s = eglCreatePbufferSurface(win.d, win.cfg, pa); EGLContext c = eglCreateContext(win.d, win.cfg, EGL_NO_CONTEXT, xa); if (!eglMakeCurrent(win.d, s, s, c)) win.bad = 1;
  GLuint p[3]; for (int i = 0; i < 3; ++i) p[i] = program("attribute vec2 position; uniform mat4 view; void main() { gl_Position = view * vec4(position, 0.0, 1.0); }", "precision mediump float; void main() { gl_FragColor = vec4(0.2, 0.4, 0.6, 1.0); }");
  GLuint names[40]; unsigned char junk[4096]; for (int i = 0; i < 4096; ++i) junk[i] = (unsigned char)(i * 73);
  for (;;) {
    sem_wait(&win.go); if (win.stop) break;
    glGenBuffers(40, names); for (int i = 0; i < 40; ++i) { glBindBuffer(GL_ARRAY_BUFFER, names[i]); glBufferData(GL_ARRAY_BUFFER, 4096, junk, GL_STREAM_DRAW); } glDeleteBuffers(40, names);
    glGenTextures(20, names); for (int i = 0; i < 20; ++i) { glBindTexture(GL_TEXTURE_2D, names[i]); glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 16, 16, 0, GL_RGBA, GL_UNSIGNED_BYTE, junk); } glDeleteTextures(20, names);
    glBindBuffer(GL_ARRAY_BUFFER, 0); glViewport(0, 0, 132, 216); glDisable(GL_DEPTH_TEST); static const float q[] = { -1, -1, 1, -1, -1, 1, 1, 1 }; Mat view = perspective(1, 1, 1, 9); view.m[0] = view.m[5] = 9; view.m[14] = 0; view.m[15] = 1;
    glUseProgram(p[0]); GLint at = glGetAttribLocation(p[0], "position"); glEnableVertexAttribArray((GLuint)at); glVertexAttribPointer((GLuint)at, 2, GL_FLOAT, GL_FALSE, 0, q); glUniformMatrix4fv(glGetUniformLocation(p[0], "view"), 1, GL_FALSE, view.m); glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    eglSwapBuffers(win.d, s);
    static unsigned char px[132 * 216 * 4]; glReadPixels(0, 0, 132, 216, GL_RGBA, GL_UNSIGNED_BYTE, px); int other = 0; for (int i = 0; i < 132 * 216; ++i) other += abs(px[i * 4] - 51) + abs(px[i * 4 + 1] - 102) + abs(px[i * 4 + 2] - 153) > 6; if (other > win.bad) win.bad = other;
    sem_post(&win.done);
  }
  eglMakeCurrent(win.d, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT); eglDestroyContext(win.d, c); eglDestroySurface(win.d, s); return NULL;
}
static void otherWindow(void) { if (win.on) { sem_post(&win.go); sem_wait(&win.done); } }
static GLenum firstError(void) { GLenum e = glGetError(); while (e && glGetError()) {} return e; }

static const char* kUiVs = "attribute vec2 a; uniform vec4 rect; void main() { gl_Position = vec4(rect.xy + a * rect.zw, 0.0, 1.0); }";
static const char* kUiFs = "precision mediump float; uniform vec4 fill; void main() { gl_FragColor = fill; }";
static GLuint uiProgram; static GLint uiRect, uiFill;
static void ui(void) {
  static const float q[] = { 0, 0, 1, 0, 0, 1, 1, 1 }; if (!uiProgram) { uiProgram = program(kUiVs, kUiFs); uiRect = glGetUniformLocation(uiProgram, "rect"); uiFill = glGetUniformLocation(uiProgram, "fill"); }
  glUseProgram(uiProgram); GLint at = glGetAttribLocation(uiProgram, "a"); glBindBuffer(GL_ARRAY_BUFFER, 0); glDisable(GL_DEPTH_TEST); glDisable(GL_CULL_FACE); glEnable(GL_BLEND); glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
  glEnableVertexAttribArray((GLuint)at); glVertexAttribPointer((GLuint)at, 2, GL_FLOAT, GL_FALSE, 0, q);
  glUniform4f(uiRect, -.95f, .82f, .6f, .1f); glUniform4f(uiFill, 0, 0, 0, .6f); glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
  glUniform4f(uiRect, -.94f, .835f, .4f, .07f); glUniform4f(uiFill, .9f, .1f, .1f, 1); glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
  glDisable(GL_BLEND); glEnable(GL_DEPTH_TEST);
}

#define VS_HEAD "#version 300 es\n"
static const char* kLitVs = VS_HEAD "in highp vec3 in_POSITION0; in mediump vec3 in_NORMAL0; in highp vec2 in_TEXCOORD0; uniform vec4 hlslcc_mtx4x4unity_ObjectToWorld[4]; uniform vec4 hlslcc_mtx4x4unity_MatrixVP[4]; uniform vec4 _MainTex_ST; out vec2 uv; out vec3 n;\n"
  "void main() { vec4 w = hlslcc_mtx4x4unity_ObjectToWorld[0] * in_POSITION0.x + hlslcc_mtx4x4unity_ObjectToWorld[1] * in_POSITION0.y + hlslcc_mtx4x4unity_ObjectToWorld[2] * in_POSITION0.z + hlslcc_mtx4x4unity_ObjectToWorld[3];\n"
  "gl_Position = hlslcc_mtx4x4unity_MatrixVP[0] * w.x + hlslcc_mtx4x4unity_MatrixVP[1] * w.y + hlslcc_mtx4x4unity_MatrixVP[2] * w.z + hlslcc_mtx4x4unity_MatrixVP[3] * w.w; uv = in_TEXCOORD0 * _MainTex_ST.xy + _MainTex_ST.zw;\n"
  "n = mat3(hlslcc_mtx4x4unity_ObjectToWorld[0].xyz, hlslcc_mtx4x4unity_ObjectToWorld[1].xyz, hlslcc_mtx4x4unity_ObjectToWorld[2].xyz) * in_NORMAL0; }";
static const char* kUboVs = VS_HEAD "in highp vec3 in_POSITION0; in mediump vec3 in_NORMAL0; in highp vec2 in_TEXCOORD0; layout(std140) uniform UnityPerDraw { vec4 pad; mat4 unity_ObjectToWorld; mat4 unity_MatrixVP; }; uniform vec4 _MainTex_ST; out vec2 uv; out vec3 n;\n"
  "void main() { gl_Position = unity_MatrixVP * (unity_ObjectToWorld * vec4(in_POSITION0, 1.0)) + pad * 0.0; uv = in_TEXCOORD0 * _MainTex_ST.xy + _MainTex_ST.zw; n = mat3(unity_ObjectToWorld) * in_NORMAL0; }";
static const char* kLitFs = VS_HEAD "precision mediump float; in vec2 uv; in vec3 n; uniform sampler2D _MainTex; uniform vec4 _Color; out vec4 o; void main() { vec4 c = texture(_MainTex, uv) * _Color; o = vec4(c.rgb * (0.35 + 0.65 * max(dot(normalize(n), normalize(vec3(0.3, 0.9, 0.4))), 0.0)), c.a); }";
static const char* kCutFs = VS_HEAD "precision mediump float; in vec2 uv; in vec3 n; uniform sampler2D _MainTex; uniform vec4 _Color; out vec4 o; void main() { vec4 c = texture(_MainTex, uv) * _Color; if (c.a < 0.5) discard; o = vec4(c.rgb * (0.7 + 0.0 * n.x), 1.0); }";
static const char* kUnlitFs = VS_HEAD "precision mediump float; in vec2 uv; in vec3 n; uniform sampler2D _MainTex; uniform vec4 _Color; out vec4 o; void main() { o = texture(_MainTex, uv) * _Color + vec4(n * 0.0, 0.0); }";
static const char* kSkinVs = VS_HEAD "in highp vec3 in_POSITION0; in mediump vec3 in_NORMAL0; in highp vec2 in_TEXCOORD0; in float in_BLENDWEIGHT0; uniform mat4 bones[2]; uniform mat4 unity_ObjectToWorld; uniform mat4 unity_MatrixVP; out vec2 uv; out vec3 n;\n"
  "void main() { vec4 p = vec4(in_POSITION0, 1.0); p = mix(bones[0] * p, bones[1] * p, in_BLENDWEIGHT0); gl_Position = unity_MatrixVP * (unity_ObjectToWorld * p); uv = in_TEXCOORD0; n = in_NORMAL0; }";
static const char* kPostVs = VS_HEAD "out vec2 uv; void main() { vec2 p = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2)); uv = p; gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0); }";
static const char* kPostFs = VS_HEAD "precision mediump float; in vec2 uv; uniform sampler2D _Scene; out vec4 o; void main() { o = vec4(texture(_Scene, uv).rgb * (1.0 - 0.3 * dot(uv - 0.5, uv - 0.5)), 1.0); }";

typedef struct { GLuint id; GLint world, vp, st, color; } Shader;
static int useUbo; static GLuint ubo;
static Shader shader(const char* vs, const char* fs) { Shader s; s.id = program(vs, fs); s.world = glGetUniformLocation(s.id, "hlslcc_mtx4x4unity_ObjectToWorld"); s.vp = glGetUniformLocation(s.id, "hlslcc_mtx4x4unity_MatrixVP"); s.st = glGetUniformLocation(s.id, "_MainTex_ST"); s.color = glGetUniformLocation(s.id, "_Color"); if (useUbo) glUniformBlockBinding(s.id, glGetUniformBlockIndex(s.id, "UnityPerDraw"), 3); return s; }
static void set(const Shader* s, Mat world, Mat vp, float tile, float r, float g, float b, float a) {
  glUseProgram(s->id); glUniform4f(s->st, tile, tile, 0, 0); glUniform4f(s->color, r, g, b, a);
  if (useUbo) { glBindBuffer(GL_UNIFORM_BUFFER, ubo); char* p = glMapBufferRange(GL_UNIFORM_BUFFER, 0, 144, GL_MAP_WRITE_BIT | GL_MAP_INVALIDATE_BUFFER_BIT); memset(p, 0, 16); memcpy(p + 16, world.m, 64); memcpy(p + 80, vp.m, 64); glUnmapBuffer(GL_UNIFORM_BUFFER); glBindBufferBase(GL_UNIFORM_BUFFER, 3, ubo); }
  else { glUniform4fv(s->world, 4, world.m); glUniform4fv(s->vp, 4, vp.m); }
}

// REMIX_DEMO_PACE=ms draws at that pace, and tells the longest time that the game was kept from drawing.
static double g_longest;
static void tellLongest(void) { printf("longest frame: %.0f ms\n", g_longest); }
static void pace(void) {
  static double last; struct timespec t; const char* ms = getenv("REMIX_DEMO_PACE"); if (!ms) return;
  clock_gettime(CLOCK_MONOTONIC, &t); double now = t.tv_sec * 1e3 + t.tv_nsec / 1e6;
  if (!last) atexit(tellLongest); else if (now - last > g_longest) g_longest = now - last;
  usleep((useconds_t)(atoi(ms) * 1000)); clock_gettime(CLOCK_MONOTONIC, &t); last = t.tv_sec * 1e3 + t.tv_nsec / 1e6;
}

/* REMIX_DEMO_TOUCH="FRAME down|up|move|tap X Y; FRAME save FILE.ppm; ..." touches the wrapper's menu, and saves the picture with the menu on it. */
static void swap(EGLDisplay d, EGLSurface surf, int frame) {
  typedef int (*Touch)(unsigned, float, float); static Touch touch; if (!touch) touch = (Touch)dlsym(RTLD_DEFAULT, "remixapi_mobile_MenuTouch");
  const char* script = getenv("REMIX_DEMO_TOUCH"); char pic[256] = "";
  for (const char* c = script; c && *c; c = strchr(c, ';') ? strchr(c, ';') + 1 : "") {
    int at; char what[8], file[256]; float x, y; if (sscanf(c, "%d %7s", &at, what) != 2) continue;
    if (!strcmp(what, "save")) { if (at == frame && sscanf(c, "%*d %*s %255[^;]", file) == 1) strcpy(pic, file); continue; }
    if (!touch || sscanf(c, "%*d %*s %f %f", &x, &y) != 2) continue;
    if (!strcmp(what, "tap")) { if (at == frame) touch(0, x, y); if (at + 1 == frame) touch(1, x, y); }
    else if (at == frame) touch(!strcmp(what, "down") ? 0u : !strcmp(what, "up") ? 1u : 2u, x, y);
  }
  eglSwapBuffers(d, surf); if (pic[0]) save(pic);
  pace();
}
static int unityScene(int frames, const char* out, EGLDisplay d, EGLSurface surf) {
  V v[24]; unsigned short idx[36]; int count = cubeMesh(v, idx);
  GLuint vao, vb, ib; glGenVertexArrays(1, &vao); glBindVertexArray(vao); glGenBuffers(1, &vb); glBindBuffer(GL_ARRAY_BUFFER, vb); glBufferData(GL_ARRAY_BUFFER, sizeof v, v, GL_STATIC_DRAW); glGenBuffers(1, &ib); glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, ib); glBufferData(GL_ELEMENT_ARRAY_BUFFER, sizeof idx, idx, GL_STATIC_DRAW);
  glGenBuffers(1, &ubo); glBindBuffer(GL_UNIFORM_BUFFER, ubo); glBufferData(GL_UNIFORM_BUFFER, 144, NULL, GL_DYNAMIC_DRAW);
  const char* vs = useUbo ? kUboVs : kLitVs; Shader lit = shader(vs, kLitFs), cut = shader(vs, kCutFs), unlit = shader(vs, kUnlitFs);
  GLuint progs[3] = { lit.id, cut.id, unlit.id }; for (int i = 0; i < 3; ++i) { static const char* names[3] = { "in_POSITION0", "in_NORMAL0", "in_TEXCOORD0" }; for (int k = 0; k < 3; ++k) { GLint l = glGetAttribLocation(progs[i], names[k]); if (l != k) { glBindAttribLocation(progs[i], (GLuint)k, names[k]); } } glLinkProgram(progs[i]); if (useUbo) glUniformBlockBinding(progs[i], glGetUniformBlockIndex(progs[i], "UnityPerDraw"), 3); }
  Shader* all[3] = { &lit, &cut, &unlit }; for (int i = 0; i < 3; ++i) { all[i]->world = glGetUniformLocation(all[i]->id, "hlslcc_mtx4x4unity_ObjectToWorld"); all[i]->vp = glGetUniformLocation(all[i]->id, "hlslcc_mtx4x4unity_MatrixVP"); all[i]->st = glGetUniformLocation(all[i]->id, "_MainTex_ST"); all[i]->color = glGetUniformLocation(all[i]->id, "_Color"); }
  glEnableVertexAttribArray(0); glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(V), (void*)0); glEnableVertexAttribArray(1); glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, sizeof(V), (void*)12); glEnableVertexAttribArray(2); glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, sizeof(V), (void*)24);

  /* a tube with two bones */
  enum { RINGS = 17, SIDES = 16 }; static float tube[RINGS * (SIDES + 1)][9]; static unsigned short tubeIdx[(RINGS - 1) * SIDES * 6]; int tn = 0;
  for (int r = 0; r < RINGS; ++r) for (int s = 0; s <= SIDES; ++s) { float a = s * 6.2831853f / SIDES, h = r / (float)(RINGS - 1); float* t = tube[r * (SIDES + 1) + s]; t[0] = cosf(a) * .22f; t[1] = h * 2; t[2] = sinf(a) * .22f; t[3] = cosf(a); t[4] = 0; t[5] = sinf(a); t[6] = s / (float)SIDES * 2; t[7] = h * 4; t[8] = h * h; }
  for (int r = 0; r + 1 < RINGS; ++r) for (int s = 0; s < SIDES; ++s) { unsigned short a = (unsigned short)(r * (SIDES + 1) + s), b = (unsigned short)(a + SIDES + 1); unsigned short q[6] = { a, b, (unsigned short)(a + 1), (unsigned short)(a + 1), b, (unsigned short)(b + 1) }; memcpy(tubeIdx + tn, q, sizeof q); tn += 6; }
  GLuint skin = program(kSkinVs, kLitFs), svao, sb[2]; glGenVertexArrays(1, &svao); glBindVertexArray(svao); glGenBuffers(2, sb); glBindBuffer(GL_ARRAY_BUFFER, sb[0]); glBufferData(GL_ARRAY_BUFFER, sizeof tube, tube, GL_STATIC_DRAW); glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, sb[1]); glBufferData(GL_ELEMENT_ARRAY_BUFFER, tn * 2, tubeIdx, GL_STATIC_DRAW);
  { static const char* names[4] = { "in_POSITION0", "in_NORMAL0", "in_TEXCOORD0", "in_BLENDWEIGHT0" }; static const int at[4] = { 0, 12, 24, 32 }, size[4] = { 3, 3, 2, 1 }; for (int k = 0; k < 4; ++k) { GLint l = glGetAttribLocation(skin, names[k]); if (l >= 0) { glEnableVertexAttribArray((GLuint)l); glVertexAttribPointer((GLuint)l, size[k], GL_FLOAT, GL_FALSE, 36, (void*)(size_t)at[k]); } } }

  GLuint tiles = texture(128, 0), bricks = texture(128, 1), fence = texture(128, 2), glow = texture(64, 3), sky = texture(64, 4), clouds = texture(128, 5);
  GLuint scene, color, depth, shadow, shadowTex; glGenFramebuffers(1, &scene); glBindFramebuffer(GL_FRAMEBUFFER, scene); glGenTextures(1, &color); glBindTexture(GL_TEXTURE_2D, color); glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, W, H); glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, color, 0);
  glGenRenderbuffers(1, &depth); glBindRenderbuffer(GL_RENDERBUFFER, depth); glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH24_STENCIL8, W, H); glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, depth);
  glGenFramebuffers(1, &shadow); glBindFramebuffer(GL_FRAMEBUFFER, shadow); glGenTextures(1, &shadowTex); glBindTexture(GL_TEXTURE_2D, shadowTex); glTexStorage2D(GL_TEXTURE_2D, 1, GL_DEPTH_COMPONENT24, 256, 256); glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, shadowTex, 0);
  GLuint post = program(kPostVs, kPostFs), emptyVao; glGenVertexArrays(1, &emptyVao);
  glEnable(GL_DEPTH_TEST); glEnable(GL_CULL_FACE); GLenum err = 0;
  for (int f = 0; f < frames; ++f) {
    float t = f < frames / 2 ? f / (float)(frames / 2) : 1, a = -.9f + t * .5f, eye[3] = { sinf(a) * 7, 2.6f, cosf(a) * 7 }, at[3] = { 0, .8f, 0 };
    Mat vp = mul(perspective(.9f, W / (float)H, .1f, 200), lookAt(eye, at)); float leye[3] = { 4, 10, 5 }; Mat lvp = mul(ortho(8, 1, 30), lookAt(leye, at));
    Mat cubes[3] = { mul(translate(-1.6f, .75f, 0), mul(rotateY(.5f), scale(1.5f, 1.5f, 1.5f))), mul(translate(.7f, .5f, 1.4f), rotateY(t * 2)), mul(translate(.4f, 1, -2.2f), scale(5, 2, .3f)) };
    glBindVertexArray(vao); glActiveTexture(GL_TEXTURE0);
    glBindFramebuffer(GL_FRAMEBUFFER, shadow); glViewport(0, 0, 256, 256); glClear(GL_DEPTH_BUFFER_BIT); glBindTexture(GL_TEXTURE_2D, bricks);
    for (int i = 0; i < 3; ++i) { set(&lit, cubes[i], lvp, 1, 1, 1, 1, 1); glDrawElements(GL_TRIANGLES, count, GL_UNSIGNED_SHORT, 0); }
    glBindFramebuffer(GL_FRAMEBUFFER, scene); glViewport(0, 0, W, H); glClearColor(0, 0, 0, 1); glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    glDisable(GL_CULL_FACE); glDepthMask(GL_FALSE); glBindTexture(GL_TEXTURE_2D, sky); set(&unlit, mul(translate(eye[0], eye[1], eye[2]), scale(100, 100, 100)), vp, 1, 1, 1, 1, 1); glDrawElements(GL_TRIANGLES, count, GL_UNSIGNED_SHORT, 0); glDepthMask(GL_TRUE); glEnable(GL_CULL_FACE);
    glBindTexture(GL_TEXTURE_2D, tiles); set(&lit, mul(translate(0, -.1f, 0), scale(14, .2f, 14)), vp, 3, 1, 1, 1, 1); glDrawElements(GL_TRIANGLES, count, GL_UNSIGNED_SHORT, 0);
    otherWindow();
    glBindTexture(GL_TEXTURE_2D, bricks); for (int i = 0; i < 3; ++i) { set(&lit, cubes[i], vp, i == 2 ? 2 : 1, i == 1 ? .4f : 1, i == 1 ? .7f : 1, 1, 1); glDrawElements(GL_TRIANGLES, count, GL_UNSIGNED_SHORT, 0); }
    glDisable(GL_CULL_FACE); glBindTexture(GL_TEXTURE_2D, fence); set(&cut, mul(translate(2.9f, .7f, .6f), mul(rotateY(1.0f), scale(2.4f, 1.4f, .02f))), vp, 1, 1, 1, 1, 1); glDrawElements(GL_TRIANGLES, count, GL_UNSIGNED_SHORT, 0);
    glBindVertexArray(svao); glBindTexture(GL_TEXTURE_2D, tiles); glUseProgram(skin); Mat bones[2] = { identity(), identity() }; float bend = .9f; bones[1].m[0] = cosf(bend); bones[1].m[1] = sinf(bend); bones[1].m[4] = -sinf(bend); bones[1].m[5] = cosf(bend); Mat sw = translate(-.2f, 0, 2.6f);
    glUniformMatrix4fv(glGetUniformLocation(skin, "bones"), 2, GL_FALSE, bones[0].m); glUniformMatrix4fv(glGetUniformLocation(skin, "unity_ObjectToWorld"), 1, GL_FALSE, sw.m); glUniformMatrix4fv(glGetUniformLocation(skin, "unity_MatrixVP"), 1, GL_FALSE, vp.m); glUniform4f(glGetUniformLocation(skin, "_Color"), 1, .55f, .25f, 1); glDrawElements(GL_TRIANGLES, tn, GL_UNSIGNED_SHORT, 0);
    if (getenv("REMIX_DEMO_CLOUDS")) { glBindVertexArray(vao); glDisable(GL_CULL_FACE); glEnable(GL_BLEND); glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA); glBindTexture(GL_TEXTURE_2D, clouds);
      set(&unlit, mul(translate(0, 12, 0), scale(160, .01f, 160)), vp, 4, 1, 1, 1, .9f); glDrawElements(GL_TRIANGLES, 6, GL_UNSIGNED_SHORT, (void*)(size_t)24); glDisable(GL_BLEND); glEnable(GL_CULL_FACE); }
    glBindVertexArray(vao); glEnable(GL_BLEND); glBlendFunc(GL_ONE, GL_ONE); glDepthMask(GL_FALSE); glBindTexture(GL_TEXTURE_2D, glow); set(&unlit, mul(translate(-1.6f, 2.2f, 0), mul(rotateY(a), scale(1.4f, 1.4f, .01f))), vp, 1, 1, 1, 1, 1); glDrawElements(GL_TRIANGLES, count, GL_UNSIGNED_SHORT, 0); glDepthMask(GL_TRUE); glDisable(GL_BLEND); glEnable(GL_CULL_FACE);
    glBindFramebuffer(GL_FRAMEBUFFER, 0); glDisable(GL_DEPTH_TEST); glDisable(GL_CULL_FACE); glUseProgram(post); glBindTexture(GL_TEXTURE_2D, color); glBindVertexArray(emptyVao); glDrawArrays(GL_TRIANGLES, 0, 3); glEnable(GL_DEPTH_TEST);
    glBindVertexArray(0); ui(); glEnable(GL_CULL_FACE); GLenum e = firstError(); if (e && !err) { err = e; printf("GL error 0x%X in frame %d\n", e, f); }
    if (f == frames - 1) save(out);
    swap(d, surf, f);
  }
  return err != 0;
}

/* Every corner of a texture has its own brightness, so a picture that is flipped or turned is not the same any more. */
static int corner(int i) { static const int shade[4] = { 255, 170, 110, 60 }; return shade[(i % 16 >= 8) + 2 * (i / 16 >= 8)]; }
static void clearCorners(float r, float g, float b) {
  glEnable(GL_SCISSOR_TEST);
  for (int i = 0; i < 4; ++i) { float k = corner((i & 1) * 8 + (i >> 1) * 128) / 255.f; glScissor((i & 1) * 8, (i >> 1) * 8, 8, 8); glClearColor(r * k, g * k, b * k, 1); glClear(GL_COLOR_BUFFER_BIT); }
  glDisable(GL_SCISSOR_TEST);
}
/* Seven boxes, each with a texture that arrives in another way. The traced picture has to show the same colors. */
static unsigned char g_alpha = 255;
static GLuint colorTexture(unsigned r, unsigned g, unsigned b, int storage) {
  unsigned char px[16 * 16 * 4]; for (int i = 0; i < 256; ++i) { int k = corner(i); px[i * 4] = (unsigned char)(r * k / 255); px[i * 4 + 1] = (unsigned char)(g * k / 255); px[i * 4 + 2] = (unsigned char)(b * k / 255); px[i * 4 + 3] = g_alpha; }
  GLuint t; glGenTextures(1, &t); glBindTexture(GL_TEXTURE_2D, t);
  if (storage) { glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, 16, 16); glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 16, 16, GL_RGBA, GL_UNSIGNED_BYTE, px); } else glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 16, 16, 0, GL_RGBA, GL_UNSIGNED_BYTE, px);
  return t;
}
static int texturesScene(int frames, const char* out, EGLDisplay d, EGLSurface surf) {
#define TEX_FS "precision highp float; precision highp int; uniform highp sampler2D texture1; out vec4 o; "
  static const char *vs[4] = { VS_HEAD "in vec3 inVertexPosition; in vec2 inTexCoord0; in uint inVertexAux; uniform mat4 mWorldViewProj; out vec2 uv; flat out uint layer; void main() { gl_Position = mWorldViewProj * vec4(inVertexPosition, 1.0); uv = inTexCoord0; layer = inVertexAux; }",
    VS_HEAD "in vec3 aPosition; in vec3 aTexCoord; uniform mat4 mWorldViewProj; out vec3 uv; void main() { gl_Position = mWorldViewProj * vec4(aPosition, 1.0); uv = aTexCoord; }",
    "#version 310 es\nin vec3 a_vert; in vec2 a_st; uniform mat4 mWorldViewProj; out vec2 uv; void main() { gl_Position = mWorldViewProj * vec4(a_vert, 1.0); uv = mat2(0.0, 1.0, -1.0, 0.0) * a_st + vec2(1.0, 0.0); }", /* turned */
    VS_HEAD "in vec3 vPosition; in vec2 aTex; uniform mat4 mWorldViewProj; out vec2 uv; void main() { gl_Position = mWorldViewProj * vec4(vPosition, 1.0); uv = vec2(aTex.x, 1.0 - aTex.y); }" }; /* upside down */
  static const char *fs[4] = { VS_HEAD TEX_FS "in vec2 uv; flat in uint layer; uniform highp sampler2DArray texture0; void main() { o = texture(texture0, vec3(uv, float(layer))) * (0.99 + 0.01 * texture(texture1, uv)); }",
    VS_HEAD TEX_FS "in vec3 uv; uniform highp sampler2DArray tiles; void main() { o = texture(tiles, uv) * (0.99 + 0.01 * texture(texture1, uv.xy)); }",
    "#version 310 es\n" TEX_FS "in vec2 uv; uniform sampler2D s_diffuse; void main() { o = texture(s_diffuse, uv) * (0.99 + 0.01 * texture(texture1, uv)); }",
    VS_HEAD TEX_FS "in vec2 uv; void main() { o = texture(texture1, uv);\n#ifdef CUTOUT\nif (o.a < 0.5) discard;\n#endif\n o.a = 1.0; }" }; /* only looks like a cutout */
  static const char* names[4][3] = { { "inVertexPosition", "inTexCoord0", "inVertexAux" }, { "aPosition", "aTexCoord", "-" }, { "a_vert", "a_st", "-" }, { "vPosition", "aTex", "-" } };
  V v[24]; unsigned short idx[36]; int count = cubeMesh(v, idx); struct { float p[3], uvw[3]; unsigned layer; } full[24]; for (int i = 0; i < 24; ++i) { memcpy(full[i].p, v[i].p, 12); full[i].uvw[0] = v[i].t[0]; full[i].uvw[1] = v[i].t[1]; full[i].uvw[2] = 3; full[i].layer = i / 4 == 2 ? 1 : 2; }
  GLuint vb, ib, prog[4], vao[4]; glGenBuffers(1, &vb); glGenBuffers(1, &ib); glGenVertexArrays(4, vao); glBindBuffer(GL_ARRAY_BUFFER, vb); glBufferData(GL_ARRAY_BUFFER, sizeof full, full, GL_STATIC_DRAW);
  for (int k = 0; k < 4; ++k) {
    prog[k] = program(vs[k], fs[k]); glUseProgram(prog[k]); glUniform1i(glGetUniformLocation(prog[k], "texture1"), 0); glUniform1i(glGetUniformLocation(prog[k], "texture0"), 1); glUniform1i(glGetUniformLocation(prog[k], "tiles"), 1); glUniform1i(glGetUniformLocation(prog[k], "s_diffuse"), 1);
    GLuint pos = (GLuint)glGetAttribLocation(prog[k], names[k][0]), uv = (GLuint)glGetAttribLocation(prog[k], names[k][1]); GLint layer = glGetAttribLocation(prog[k], names[k][2]);
    glBindVertexArray(vao[k]); glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, ib); if (!k) glBufferData(GL_ELEMENT_ARRAY_BUFFER, sizeof idx, idx, GL_STATIC_DRAW); glEnableVertexAttribArray(pos); glEnableVertexAttribArray(uv);
    if (k == 2) { glBindVertexBuffer(3, vb, 0, sizeof full[0]); glVertexAttribFormat(pos, 3, GL_FLOAT, GL_FALSE, 0); glVertexAttribFormat(uv, 2, GL_FLOAT, GL_FALSE, 12); glVertexAttribBinding(pos, 3); glVertexAttribBinding(uv, 3); }
    else { glBindBuffer(GL_ARRAY_BUFFER, vb); glVertexAttribPointer(pos, 3, GL_FLOAT, GL_FALSE, sizeof full[0], (void*)0); glVertexAttribPointer(uv, k == 1 ? 3 : 2, GL_FLOAT, GL_FALSE, sizeof full[0], (void*)12); if (layer >= 0) { glEnableVertexAttribArray((GLuint)layer); glVertexAttribIPointer((GLuint)layer, 1, GL_UNSIGNED_INT, sizeof full[0], (void*)24); } }
  }
  static const unsigned char layers[4][3] = { { 255, 255, 255 }, { 230, 40, 40 }, { 40, 200, 60 }, { 50, 80, 235 } }; GLuint array; glGenTextures(1, &array); glActiveTexture(GL_TEXTURE1); glBindTexture(GL_TEXTURE_2D_ARRAY, array); glTexStorage3D(GL_TEXTURE_2D_ARRAY, 1, GL_RGBA8, 16, 16, 4);
  for (int l = 0; l < 4; ++l) { unsigned char px[1024]; for (int i = 0; i < 256; ++i) { for (int c = 0; c < 3; ++c) px[i * 4 + c] = (unsigned char)(layers[l][c] * corner(i) / 255); px[i * 4 + 3] = 255; } glTexSubImage3D(GL_TEXTURE_2D_ARRAY, 0, 0, 0, l, 16, 16, 1, GL_RGBA, GL_UNSIGNED_BYTE, px); }
  glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MIN_FILTER, GL_NEAREST); glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MAG_FILTER, GL_NEAREST); glActiveTexture(GL_TEXTURE0);
  GLuint white = colorTexture(255, 255, 255, 0); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
  GLuint yellow = colorTexture(240, 220, 40, 0); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
  GLuint moving = colorTexture(220, 50, 220, 0); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
  GLuint drawn = colorTexture(255, 255, 255, 1), fbo; glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST); glGenFramebuffers(1, &fbo); glBindFramebuffer(GL_FRAMEBUFFER, fbo); glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, drawn, 0); glBindFramebuffer(GL_FRAMEBUFFER, 0);
  g_alpha = 0; GLuint orange = colorTexture(240, 130, 20, 0), sampler; g_alpha = 255; /* nothing to cut, although its alpha says so */ glGenSamplers(1, &sampler); glSamplerParameteri(sampler, GL_TEXTURE_MIN_FILTER, GL_LINEAR); /* the texture itself asks for mips that it does not have */
  GLuint copied; glGenTextures(1, &copied); glBindTexture(GL_TEXTURE_2D, copied); glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 16, 16, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
  static const float eye[3] = { 0, 3.2f, 6.5f }, at[3] = { 0, .6f, 0 }; GLenum err = 0;
  for (int f = 0; f < frames; ++f) {
    unsigned char dot[4] = { 220, 50, (unsigned char)(150 + f % 100), 255 }; glActiveTexture(GL_TEXTURE0); glBindTexture(GL_TEXTURE_2D, moving); glTexSubImage2D(GL_TEXTURE_2D, 0, 3, 3, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, dot);
    glBindFramebuffer(GL_FRAMEBUFFER, fbo); glViewport(0, 0, 16, 16); clearCorners(.1f, .8f, .85f); if (!f) { glBindTexture(GL_TEXTURE_2D, copied); clearCorners(.55f, .3f, .9f); glCopyTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 0, 0, 16, 16); clearCorners(.1f, .8f, .85f); } glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glViewport(0, 0, W, H); glClearColor(.4f, .6f, .9f, 1); glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT); glEnable(GL_DEPTH_TEST); glEnable(GL_CULL_FACE); Mat vp = mul(perspective(.9f, W / (float)H, .1f, 100), lookAt(eye, at));
    for (int b = -1; b < 7; ++b) { /* -1 is the floor */
      const int k = b < 0 ? 3 : b < 2 ? b : b == 2 ? 2 : 3; const GLuint textures[8] = { white, white, white, white, moving, drawn, orange, copied };
      glUseProgram(prog[k]); glBindVertexArray(vao[k]); glActiveTexture(GL_TEXTURE1); if (k == 2) glBindTexture(GL_TEXTURE_2D, yellow); glActiveTexture(GL_TEXTURE0); glBindTexture(GL_TEXTURE_2D, textures[b + 1]); if (b == 5) glBindSampler(0, sampler);
      Mat m = mul(vp, b < 0 ? mul(translate(0, -.55f, 0), scale(14, .1f, 8)) : mul(translate((b - 3) * 1.25f, 0, 0), mul(rotateY(.5f), scale(.8f, .8f, .8f)))); glUniformMatrix4fv(glGetUniformLocation(prog[k], "mWorldViewProj"), 1, GL_FALSE, m.m); glDrawElements(GL_TRIANGLES, count, GL_UNSIGNED_SHORT, (void*)0); if (b == 5) glBindSampler(0, 0);
    }
    glBindVertexArray(0); glActiveTexture(GL_TEXTURE0); glBindBuffer(GL_ARRAY_BUFFER, 0); glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0); ui(); GLenum e = firstError(); if (e && !err) { err = e; printf("GL error 0x%X in frame %d\n", e, f); }
    if (f == frames - 1) save(out); swap(d, surf, f);
  }
  return err != 0;
}

static int mvpScene(int frames, const char* out, EGLDisplay d, EGLSurface surf) {
  GLuint p = program("attribute vec4 aPosition; attribute vec2 aTexCoord; attribute vec4 aColor; uniform mat4 uMVPMatrix; varying vec2 uv; varying vec4 c; void main() { gl_Position = uMVPMatrix * aPosition; uv = aTexCoord; c = aColor; }",
                     "precision mediump float; varying vec2 uv; varying vec4 c; uniform sampler2D uTexture; void main() { gl_FragColor = texture2D(uTexture, uv) * c; }");
  V v[24]; unsigned short idx[36]; int count = cubeMesh(v, idx); static float floorV[4][3] = { { -6, 0, 6 }, { 6, 0, 6 }, { -6, 0, -6 }, { 6, 0, -6 } }, floorT[4][2] = { { 0, 0 }, { 6, 0 }, { 0, 6 }, { 6, 6 } };
  unsigned short px[32 * 32]; for (int y = 0; y < 32; ++y) for (int x = 0; x < 32; ++x) px[y * 32 + x] = ((x / 16 + y / 16) & 1) ? 0xE71C : 0x9CD3; GLuint t; glGenTextures(1, &t); glBindTexture(GL_TEXTURE_2D, t); glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB, 32, 32, 0, GL_RGB, GL_UNSIGNED_SHORT_5_6_5, px); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
  GLuint pos = (GLuint)glGetAttribLocation(p, "aPosition"), uv = (GLuint)glGetAttribLocation(p, "aTexCoord"), col = (GLuint)glGetAttribLocation(p, "aColor"); GLint m = glGetUniformLocation(p, "uMVPMatrix"); GLenum err = 0;
  const float side = getenv("REMIX_DEMO_MIRRORED") && *getenv("REMIX_DEMO_MIRRORED") ? -1 : 1; Mat flip = scale(1, 1, side); for (int i = 0; i < 24; ++i) v[i].p[2] *= side; for (int i = 0; i < 4; ++i) floorV[i][2] *= side;
  for (int f = 0; f < frames; ++f) {
    float q = f < frames / 2 ? f / (float)(frames / 2) : 1, a = .3f + q * .5f, eye[3] = { sinf(a) * 6, 2.5f, cosf(a) * 6 }, at[3] = { 0, .5f, 0 }; Mat vp = mul(perspective(.9f, W / (float)H, .1f, 100), lookAt(eye, at));
    glViewport(0, 0, W, H); glClearColor(.4f, .6f, .9f, 1); glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT); glEnable(GL_DEPTH_TEST); glEnable(GL_CULL_FACE); glUseProgram(p); glBindTexture(GL_TEXTURE_2D, t); glBindBuffer(GL_ARRAY_BUFFER, 0);
    glEnableVertexAttribArray(pos); glEnableVertexAttribArray(uv); glDisableVertexAttribArray(col); glVertexAttrib4f(col, 1, 1, 1, 1);
    glVertexAttribPointer(pos, 3, GL_FLOAT, GL_FALSE, 12, floorV); glVertexAttribPointer(uv, 2, GL_FLOAT, GL_FALSE, 8, floorT); glUniformMatrix4fv(m, 1, GL_FALSE, mul(vp, flip).m); glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    static const float tint[3][4] = { { 1, .25f, .2f, 1 }, { .2f, .8f, .3f, 1 }, { .25f, .4f, 1, 1 } }; glVertexAttribPointer(pos, 3, GL_FLOAT, GL_FALSE, sizeof(V), v[0].p); glVertexAttribPointer(uv, 2, GL_FLOAT, GL_FALSE, sizeof(V), v[0].t);
    otherWindow();
    for (int i = 0; i < 3; ++i) { glVertexAttrib4fv(col, tint[i]); Mat w = mul(translate(i * 1.8f - 1.8f, .5f + .2f * i, i * -.6f), mul(rotateY(i * .6f), scale(1, 1 + .4f * i, 1))), mvp = mul(vp, w); glUniformMatrix4fv(m, 1, GL_FALSE, mul(mvp, flip).m); glDrawElements(GL_TRIANGLES, count, GL_UNSIGNED_SHORT, idx); }
    if (getenv("REMIX_DEMO_HAND")) {
      Mat body = mul(vp, translate(eye[0], eye[1], eye[2])), hand = mul(perspective(.6f, W / (float)H, .01f, 10), mul(translate(.35f, -.25f, -1.6f), mul(rotateY(.7f), scale(.2f, .2f, .5f)))); static const float skin[4] = { .9f, .6f, .4f, 1 };
      glVertexAttrib4fv(col, skin); glCullFace(GL_FRONT_AND_BACK); glUniformMatrix4fv(m, 1, GL_FALSE, mul(body, flip).m); glDrawElements(GL_TRIANGLES, count, GL_UNSIGNED_SHORT, idx); glCullFace(GL_BACK);
      Mat wall = mul(perspective(.9f, W / (float)H, .1f, 100), mul(translate(.31f, -.2f, -.9f), scale(.12f, .12f, .12f))); glVertexAttrib4fv(col, tint[2]); glUniformMatrix4fv(m, 1, GL_FALSE, mul(wall, flip).m); glDrawElements(GL_TRIANGLES, count, GL_UNSIGNED_SHORT, idx); glVertexAttrib4fv(col, skin);
      glClear(GL_DEPTH_BUFFER_BIT); glUniformMatrix4fv(m, 1, GL_FALSE, mul(hand, flip).m); glDrawElements(GL_TRIANGLES, count, GL_UNSIGNED_SHORT, idx);
    }
    ui(); GLenum e = firstError(); if (e && !err) { err = e; printf("GL error 0x%X in frame %d\n", e, f); }
    if (f == frames - 1) save(out);
    swap(d, surf, f);
  }
  return err != 0;
}

/* Draws the way PPSSPP does (with REMIX_DEMO_PIXELS=1 as since 2.0, where the shader places the picture in pixels): into two images of its own that take turns, upside down, with the display on top, then onto a part of the screen. Every
   frame sends its vertices again, at another place of another buffer. The world and view matrices are stored in rows. */
static Mat rows(Mat a) { Mat r; for (int c = 0; c < 4; ++c) for (int i = 0; i < 4; ++i) r.m[c * 4 + i] = a.m[i * 4 + c]; return r; }
static int pspScene(int frames, const char* out, EGLDisplay d, EGLSurface surf) {
  static const char* const vs = VS_HEAD "%s#define mul(x, y) ((x) * (y))\nin vec3 position; in vec2 texcoord; uniform mat4 u_proj; uniform mat4 u_world; uniform mat4 u_view; uniform vec4 u_uvscaleoffset; uniform vec4 u_matambientalpha; uniform vec3 u_vpScale; uniform vec3 u_vpOffset; uniform vec2 u_rasterOffset; uniform vec4 u_xywh; out vec4 v_color0; out vec3 v_texcoord;\n"
    "void main() { vec3 worldpos = mul(vec4(position, 1.0), u_world).xyz; vec4 viewPos = vec4(mul(vec4(worldpos, 1.0), u_view).xyz, 1.0); vec4 outPos = mul(u_proj, viewPos); v_color0 = u_matambientalpha; v_texcoord = vec3(texcoord.xy * u_uvscaleoffset.xy, 0.0);\n%s%s gl_Position = outPos; }";
  static const char* const pixels = "outPos.xyz = outPos.xyz * u_vpScale / outPos.w + u_vpOffset; outPos.xy -= u_rasterOffset; outPos.xy = floor(outPos.xy * 16.0 + 0.5) * 0.0625; outPos.xy = ((outPos.xy + u_xywh.xy) * u_xywh.zw - 1.0) * outPos.w; outPos.z = outPos.z * outPos.w / 32768.0 - outPos.w;";
  const int inPixels = getenv("REMIX_DEMO_PIXELS") != NULL;
  static const char* const fs = VS_HEAD "precision mediump float; in vec4 v_color0; in vec3 v_texcoord; uniform sampler2D tex; out vec4 o; void main() { o = texture(tex, v_texcoord.xy) * v_color0; }";
  static const char* const plain = VS_HEAD "precision mediump float; in vec4 v_color0; in vec3 v_texcoord; out vec4 o; void main() { o = v_color0 + vec4(v_texcoord * 0.0, 0.0); }";
  const char* ext = (const char*)glGetString(GL_EXTENSIONS); const int clip = ext && strstr(ext, "GL_EXT_clip_cull_distance"); char source[4096];
  snprintf(source, sizeof source, vs, clip ? "#extension GL_EXT_clip_cull_distance : enable\n" : "", clip ? "gl_ClipDistance[0] = outPos.z + outPos.w;" : "", inPixels ? pixels : ""); const GLuint prog[2] = { program(source, fs), program(source, plain) };
  const GLuint present = program(kPostVs, VS_HEAD "precision mediump float; in vec2 uv; uniform sampler2D tex; out vec4 o; void main() { o = vec4(texture(tex, vec2(uv.x, 1.0 - uv.y)).rgb, 1.0); }");
  const int w = H * 16 / 9 * 3 / 4, h = H * 3 / 4, x0 = (W - w) / 2, y0 = (H - h) / 2; GLuint fbo[2], color[2], depth[2]; glGenFramebuffers(2, fbo); glGenTextures(2, color); glGenRenderbuffers(2, depth);
  for (int i = 0; i < 2; ++i) {
    glBindTexture(GL_TEXTURE_2D, color[i]); glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST); glBindRenderbuffer(GL_RENDERBUFFER, depth[i]); glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, w, h);
    glBindFramebuffer(GL_FRAMEBUFFER, fbo[i]); glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, color[i], 0); glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, depth[i]);
  }
  V v[24]; unsigned short idx[36]; const int count = cubeMesh(v, idx); const GLuint brick = texture(64, 1), tiles = texture(64, 0); GLuint vbo[3], ibo[3]; glGenBuffers(3, vbo); glGenBuffers(3, ibo); GLenum err = 0;
  for (int f = 0; f < frames; ++f) {
    const float q = f < frames / 2 ? f / (float)(frames / 2) : 1, a = .3f + q * .3f, eye[3] = { sinf(a) * 7, 3.2f, cosf(a) * 7 }, at[3] = { 0, .4f, 0 }; const Mat view = lookAt(eye, at); Mat proj = perspective(.9f, 16 / 9.f, .1f, 100);
    if (!inPixels) for (int i = 1; i < 16; i += 4) proj.m[i] = -proj.m[i];
    glBindFramebuffer(GL_FRAMEBUFFER, fbo[f & 1]); glViewport(0, 0, w, h); glClearColor(.6f, .7f, .8f, 1); glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT); glEnable(GL_DEPTH_TEST); glEnable(GL_CULL_FACE); glCullFace(GL_FRONT);
    /* A buffer for the whole frame, in which everything has moved a little. */
    const size_t skip = (size_t)(f % 7) * 96, skipIndex = (size_t)(f % 5) * 12; char* data = calloc(1, skip + sizeof v); memcpy(data + skip, v, sizeof v); glBindBuffer(GL_ARRAY_BUFFER, vbo[f % 3]); glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)(skip + sizeof v), data, GL_STREAM_DRAW); free(data);
    data = calloc(1, skipIndex + sizeof idx); memcpy(data + skipIndex, idx, sizeof idx); glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, ibo[f % 3]); glBufferData(GL_ELEMENT_ARRAY_BUFFER, (GLsizeiptr)(skipIndex + sizeof idx), data, GL_STREAM_DRAW); free(data);
    for (int i = 0; i < 5; ++i) {
      static const float where[5][6] = { { 0, -.1f, 0, 12, .2f, 12 }, { -2, .6f, 0, 1.2f, 1.2f, 1.2f }, { 1.6f, .4f, -.8f, .8f, .8f, .8f }, { .4f, .3f, 1.8f, .6f, .6f, .6f }, { 2.6f, .25f, 1.4f, .5f, .5f, .5f } }; const float* k = where[i];
      static const float material[5][4] = { { 1, 1, 1, 1 }, { 1, 1, 1, 1 }, { 1, 1, 1, 1 }, { .9f, .15f, .1f, 1 }, { .1f, .3f, .9f, 1 } };
      const GLuint p = prog[i >= 3]; glUseProgram(p); glBindTexture(GL_TEXTURE_2D, i ? brick : tiles); const GLint pos = glGetAttribLocation(p, "position"), uv = glGetAttribLocation(p, "texcoord");
      glEnableVertexAttribArray((GLuint)pos); glVertexAttribPointer((GLuint)pos, 3, GL_FLOAT, GL_FALSE, sizeof(V), (char*)skip); if (uv >= 0) { glEnableVertexAttribArray((GLuint)uv); glVertexAttribPointer((GLuint)uv, 2, GL_FLOAT, GL_FALSE, sizeof(V), (char*)skip + 24); }
      glUniformMatrix4fv(glGetUniformLocation(p, "u_proj"), 1, GL_FALSE, proj.m); glUniformMatrix4fv(glGetUniformLocation(p, "u_view"), 1, GL_FALSE, rows(view).m); glUniformMatrix4fv(glGetUniformLocation(p, "u_world"), 1, GL_FALSE, rows(mul(translate(k[0], k[1], k[2]), mul(rotateY(i * .5f), scale(k[3], k[4], k[5])))).m);
      /* A PSP's screen of 480 x 272, in the middle of its 4096 x 4096 pixels. */
      if (inPixels) { glUniform3f(glGetUniformLocation(p, "u_vpScale"), 240, -136, 32767); glUniform3f(glGetUniformLocation(p, "u_vpOffset"), 2048, 2048, 32767); glUniform2f(glGetUniformLocation(p, "u_rasterOffset"), 1808, 1912); glUniform4f(glGetUniformLocation(p, "u_xywh"), 0, 0, 2.f / 480, 2.f / 272); }
      glUniform4f(glGetUniformLocation(p, "u_uvscaleoffset"), i ? 1 : 4, i ? 1 : 4, 0, 0); glUniform4fv(glGetUniformLocation(p, "u_matambientalpha"), 1, material[i]); glDrawElements(GL_TRIANGLES, count, GL_UNSIGNED_SHORT, (char*)skipIndex);
    }
    glCullFace(GL_BACK); ui(); glBindFramebuffer(GL_FRAMEBUFFER, 0); glDisable(GL_DEPTH_TEST); glDisable(GL_CULL_FACE); glViewport(0, 0, W, H); glClearColor(0, 0, 0, 1); glClear(GL_COLOR_BUFFER_BIT); glViewport(x0, y0, w, h); glUseProgram(present); glBindTexture(GL_TEXTURE_2D, color[f & 1]); glDrawArrays(GL_TRIANGLES, 0, 3);
    GLenum e = firstError(); if (e && !err) { err = e; printf("GL error 0x%X in frame %d\n", e, f); }
    if (f == frames - 1) save(out);
    swap(d, surf, f);
  }
  return err != 0;
}

/* The ground is stored where it is in the world, and its shader subtracts a point near the player that moves on in whole blocks. The view-projection
   matrix belongs to that point. Objects have one matrix that holds everything. Depth goes from 0 to 1, and the shader's last lines correct that. */
static int blockHeight(int x, int z) { return 8 + (int)floorf(1.5f * sinf(x * .35f) + 1.5f * cosf(z * .3f)); }
/* A sheet of 16 x 16 blocks that the game draws itself. Water gets another shade in every frame. */
enum { GRASS = 18, DIRT = 35, WATER = 200 };
static void drawSheet(GLuint fbo, int frame) {
  static const float color[3][3] = { { .8f, .8f, .8f }, { .75f, .75f, .75f }, { .9f, .9f, .9f } }; static const int tile[3] = { GRASS, DIRT, WATER };
  glBindFramebuffer(GL_FRAMEBUFFER, fbo); glDisable(GL_SCISSOR_TEST); glClearColor(1, 0, 1, 1); glClear(GL_COLOR_BUFFER_BIT); glEnable(GL_SCISSOR_TEST);   /* no block may show its neighbours */
  for (int i = 0; i < 3; ++i) for (int k = 0; k < 16; ++k) { const float s = ((k & 3) + (k >> 2)) & 1 ? 1 : .75f + (i == 2 ? .02f * (float)(frame % 5) : 0); glScissor(tile[i] % 16 * 16 + (k & 3) * 4, tile[i] / 16 * 16 + (k >> 2) * 4, 4, 4); glClearColor(color[i][0] * s, color[i][1] * s, color[i][2] * s, 1); glClear(GL_COLOR_BUFFER_BIT); }
  glDisable(GL_SCISSOR_TEST); glBindFramebuffer(GL_FRAMEBUFFER, 0);
}
static void onSheet(float* t, int tile) { t[0] = ((float)(tile % 16) + .02f + .96f * t[0]) / 16; t[1] = ((float)(tile / 16) + .02f + .96f * t[1]) / 16; }
static int blocksScene(int frames, const char* out, EGLDisplay d, EGLSurface surf) {
#define FIX "gl_Position.y *= u_glymul; gl_Position.z = 2.0 * gl_Position.z - gl_Position.w; }"
  const GLuint ground = program("uniform vec2 u_origin; uniform mat4 u_viewProjectionMatrix; uniform vec3 u_viewPosition; uniform vec2 u_fogStartInvLength; uniform float u_glymul; attribute vec3 a_position; attribute vec4 a_color; attribute vec2 a_texcoord; varying vec4 v_color; varying vec2 v_texcoord; varying float v_fog;\n"
    "void main() { v_color = a_color; v_texcoord = a_texcoord; vec3 away = u_viewPosition - a_position; v_fog = clamp((length(away) - u_fogStartInvLength.x) * u_fogStartInvLength.y, 0.0, 1.0);\n"
    "gl_Position = u_viewProjectionMatrix * vec4(a_position.x - u_origin.x, a_position.y, a_position.z - u_origin.y, 1.0); " FIX,
    "precision mediump float; uniform sampler2D u_texture; uniform vec3 u_fogColor; varying vec4 v_color; varying vec2 v_texcoord; varying float v_fog; void main() { vec4 c = texture2D(u_texture, v_texcoord) * v_color; gl_FragColor = mix(c, vec4(u_fogColor * c.a, c.a), v_fog); }");
  const GLuint object = program("uniform mat4 u_worldViewProjectionMatrix; uniform vec4 u_color; uniform float u_glymul; attribute vec3 a_position; attribute vec2 a_texcoord; varying vec4 v_color; varying vec2 v_texcoord; void main() { v_color = u_color; v_texcoord = a_texcoord; gl_Position = u_worldViewProjectionMatrix * vec4(a_position, 1.0); " FIX,
    "precision mediump float; uniform sampler2D u_texture; varying vec4 v_color; varying vec2 v_texcoord; void main() { gl_FragColor = texture2D(u_texture, v_texcoord) * v_color; }");
  /* Several parts in one draw, each with a matrix of its own. */
  const GLuint parts = program("uniform mat4 u_worldViewProjectionMatrix[4]; uniform vec4 u_color; uniform float u_glymul; attribute vec3 a_position; attribute vec2 a_texcoord; attribute float a_instance; varying vec4 v_color; varying vec2 v_texcoord; void main() { int instance = int(a_instance); v_color = u_color; v_texcoord = a_texcoord; gl_Position = u_worldViewProjectionMatrix[instance] * vec4(a_position, 1.0); " FIX,
    "precision mediump float; uniform sampler2D u_texture; varying vec4 v_color; varying vec2 v_texcoord; void main() { gl_FragColor = texture2D(u_texture, v_texcoord) * v_color; }");
  /* Water. The alpha of its color only says whether a side is seen, and its opacity follows from the angle of view. */
  const GLuint sea = program("uniform vec2 u_origin; uniform mat4 u_viewProjectionMatrix; uniform vec3 u_viewPosition; uniform float u_glymul; attribute vec3 a_position; attribute vec4 a_color; attribute vec2 a_texcoord; varying vec4 v_color; varying vec2 v_texcoord;\n"
    "void main() { v_texcoord = a_texcoord; vec3 toEye = u_viewPosition - a_position; float steep = abs(toEye.y) / length(toEye), opacity = mix(clamp(1.1 - 0.7 * steep, 0.0, 1.0), 0.8, a_color.a); v_color = vec4(a_color.rgb * opacity, opacity);\n"
    "gl_Position = u_viewProjectionMatrix * vec4(a_position.x - u_origin.x, a_position.y, a_position.z - u_origin.y, 1.0); " FIX,
    "precision mediump float; uniform sampler2D u_texture; varying vec4 v_color; varying vec2 v_texcoord; void main() { gl_FragColor = texture2D(u_texture, v_texcoord) * v_color; }");
  enum { CHUNKS = 4, SIDE = 16, X0 = 1184, Z0 = -720 }; typedef struct { float p[3]; unsigned char c[4]; float t[2]; } B; GLuint vbo[CHUNKS * CHUNKS], cubes[2]; int sizes[CHUNKS * CHUNKS];
  for (int k = 0; k < CHUNKS * CHUNKS; ++k) {
    B* b = malloc(sizeof(B) * SIDE * SIDE * 5 * 6); int n = 0;
    for (int i = 0; i < SIDE * SIDE; ++i) {
      const int x = X0 + k % CHUNKS * SIDE + i % SIDE, z = Z0 + k / CHUNKS * SIDE + i / SIDE, h = blockHeight(x, z); static const int side[5][2] = { { 0, 0 }, { 1, 0 }, { -1, 0 }, { 0, 1 }, { 0, -1 } };
      for (int f = 0; f < 5; ++f) {
        const int low = f ? blockHeight(x + side[f][0], z + side[f][1]) : h; if (f && low >= h) continue;
        float q[4][3]; static const int turn[4][2] = { { 0, 0 }, { 0, 1 }, { 1, 1 }, { 1, 0 } };
        for (int v = 0; v < 4; ++v) {
          if (!f) { q[v][0] = (float)(x + turn[v][0]); q[v][1] = (float)h; q[v][2] = (float)(z + turn[v][1]); continue; }
          const int sx = side[f][0], sz = side[f][1], along = turn[v][0]; q[v][1] = (float)(turn[v][1] ? h : low);
          q[v][0] = sx ? (float)(x + (sx > 0)) : (float)(x + (sz > 0 ? along : 1 - along)); q[v][2] = sz ? (float)(z + (sz > 0)) : (float)(z + (sx > 0 ? 1 - along : along));
        }
        static const int order[2][6] = { { 0, 1, 2, 0, 2, 3 }, { 0, 2, 1, 0, 3, 2 } };
        for (int v = 0; v < 6; ++v) { const int e = order[f != 0][v]; B* o = &b[n++]; memcpy(o->p, q[e], 12); o->c[0] = f ? 150 : 110; o->c[1] = f ? 110 : 200; o->c[2] = f ? 70 : 90; o->c[3] = 255; o->t[0] = (float)turn[e][0]; o->t[1] = (float)turn[e][1]; onSheet(o->t, f ? DIRT : GRASS); }
      }
    }
    glGenBuffers(1, &vbo[k]); glBindBuffer(GL_ARRAY_BUFFER, vbo[k]); glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)sizeof(B) * n, b, GL_STATIC_DRAW); sizes[k] = n; free(b);
  }
  V v[24]; unsigned short idx[36]; const int count = cubeMesh(v, idx); glGenBuffers(2, cubes); glBindBuffer(GL_ARRAY_BUFFER, cubes[0]); glBufferData(GL_ARRAY_BUFFER, sizeof v, v, GL_STATIC_DRAW); glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, cubes[1]); glBufferData(GL_ELEMENT_ARRAY_BUFFER, sizeof idx, idx, GL_STATIC_DRAW);
  struct { V v; float instance; } sails[96]; unsigned short sailIdx[144]; for (int i = 0; i < 96; ++i) { sails[i].v = v[i % 24]; sails[i].instance = (float)(i / 24); } for (int i = 0; i < 144; ++i) sailIdx[i] = (unsigned short)(idx[i % 36] + i / 36 * 24);
  GLuint sailBuffers[2], water; glGenBuffers(2, sailBuffers); glBindBuffer(GL_ARRAY_BUFFER, sailBuffers[0]); glBufferData(GL_ARRAY_BUFFER, sizeof sails, sails, GL_STATIC_DRAW); glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, sailBuffers[1]); glBufferData(GL_ELEMENT_ARRAY_BUFFER, sizeof sailIdx, sailIdx, GL_STATIC_DRAW);
  const int seaBlocks = CHUNKS * SIDE * CHUNKS * SIDE; { static const int at[6] = { 0, 1, 2, 0, 2, 3 }; static const int turn[4][2] = { { 0, 0 }, { 0, 1 }, { 1, 1 }, { 1, 0 } }; B* b = malloc(sizeof(B) * 6 * (size_t)seaBlocks);
    for (int i = 0; i < seaBlocks * 6; ++i) { const int* k = turn[at[i % 6]]; B* o = &b[i]; o->p[0] = (float)(X0 + i / 6 % (CHUNKS * SIDE) + k[0]); o->p[1] = 7.4f; o->p[2] = (float)(Z0 + i / 6 / (CHUNKS * SIDE) + k[1]); o->c[0] = 20; o->c[1] = 120; o->c[2] = 170; o->c[3] = 0; o->t[0] = (float)k[0]; o->t[1] = (float)k[1]; onSheet(o->t, WATER); }
    glGenBuffers(1, &water); glBindBuffer(GL_ARRAY_BUFFER, water); glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)sizeof(B) * 6 * seaBlocks, b, GL_STATIC_DRAW); free(b); }
  GLuint sheet, sheetFbo; glGenTextures(1, &sheet); glBindTexture(GL_TEXTURE_2D, sheet); glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 256, 256, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE); glGenFramebuffers(1, &sheetFbo); glBindFramebuffer(GL_FRAMEBUFFER, sheetFbo); glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, sheet, 0); glBindFramebuffer(GL_FRAMEBUFFER, 0);
  const GLuint tiles = texture(16, 0); const float mx = X0 + CHUNKS * SIDE / 2.f, mz = Z0 + CHUNKS * SIDE / 2.f; GLenum err = 0;
  for (int f = 0; f < frames; ++f) {
    const float q = f < frames / 2 ? f / (float)(frames / 2) : 1, eye[3] = { mx - 6 + q * 5.3f, 15.4f, mz + 13 - q * 3.6f }, at[3] = { mx, 9.5f, mz }, origin[2] = { floorf(eye[0]), floorf(eye[2]) };
    const float near[3] = { eye[0] - origin[0], eye[1], eye[2] - origin[1] }, to[3] = { at[0] - origin[0], at[1], at[2] - origin[1] }; Mat proj = perspective(1.1f, W / (float)H, .1f, 200); for (int i = 0; i < 16; i += 4) proj.m[i + 2] = (proj.m[i + 2] + proj.m[i + 3]) / 2;
    const Mat vp = mul(proj, lookAt(near, to)); drawSheet(sheetFbo, f);
    glViewport(0, 0, W, H); glClearColor(.55f, .7f, .9f, 1); glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT); glEnable(GL_DEPTH_TEST); glEnable(GL_CULL_FACE); glBindTexture(GL_TEXTURE_2D, tiles);
    glUseProgram(object); glBindBuffer(GL_ARRAY_BUFFER, cubes[0]); glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, cubes[1]); GLuint pos = (GLuint)glGetAttribLocation(object, "a_position"), uv = (GLuint)glGetAttribLocation(object, "a_texcoord"), col;
    glEnableVertexAttribArray(pos); glEnableVertexAttribArray(uv); glVertexAttribPointer(pos, 3, GL_FLOAT, GL_FALSE, sizeof(V), (void*)0); glVertexAttribPointer(uv, 2, GL_FLOAT, GL_FALSE, sizeof(V), (void*)24); glUniform1f(glGetUniformLocation(object, "u_glymul"), 1);
    for (int i = 0; i < 3; ++i) {
      static const float box[3][6] = { { 0, 11.6f, 0, 5, 1.6f, 2.4f }, { 0, 14, 0, .4f, 3.4f, .4f }, { -5, 11.4f, 2, 1.2f, 1.2f, 1.2f } }, tint[3][4] = { { .9f, .2f, .1f, 1 }, { .9f, .2f, .1f, 1 }, { .15f, .25f, .95f, 1 } }; const float* k = box[i];
      glUniform4fv(glGetUniformLocation(object, "u_color"), 1, tint[i]); glUniformMatrix4fv(glGetUniformLocation(object, "u_worldViewProjectionMatrix"), 1, GL_FALSE, mul(vp, mul(translate(mx + k[0] - origin[0], k[1], mz + k[2] - origin[1]), mul(rotateY(.4f), scale(k[3], k[4], k[5])))).m); glDrawElements(GL_TRIANGLES, count, GL_UNSIGNED_SHORT, (void*)0);
    }
    glDisableVertexAttribArray(pos); glDisableVertexAttribArray(uv); glUseProgram(parts); glBindBuffer(GL_ARRAY_BUFFER, sailBuffers[0]); glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, sailBuffers[1]); pos = (GLuint)glGetAttribLocation(parts, "a_position"); uv = (GLuint)glGetAttribLocation(parts, "a_texcoord"); col = (GLuint)glGetAttribLocation(parts, "a_instance");
    glEnableVertexAttribArray(pos); glEnableVertexAttribArray(uv); glEnableVertexAttribArray(col); glVertexAttribPointer(pos, 3, GL_FLOAT, GL_FALSE, sizeof sails[0], (void*)0); glVertexAttribPointer(uv, 2, GL_FLOAT, GL_FALSE, sizeof sails[0], (void*)24); glVertexAttribPointer(col, 1, GL_FLOAT, GL_FALSE, sizeof sails[0], (void*)sizeof(V)); glUniform1f(glGetUniformLocation(parts, "u_glymul"), 1); glUniform4f(glGetUniformLocation(parts, "u_color"), .9f, .1f, .9f, 1);
    { Mat m[4]; for (int i = 0; i < 4; ++i) m[i] = mul(vp, mul(translate(mx - origin[0] + (i - 1.5f) * 5, 14.f + (i & 1) * 1.5f, mz - origin[1] - 3), mul(rotateY(.3f * i), scale(1.8f, 1.8f, .2f)))); glUniformMatrix4fv(glGetUniformLocation(parts, "u_worldViewProjectionMatrix"), 4, GL_FALSE, m[0].m); } glDrawElements(GL_TRIANGLES, 144, GL_UNSIGNED_SHORT, (void*)0);
    glDisableVertexAttribArray(pos); glDisableVertexAttribArray(uv); glDisableVertexAttribArray(col); glUseProgram(ground); glBindTexture(GL_TEXTURE_2D, sheet); pos = (GLuint)glGetAttribLocation(ground, "a_position"); uv = (GLuint)glGetAttribLocation(ground, "a_texcoord"); col = (GLuint)glGetAttribLocation(ground, "a_color"); glEnableVertexAttribArray(pos); glEnableVertexAttribArray(uv); glEnableVertexAttribArray(col);
    glUniform2fv(glGetUniformLocation(ground, "u_origin"), 1, origin); glUniformMatrix4fv(glGetUniformLocation(ground, "u_viewProjectionMatrix"), 1, GL_FALSE, vp.m); glUniform3fv(glGetUniformLocation(ground, "u_viewPosition"), 1, eye); glUniform2f(glGetUniformLocation(ground, "u_fogStartInvLength"), 60, 1 / 40.f); glUniform3f(glGetUniformLocation(ground, "u_fogColor"), .55f, .7f, .9f); glUniform1f(glGetUniformLocation(ground, "u_glymul"), 1);
    for (int k = 0; k < CHUNKS * CHUNKS; ++k) { glBindBuffer(GL_ARRAY_BUFFER, vbo[k]); glVertexAttribPointer(pos, 3, GL_FLOAT, GL_FALSE, sizeof(B), (void*)0); glVertexAttribPointer(col, 4, GL_UNSIGNED_BYTE, GL_TRUE, sizeof(B), (void*)12); glVertexAttribPointer(uv, 2, GL_FLOAT, GL_FALSE, sizeof(B), (void*)16); glDrawArrays(GL_TRIANGLES, 0, sizes[k]); }
    /* Water, whose color is already multiplied by its alpha. */
    glEnable(GL_BLEND); glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA); glUseProgram(sea); glBindBuffer(GL_ARRAY_BUFFER, water);
    glUniform2fv(glGetUniformLocation(sea, "u_origin"), 1, origin); glUniformMatrix4fv(glGetUniformLocation(sea, "u_viewProjectionMatrix"), 1, GL_FALSE, vp.m); glUniform3fv(glGetUniformLocation(sea, "u_viewPosition"), 1, eye); glUniform1f(glGetUniformLocation(sea, "u_glymul"), 1);
    glDisableVertexAttribArray(pos); glDisableVertexAttribArray(uv); glDisableVertexAttribArray(col); pos = (GLuint)glGetAttribLocation(sea, "a_position"); uv = (GLuint)glGetAttribLocation(sea, "a_texcoord"); col = (GLuint)glGetAttribLocation(sea, "a_color"); glEnableVertexAttribArray(pos); glEnableVertexAttribArray(uv); glEnableVertexAttribArray(col);
    glVertexAttribPointer(pos, 3, GL_FLOAT, GL_FALSE, sizeof(B), (void*)0); glVertexAttribPointer(col, 4, GL_UNSIGNED_BYTE, GL_TRUE, sizeof(B), (void*)12); glVertexAttribPointer(uv, 2, GL_FLOAT, GL_FALSE, sizeof(B), (void*)16); glDrawArrays(GL_TRIANGLES, 0, seaBlocks * 6); glDisable(GL_BLEND);
    glDisableVertexAttribArray(col); ui(); GLenum e = firstError(); if (e && !err) { err = e; printf("GL error 0x%X in frame %d\n", e, f); }
    if (f == frames - 1) save(out);
    swap(d, surf, f);
  }
  return err != 0;
}

int main(int argc, char** argv) {
  if (argc < 4) { printf("usage: %s unity|ubo|mvp|textures|psp|blocks FRAMES OUT.ppm\n", argv[0]); return 2; }
  if (getenv("REMIX_DEMO_SIZE")) sscanf(getenv("REMIX_DEMO_SIZE"), "%dx%d", &W, &H);
  int es2 = !strcmp(argv[1], "mvp"); useUbo = !strcmp(argv[1], "ubo");
  EGLDisplay d = eglGetDisplay(EGL_DEFAULT_DISPLAY); if (!eglInitialize(d, NULL, NULL)) { printf("no EGL\n"); return 77; }
  EGLint ca[] = { EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RENDERABLE_TYPE, es2 ? EGL_OPENGL_ES2_BIT : EGL_OPENGL_ES3_BIT, EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8, EGL_DEPTH_SIZE, 24, EGL_NONE }; EGLConfig cfg; EGLint n = 0; eglChooseConfig(d, ca, &cfg, 1, &n); if (!n) { printf("no config\n"); return 77; }
  EGLint pa[] = { EGL_WIDTH, W, EGL_HEIGHT, H, EGL_NONE }, xa[] = { EGL_CONTEXT_CLIENT_VERSION, es2 ? 2 : 3, EGL_NONE }; eglBindAPI(EGL_OPENGL_ES_API);
  EGLSurface s = eglCreatePbufferSurface(d, cfg, pa); EGLContext c = eglCreateContext(d, cfg, EGL_NO_CONTEXT, xa); if (!eglMakeCurrent(d, s, s, c)) { printf("no context\n"); return 77; }
  if (getenv("REMIX_DEMO_WINDOW")) { win.d = d; win.cfg = cfg; win.on = 1; sem_init(&win.go, 0, 0); sem_init(&win.done, 0, 0); pthread_create(&win.thread, NULL, windowThread, NULL); pthread_setname_np(win.thread, getenv("REMIX_DEMO_WINDOW")); }
  int bad = !strcmp(argv[1], "blocks") ? blocksScene(atoi(argv[2]), argv[3], d, s) : !strcmp(argv[1], "psp") ? pspScene(atoi(argv[2]), argv[3], d, s) : !strcmp(argv[1], "textures") ? texturesScene(atoi(argv[2]), argv[3], d, s) : es2 ? mvpScene(atoi(argv[2]), argv[3], d, s) : unityScene(atoi(argv[2]), argv[3], d, s);
  if (win.on) { win.stop = 1; sem_post(&win.go); pthread_join(win.thread, NULL); printf("foreign pixels in the second window: %d\n", win.bad); bad |= win.bad > 0; }
  printf("%s, GL errors: %s\n", glGetString(GL_VERSION), bad ? "yes" : "none"); eglMakeCurrent(d, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT); eglDestroyContext(d, c); eglTerminate(d); return bad;
}
