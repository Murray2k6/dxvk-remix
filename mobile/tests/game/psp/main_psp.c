// Shell Beach on the PSP: the same rules and models as on Android, drawn with the PSP's own GPU library.
// Stick or direction pad: walk. L and R: look around. START or CROSS: begin.
#include "../game.h"

#include <pspctrl.h>
#include <pspdisplay.h>
#include <pspgu.h>
#include <pspgum.h>
#include <pspkernel.h>
#include <psppower.h>
#include <malloc.h>
#include <stdlib.h>
#include <string.h>

PSP_MODULE_INFO("Shell Beach", 0, 1, 0);
PSP_MAIN_THREAD_ATTR(THREAD_ATTR_USER | THREAD_ATTR_VFPU);
PSP_HEAP_SIZE_KB(-1024);

enum { kWidth = 480, kHeight = 272, kStride = 512, kFrameSize = kStride * kHeight * 4 };

// The order of the parts is fixed by the GPU.
typedef struct { float u, v, nx, ny, nz, x, y, z; } LitVertex;
typedef struct { unsigned color; short x, y, z, pad; } FlatVertex;

static unsigned __attribute__((aligned(16))) g_list[262144];
static struct { LitVertex* vertices; uint16_t* indices; int count; } g_meshes[kMeshes];
static uint8_t* g_textures[kTextures];

static int leave(int count, int reason, void* data) {
  (void)count; (void)reason; (void)data;
  sceKernelExitGame();
  return 0;
}

// Without this the HOME button's "quit" does nothing.
static int callbacks(SceSize size, void* data) {
  (void)size; (void)data;
  sceKernelRegisterExitCallback(sceKernelCreateCallback("exit", leave, NULL));
  sceKernelSleepThreadCB();
  return 0;
}

static unsigned pack(const float* c) {
  unsigned out = 0;
  for (int k = 0; k < 4; ++k) {
    out |= (unsigned)((c[k] < 0 ? 0 : c[k] > 1 ? 1 : c[k]) * 255) << (8 * k);
  }
  return out;
}

static void load(void) {
  Mesh meshes[kMeshes];
  gameMeshes(meshes);
  for (int m = 0; m < kMeshes; ++m) {
    LitVertex* const to = memalign(16, meshes[m].vertexCount * sizeof(LitVertex));
    for (uint32_t i = 0; i < meshes[m].vertexCount; ++i) {
      const Vertex* const v = &meshes[m].vertices[i];
      to[i] = (LitVertex){ v->uv[0], v->uv[1], v->n[0], v->n[1], v->n[2], v->p[0], v->p[1], v->p[2] };
    }
    g_meshes[m].vertices = to;
    g_meshes[m].indices = memalign(16, meshes[m].indexCount * 2);
    memcpy(g_meshes[m].indices, meshes[m].indices, meshes[m].indexCount * 2);
    g_meshes[m].count = (int)meshes[m].indexCount;
    free(meshes[m].vertices);
    free(meshes[m].indices);
  }
  for (int t = 0; t < kTextures; ++t) {
    g_textures[t] = memalign(16, kTextureSize * kTextureSize * 4);
    gameTexture(t, g_textures[t]);
  }
  sceKernelDcacheWritebackAll();
}

static void read(Input* in) {
  SceCtrlData pad;
  sceCtrlPeekBufferPositive(&pad, 1);
  memset(in, 0, sizeof(*in));
  const float x = ((float)pad.Lx - 127.5f) / 127.5f, y = (127.5f - (float)pad.Ly) / 127.5f;
  if (x * x + y * y > 0.08f) {
    in->moveX = x; in->moveY = y;
  }
  if (pad.Buttons & (PSP_CTRL_LEFT | PSP_CTRL_RIGHT | PSP_CTRL_UP | PSP_CTRL_DOWN)) {
    in->moveX = (float)(!!(pad.Buttons & PSP_CTRL_RIGHT) - !!(pad.Buttons & PSP_CTRL_LEFT));
    in->moveY = (float)(!!(pad.Buttons & PSP_CTRL_UP) - !!(pad.Buttons & PSP_CTRL_DOWN));
  }
  in->turn = (float)(!!(pad.Buttons & PSP_CTRL_RTRIGGER) - !!(pad.Buttons & PSP_CTRL_LTRIGGER));
  in->start = !!(pad.Buttons & (PSP_CTRL_START | PSP_CTRL_CROSS));
}

