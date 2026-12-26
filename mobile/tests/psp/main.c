// A small PSP game for testing Remix Plus Mobile with PPSSPP: a beach with the kinds of draws that PSP games use.
// Every part goes through another way to the GPU, so a part that is missing in the ray traced picture says which way is broken.
#include <math.h>
#include <pspdisplay.h>
#include <pspgu.h>
#include <pspgum.h>
#include <pspkernel.h>
#include <string.h>

PSP_MODULE_INFO("Remix Beach", 0, 1, 1);
PSP_MAIN_THREAD_ATTR(THREAD_ATTR_USER | THREAD_ATTR_VFPU);

#define ALIGNED __attribute__((aligned(16)))
enum { kWidth = 480, kHeight = 272, kStride = 512, kFrameSize = kStride * kHeight * 4, kTexture = 64, kGrid = 24 };

typedef struct { float u, v; unsigned color; float x, y, z; } Vertex;                                     // sand, water
typedef struct { short u, v; unsigned color; short x, y, z, pad; } SmallVertex;                            // rocks: 16 bits, scaled by the model matrix
typedef struct { float weight[2]; float u, v; unsigned color; float nx, ny, nz, x, y, z; } SkinnedVertex;  // the character: two bones, lit
typedef struct { float u, v; float nx, ny, nz, x, y, z; } LitVertex;                                       // the boat and the buoys: lit, without colors
typedef struct { unsigned color; short x, y, z, pad; } FlatVertex;                                         // the display

static unsigned ALIGNED g_list[262144];
static unsigned ALIGNED g_sand[kTexture * kTexture], g_waves[kTexture * kTexture], g_stone[kTexture * kTexture], g_wood[kTexture * kTexture], g_cloth[kTexture * kTexture];
static Vertex ALIGNED g_ground[kGrid][(kGrid + 1) * 2], g_water[kGrid][(kGrid + 1) * 2];
static SmallVertex ALIGNED g_rock[9 * 17]; static unsigned short ALIGNED g_rockIndices[8 * 16 * 6];
static SkinnedVertex ALIGNED g_body[9 * 17]; static unsigned short ALIGNED g_bodyIndices[8 * 16 * 6];
static LitVertex ALIGNED g_boat[8 * 6], g_ball[8 * 16 * 6];

static unsigned g_seed = 1;
static float noise(void) { g_seed = g_seed * 1103515245u + 12345u; return (float)(g_seed >> 16 & 0x7fff) / 32767.0f; }
static unsigned rgba(float r, float g, float b, float a) { return (unsigned)(r * 255) | (unsigned)(g * 255) << 8 | (unsigned)(b * 255) << 16 | (unsigned)(a * 255) << 24; }

static void makeTexture(unsigned* to, float r, float g, float b, float a, float grain, int stripes) {
  for (int y = 0; y < kTexture; ++y) for (int x = 0; x < kTexture; ++x) {
    const float k = 1 - grain * noise() - (stripes && (y / 8 & 1) ? 0.25f : 0);
    to[y * kTexture + x] = rgba(r * k, g * k, b * k, a);
  }
}
static float groundHeight(float x, float z) { return z * 0.09f + sinf(x * 0.7f) * 0.05f; }

static void makeStrips(Vertex to[kGrid][(kGrid + 1) * 2], float size, float repeat, int water) {
  for (int j = 0; j < kGrid; ++j) for (int i = 0; i <= kGrid; ++i) for (int k = 0; k < 2; ++k) {
    Vertex* v = &to[j][i * 2 + k];
    const float a = (float)i / kGrid, b = (float)(j + k) / kGrid;
    v->u = a * repeat; v->v = b * repeat; v->x = (a - 0.5f) * size; v->z = (b - 0.5f) * size;
    v->y = water ? 0 : groundHeight(v->x, v->z); v->color = water ? 0xb0ffffffu : 0xffffffffu;
  }
}

// A ball of 8 by 16 parts, as an index list whose triangles face outwards.
static void ballPoint(int j, int i, float* p) { const float a = (float)j / 8 * GU_PI, b = (float)i / 16 * 2 * GU_PI; p[0] = sinf(a) * cosf(b); p[1] = cosf(a); p[2] = sinf(a) * sinf(b); }
static void ballIndices(unsigned short* to) {
  for (int j = 0; j < 8; ++j) for (int i = 0; i < 16; ++i) {
    const unsigned short a = j * 17 + i, b = a + 1, c = a + 17, d = c + 1, all[6] = { a, b, c, b, d, c };
    memcpy(to, all, sizeof(all)); to += 6;
  }
}

