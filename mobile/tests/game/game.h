// Shell Beach, a small game for trying Remix Plus Mobile: walk along the beach, pick up shells, stay away from the rolling rocks.
// game.c knows the rules and says what to draw. draw_vulkan.c and draw_gles.c draw it, and main_android.c brings the touches.
#pragma once
#include <stddef.h>
#include <stdint.h>

enum { kBox, kBall, kGround, kWater, kMeshes };
enum { kSand, kWaves, kStone, kWood, kCloth, kGold, kTextures };
enum { kTextureSize = 128, kMaxDraws = 256, kMaxBars = 512 };

typedef struct { float p[3], n[3], uv[2]; uint8_t c[4]; } Vertex;
typedef struct { Vertex* vertices; uint16_t* indices; uint32_t vertexCount, indexCount; } Mesh;
typedef struct { int mesh, texture; float world[16], color[4]; } Draw;                          // an alpha below 1 is see-through
typedef struct { float x0, y0, x1, y1, color[4]; } Bar;                                          // of the display, 0..1 across the screen from the top left
typedef struct { float eye[3], at[3], time; Draw draws[kMaxDraws]; int drawCount; Bar bars[kMaxBars]; int barCount; } Scene;
typedef struct { float moveX, moveY, turn; int start; } Input;                                    // -1..1, moveY forwards

void gameMeshes(Mesh out[kMeshes]);
void gameTexture(int which, uint8_t* rgba);
void gameStep(const Input* input, float seconds);
void gameScene(Scene* out, const char* api, float aspect);

// Column first. depth01: depths from 0 to 1 and y down, as Vulkan has them.
void viewProjection(const Scene* scene, float aspect, int depth01, float out[16]);

// Both renderers have these. window is an ANativeWindow, or null without a screen. Returns 0 when it does not work.
typedef struct { const char* name; int (*start)(void* window); void (*frame)(const Scene* scene); void (*stop)(void); void (*size)(int* width, int* height); int (*shot)(const char* path); } Renderer;
extern const Renderer kVulkan, kGles;