static void drawScene(const Scene* s) {
  sceGumMatrixMode(GU_PROJECTION);
  sceGumLoadIdentity();
  sceGumPerspective(57.2958f, 16.0f / 9.0f, 0.5f, 150);
  ScePspFVector3 eye = { s->eye[0], s->eye[1], s->eye[2] }, at = { s->at[0], s->at[1], s->at[2] }, up = { 0, 1, 0 };
  sceGumMatrixMode(GU_VIEW);
  sceGumLoadIdentity();
  sceGumLookAt(&eye, &at, &up);
  sceGumMatrixMode(GU_MODEL);

  sceGuEnable(GU_DEPTH_TEST);
  sceGuEnable(GU_CULL_FACE);
  sceGuEnable(GU_TEXTURE_2D);
  sceGuEnable(GU_LIGHTING);
  sceGuEnable(GU_LIGHT0);
  ScePspFVector3 light = { 0.42f, 0.78f, 0.46f };
  sceGuLight(0, GU_DIRECTIONAL, GU_DIFFUSE, &light);
  sceGuLightColor(0, GU_DIFFUSE, 0xffb2b2b2u);
  sceGuAmbient(0xff4c4c4cu);
  for (int i = 0; i < s->drawCount; ++i) {
    const Draw* const d = &s->draws[i];
    if (d->color[3] < 1) {
      sceGuEnable(GU_BLEND);
      sceGuDisable(GU_CULL_FACE);
      sceGuDepthMask(GU_TRUE);
    }
    sceGuTexMode(GU_PSM_8888, 0, 0, 0);
    sceGuTexImage(0, kTextureSize, kTextureSize, kTextureSize, g_textures[d->texture]);
    sceGuTexFunc(GU_TFX_MODULATE, GU_TCC_RGBA);
    sceGuTexFilter(GU_LINEAR, GU_LINEAR);
    sceGuTexWrap(GU_REPEAT, GU_REPEAT);
    sceGuColor(pack(d->color));
    ScePspFMatrix4 __attribute__((aligned(16))) world;
    memcpy(&world, d->world, sizeof(world));
    sceGumLoadMatrix(&world);
    sceGumDrawArray(GU_TRIANGLES, GU_TEXTURE_32BITF | GU_NORMAL_32BITF | GU_VERTEX_32BITF | GU_INDEX_16BIT | GU_TRANSFORM_3D, g_meshes[d->mesh].count, g_meshes[d->mesh].indices, g_meshes[d->mesh].vertices);
  }
  sceGuDepthMask(GU_FALSE);
  sceGuDisable(GU_LIGHTING);
}

static void drawDisplay(const Scene* s) {
  if (!s->barCount) {
    return;
  }
  FlatVertex* const v = sceGuGetMemory((int)(s->barCount * 2 * (int)sizeof(FlatVertex)));
  for (int i = 0; i < s->barCount; ++i) {
    const Bar* const b = &s->bars[i];
    const unsigned color = pack(b->color);
    v[i * 2] = (FlatVertex){ color, (short)(b->x0 * kWidth + 0.5f), (short)(b->y0 * kHeight + 0.5f), 0, 0 };
    v[i * 2 + 1] = (FlatVertex){ color, (short)(b->x1 * kWidth + 0.5f), (short)(b->y1 * kHeight + 0.5f), 0, 0 };
  }
  sceGuDisable(GU_DEPTH_TEST);
  sceGuDisable(GU_CULL_FACE);
  sceGuDisable(GU_TEXTURE_2D);
  sceGuEnable(GU_BLEND);
  sceGuDrawArray(GU_SPRITES, GU_COLOR_8888 | GU_VERTEX_16BIT | GU_TRANSFORM_2D, s->barCount * 2, 0, v);
  sceGuDisable(GU_BLEND);
}

int main(void) {
  static Scene scene;
  const int thread = sceKernelCreateThread("callbacks", callbacks, 0x11, 0xfa0, 0, NULL);
  if (thread >= 0) {
    sceKernelStartThread(thread, 0, NULL);
  }
  scePowerSetClockFrequency(333, 333, 166);
  sceCtrlSetSamplingCycle(0);
  sceCtrlSetSamplingMode(PSP_CTRL_MODE_ANALOG);
  load();

  sceGuInit();
  sceGuStart(GU_DIRECT, g_list);
  sceGuDrawBuffer(GU_PSM_8888, (void*)0, kStride);
  sceGuDispBuffer(kWidth, kHeight, (void*)kFrameSize, kStride);
  sceGuDepthBuffer((void*)(kFrameSize * 2), kStride);
  sceGuOffset(2048 - kWidth / 2, 2048 - kHeight / 2);
  sceGuViewport(2048, 2048, kWidth, kHeight);
  sceGuDepthRange(65535, 0);
  sceGuScissor(0, 0, kWidth, kHeight);
  sceGuEnable(GU_SCISSOR_TEST);
  sceGuDepthFunc(GU_GEQUAL);
  sceGuFrontFace(GU_CCW);
  sceGuShadeModel(GU_SMOOTH);
  sceGuBlendFunc(GU_ADD, GU_SRC_ALPHA, GU_ONE_MINUS_SRC_ALPHA, 0, 0);
  sceGuEnable(GU_CLIP_PLANES);
  sceGuFinish();
  sceGuSync(GU_SYNC_FINISH, GU_SYNC_WHAT_DONE);
  sceDisplayWaitVblankStart();
  sceGuDisplay(GU_TRUE);

  for (unsigned last = sceKernelGetSystemTimeLow();;) {
    Input input;
    read(&input);
    const unsigned now = sceKernelGetSystemTimeLow();
    gameStep(&input, (float)(now - last) * 1e-6f);
    last = now;
    gameScene(&scene, "PSP", 16.0f / 9.0f);

    sceGuStart(GU_DIRECT, g_list);
    sceGuClearColor(0xffebbf8cu);
    sceGuClearDepth(0);
    sceGuClear(GU_COLOR_BUFFER_BIT | GU_DEPTH_BUFFER_BIT);
    drawScene(&scene);
    drawDisplay(&scene);
    sceGuFinish();
    sceGuSync(GU_SYNC_FINISH, GU_SYNC_WHAT_DONE);
    sceDisplayWaitVblankStart();
    sceGuSwapBuffers();
  }
}