static void makeModels(void) {
  for (int j = 0; j <= 8; ++j) for (int i = 0; i <= 16; ++i) {
    float p[3]; ballPoint(j, i, p); const int n = j * 17 + i; const float bump = 1 - 0.12f * (float)((i * 7 + j * 3) % 5) / 4 * (i % 16 != 0);
    SmallVertex* r = &g_rock[n]; r->u = i * 4096; r->v = j * 4096; r->color = 0xffffffffu; r->x = (short)(p[0] * bump * 32000); r->y = (short)(p[1] * bump * 32000); r->z = (short)(p[2] * bump * 32000);
    SkinnedVertex* s = &g_body[n]; s->weight[1] = p[1] > 0 ? p[1] : 0; s->weight[0] = 1 - s->weight[1]; s->u = i / 4.0f; s->v = j / 4.0f; s->color = 0xffffffffu;
    s->nx = p[0]; s->ny = p[1] * 0.3f; s->nz = p[2]; s->x = p[0] * 0.32f; s->y = p[1] * 0.9f + 0.9f; s->z = p[2] * 0.24f;
  }
  ballIndices(g_rockIndices); ballIndices(g_bodyIndices);
  for (int n = 0; n < 8 * 16 * 6; ++n) { const SkinnedVertex* s = &g_body[g_bodyIndices[n]]; LitVertex* v = &g_ball[n]; const float y = (s->y - 0.9f) / 0.9f; v->u = s->u; v->v = s->v; v->nx = s->x / 0.32f; v->ny = y; v->nz = s->z / 0.24f; v->x = v->nx; v->y = v->ny; v->z = v->nz; }
  // The boat's hull, seen from both sides: six walls and a floor.
  static const float hull[8][3] = { { -2, 0.5f, 0 }, { -1.2f, 0.4f, 0.5f }, { 1.2f, 0.4f, 0.5f }, { 2, 0.5f, 0 }, { 1.2f, 0.4f, -0.5f }, { -1.2f, 0.4f, -0.5f }, { -1.2f, 0, 0 }, { 1.2f, 0, 0 } };
  static const unsigned char walls[16][3] = { { 0, 6, 1 }, { 1, 6, 7 }, { 1, 7, 2 }, { 2, 7, 3 }, { 3, 7, 4 }, { 4, 7, 6 }, { 4, 6, 5 }, { 5, 6, 0 } };
  for (int t = 0; t < 8; ++t) for (int k = 0; k < 3; ++k) {
    const float* p = hull[walls[t][k]]; LitVertex* v = &g_boat[t * 3 + k];
    v->x = p[0]; v->y = p[1]; v->z = p[2]; v->u = p[0]; v->v = p[1] * 3; v->nx = 0; v->ny = 0.6f; v->nz = p[2] >= 0 ? 0.8f : -0.8f;
  }
}

static void useTexture(const unsigned* t) {
  sceGuTexMode(GU_PSM_8888, 0, 0, 0); sceGuTexImage(0, kTexture, kTexture, kTexture, t); sceGuTexFunc(GU_TFX_MODULATE, GU_TCC_RGBA);
  sceGuTexFilter(GU_LINEAR, GU_LINEAR); sceGuTexWrap(GU_REPEAT, GU_REPEAT);
}
static void place(float x, float y, float z, float sx, float sy, float sz, float turn) {
  ScePspFVector3 at = { x, y, z }, size = { sx, sy, sz };
  sceGumMatrixMode(GU_MODEL); sceGumLoadIdentity(); sceGumTranslate(&at); sceGumRotateY(turn); sceGumScale(&size);
}
static void bar(int x, int y, int w, int h, unsigned color) {
  FlatVertex* v = (FlatVertex*)sceGuGetMemory(2 * sizeof(FlatVertex));
  v[0].color = v[1].color = color; v[0].x = x; v[0].y = y; v[1].x = x + w; v[1].y = y + h; v[0].z = v[1].z = 0;
  sceGuDrawArray(GU_SPRITES, GU_COLOR_8888 | GU_VERTEX_16BIT | GU_TRANSFORM_2D, 2, 0, v);
}
static void circle(int x, int y, int r, unsigned color) {
  FlatVertex* v = (FlatVertex*)sceGuGetMemory(26 * sizeof(FlatVertex));
  for (int i = 0; i < 26; ++i) { const float a = (float)(i - 1) / 24 * 2 * GU_PI; v[i].color = color; v[i].x = x + (i ? (short)(cosf(a) * r) : 0); v[i].y = y + (i ? (short)(sinf(a) * r) : 0); v[i].z = 0; }
  sceGuDrawArray(GU_TRIANGLE_FAN, GU_COLOR_8888 | GU_VERTEX_16BIT | GU_TRANSFORM_2D, 26, 0, v);
}

int main(void) {
  makeTexture(g_sand, 0.93f, 0.80f, 0.55f, 1, 0.12f, 0); makeTexture(g_waves, 0.35f, 0.55f, 0.58f, 1, 0.25f, 0); makeTexture(g_stone, 0.42f, 0.40f, 0.36f, 1, 0.5f, 0);
  makeTexture(g_wood, 0.60f, 0.50f, 0.32f, 1, 0.1f, 1); makeTexture(g_cloth, 0.42f, 0.45f, 0.25f, 1, 0.3f, 0);
  makeStrips(g_ground, 24, 12, 0); makeStrips(g_water, 40, 10, 1); makeModels();
  sceKernelDcacheWritebackAll();

  sceGuInit(); sceGuStart(GU_DIRECT, g_list);
  sceGuDrawBuffer(GU_PSM_8888, (void*)0, kStride); sceGuDispBuffer(kWidth, kHeight, (void*)kFrameSize, kStride); sceGuDepthBuffer((void*)(kFrameSize * 2), kStride);
  sceGuOffset(2048 - kWidth / 2, 2048 - kHeight / 2); sceGuViewport(2048, 2048, kWidth, kHeight); sceGuDepthRange(65535, 0);
  sceGuScissor(0, 0, kWidth, kHeight); sceGuEnable(GU_SCISSOR_TEST); sceGuDepthFunc(GU_GEQUAL); sceGuEnable(GU_DEPTH_TEST);
  sceGuShadeModel(GU_SMOOTH); sceGuEnable(GU_TEXTURE_2D); sceGuEnable(GU_CLIP_PLANES);
  sceGuFinish(); sceGuSync(GU_SYNC_FINISH, GU_SYNC_WHAT_DONE); sceDisplayWaitVblankStart(); sceGuDisplay(GU_TRUE);

  for (int frame = 0;; ++frame) {
    const float time = (float)frame / 60;
    sceGuStart(GU_DIRECT, g_list);
    sceGuClearColor(0xffd8c8b0u); sceGuClearDepth(0); sceGuClear(GU_COLOR_BUFFER_BIT | GU_DEPTH_BUFFER_BIT);

    sceGumMatrixMode(GU_PROJECTION); sceGumLoadIdentity(); sceGumPerspective(50, 16.0f / 9.0f, 0.5f, 200);
    ScePspFVector3 eye = { sinf(time * 0.1f) * 0.4f, 4.2f, 8.5f }, at = { 0, 0.6f, -1 }, up = { 0, 1, 0 };
    sceGumMatrixMode(GU_VIEW); sceGumLoadIdentity(); sceGumLookAt(&eye, &at, &up);

    // Sand: strips with baked colors, of which only the front shows.
    sceGuEnable(GU_CULL_FACE); sceGuFrontFace(GU_CCW); useTexture(g_sand); place(0, 0, 0, 1, 1, 1, 0);
    for (int j = 0; j < kGrid; ++j) sceGumDrawArray(GU_TRIANGLE_STRIP, GU_TEXTURE_32BITF | GU_COLOR_8888 | GU_VERTEX_32BITF | GU_TRANSFORM_3D, (kGrid + 1) * 2, 0, g_ground[j]);

    // Rocks: indexed, with 16 bits for a position.
    useTexture(g_stone); static const float rocks[4][5] = { { -4, 0.2f, 0.6f, 2.2f, 0.7f }, { 0.2f, 0, -1.8f, 0.7f, 0.35f }, { 2.4f, 0, -1.7f, 0.7f, 0.35f }, { -2.2f, 0.25f, 3.6f, 0.8f, 0.4f } };
    for (int r = 0; r < 4; ++r) { place(rocks[r][0], rocks[r][1], rocks[r][2], rocks[r][3], rocks[r][4], rocks[r][3] * 0.6f, (float)r); sceGumDrawArray(GU_TRIANGLES, GU_TEXTURE_16BIT | GU_COLOR_8888 | GU_VERTEX_16BIT | GU_INDEX_16BIT | GU_TRANSFORM_3D, 8 * 16 * 6, g_rockIndices, g_rock); }

    // Lit objects.
    ScePspFVector3 light = { 0.4f, 1, 0.5f }; sceGuEnable(GU_LIGHTING); sceGuEnable(GU_LIGHT0); sceGuLight(0, GU_DIRECTIONAL, GU_DIFFUSE, &light); sceGuLightColor(0, GU_DIFFUSE, 0xffc0d0d8u); sceGuAmbient(0xff706860u);
    sceGuColorMaterial(GU_AMBIENT | GU_DIFFUSE); sceGuColor(0xffffffffu);
    const int lit = GU_TEXTURE_32BITF | GU_NORMAL_32BITF | GU_VERTEX_32BITF | GU_TRANSFORM_3D;
    sceGuDisable(GU_CULL_FACE); useTexture(g_wood); place(-4.2f, 0.02f, -3.2f, 1, 1, 1, 0.5f); sceGumDrawArray(GU_TRIANGLES, lit, 24, 0, g_boat); sceGuEnable(GU_CULL_FACE);
    sceGuDisable(GU_TEXTURE_2D); sceGuColor(0xff3050e0u); place(3.5f, 0.05f, -5, 0.25f, 0.18f, 0.25f, 0); sceGumDrawArray(GU_TRIANGLES, lit, 8 * 16 * 6, 0, g_ball); sceGuEnable(GU_TEXTURE_2D); sceGuColor(0xffffffffu);

    // The character, bent by its bones.
    ScePspFMatrix4 bones[2]; for (int b = 0; b < 2; ++b) { gumLoadIdentity(&bones[b]); }
    ScePspFVector3 bend = { 0, 0, sinf(time) * 0.15f }; gumRotateXYZ(&bones[1], &bend); for (int b = 0; b < 2; ++b) sceGuBoneMatrix(b, &bones[b]);
    useTexture(g_cloth); place(1, groundHeight(1, 3.2f), 3.2f, 1, 1, 1, 0.6f);
    sceGumDrawArray(GU_TRIANGLES, GU_WEIGHTS(2) | GU_WEIGHT_32BITF | GU_TEXTURE_32BITF | GU_COLOR_8888 | GU_NORMAL_32BITF | GU_VERTEX_32BITF | GU_INDEX_16BIT | GU_TRANSFORM_3D, 8 * 16 * 6, g_bodyIndices, g_body);
    sceGuDisable(GU_LIGHTING);

    // Water: see-through, after everything solid.
    sceGuEnable(GU_BLEND); sceGuBlendFunc(GU_ADD, GU_SRC_ALPHA, GU_ONE_MINUS_SRC_ALPHA, 0, 0); sceGuDepthMask(GU_TRUE); useTexture(g_waves); sceGuTexOffset(time * 0.02f, 0); place(0, 0, -20, 1, 1, 1, 0);
    for (int j = 0; j < kGrid; ++j) sceGumDrawArray(GU_TRIANGLE_STRIP, GU_TEXTURE_32BITF | GU_COLOR_8888 | GU_VERTEX_32BITF | GU_TRANSFORM_3D, (kGrid + 1) * 2, 0, g_water[j]);
    sceGuDepthMask(GU_FALSE); sceGuTexOffset(0, 0);

    // The display on top.
    sceGuDisable(GU_DEPTH_TEST); sceGuDisable(GU_CULL_FACE); sceGuDisable(GU_TEXTURE_2D);
    circle(412, 40, 32, 0xa0202020u); circle(412, 40, 3, 0xffffffffu); bar(8, 218, 5, 46, 0xe0ffffffu); bar(436, 156, 36, 108, 0x90202020u); for (int i = 0; i < 12; ++i) bar(462, 170 + i * 6, 6, 4, 0xffffffffu); bar(440, 88, 4, 40, 0xff3040e0u);
    sceGuEnable(GU_TEXTURE_2D); sceGuEnable(GU_DEPTH_TEST); sceGuDisable(GU_BLEND);

    sceGuFinish(); sceGuSync(GU_SYNC_FINISH, GU_SYNC_WHAT_DONE); sceDisplayWaitVblankStart(); sceGuSwapBuffers();
  }
}
