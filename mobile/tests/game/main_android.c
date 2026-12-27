// The Android app around the game. The left half of the screen walks, the right half looks around. A touch on the name of the graphics
// interface at the top right chooses the other one for the next start.
#include "game.h"

#include <android/log.h>
#include <android_native_app_glue.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define LOG(...) __android_log_print(ANDROID_LOG_INFO, "ShellBeach", __VA_ARGS__)

static const Renderer* g_renderer;
static int g_running, g_walkId = -1, g_lookId = -1;
static float g_walkX, g_walkY, g_lookX, g_nowX, g_nowY, g_turn;
static Input g_input;
static char g_choice[512];

static void choose(const char* name) {
  FILE* const f = fopen(g_choice, "w");
  if (f) {
    fputs(name, f);
    fclose(f);
  }
}

static void command(struct android_app* app, int32_t what) {
  if (what == APP_CMD_INIT_WINDOW && app->window && !g_running) {
    g_running = g_renderer->start(app->window);
    if (!g_running && g_renderer == &kVulkan) {
      LOG("Vulkan does not work here, so OpenGL ES has to");
      g_renderer = &kGles;
      g_running = g_renderer->start(app->window);
    }
    LOG("%s %s", g_renderer->name, g_running ? "runs" : "does not run");
  } else if (what == APP_CMD_TERM_WINDOW) {
    // Coming back from the background starts anew, which keeps this simple.
    g_renderer->stop();
    _exit(0);
  }
}

static int32_t input(struct android_app* app, AInputEvent* event) {
  if (AInputEvent_getType(event) != AINPUT_EVENT_TYPE_MOTION || !app->window) {
    return 0;
  }
  const float w = (float)ANativeWindow_getWidth(app->window), h = (float)ANativeWindow_getHeight(app->window);
  const int32_t action = AMotionEvent_getAction(event), kind = action & AMOTION_EVENT_ACTION_MASK;
  const size_t index = (size_t)(action & AMOTION_EVENT_ACTION_POINTER_INDEX_MASK) >> AMOTION_EVENT_ACTION_POINTER_INDEX_SHIFT;
  const int32_t id = AMotionEvent_getPointerId(event, index);
  const float x = AMotionEvent_getX(event, index) / w, y = AMotionEvent_getY(event, index) / h;
  if (kind == AMOTION_EVENT_ACTION_DOWN || kind == AMOTION_EVENT_ACTION_POINTER_DOWN) {
    if (x > 0.8f && y < 0.14f) {
      choose(g_renderer == &kVulkan ? "OPENGL" : "VULKAN");
      LOG("the next start uses %s", g_renderer == &kVulkan ? "OPENGL" : "VULKAN");
      ANativeActivity_finish(app->activity);
      return 1;
    }
    g_input.start = 1;
    if (x < 0.5f && g_walkId < 0) {
      g_walkId = id; g_walkX = g_nowX = x; g_walkY = g_nowY = y;
    } else if (g_lookId < 0) {
      g_lookId = id; g_lookX = x;
    }
  } else if (kind == AMOTION_EVENT_ACTION_MOVE) {
    for (size_t i = 0; i < AMotionEvent_getPointerCount(event); ++i) {
      const int32_t which = AMotionEvent_getPointerId(event, i);
      if (which == g_walkId) {
        g_nowX = AMotionEvent_getX(event, i) / w; g_nowY = AMotionEvent_getY(event, i) / h;
      } else if (which == g_lookId) {
        g_turn += (AMotionEvent_getX(event, i) / w - g_lookX) * 40;
        g_lookX = AMotionEvent_getX(event, i) / w;
      }
    }
  } else if (kind == AMOTION_EVENT_ACTION_UP || kind == AMOTION_EVENT_ACTION_CANCEL || kind == AMOTION_EVENT_ACTION_POINTER_UP) {
    if (id == g_walkId || kind != AMOTION_EVENT_ACTION_POINTER_UP) {
      g_walkId = -1;
    }
    if (id == g_lookId || kind != AMOTION_EVENT_ACTION_POINTER_UP) {
      g_lookId = -1;
    }
  }
  return 1;
}

static float limit(float x) {
  return x < -1 ? -1 : x > 1 ? 1 : x;
}

void android_main(struct android_app* app) {
  static Scene scene;
  char name[16] = "VULKAN";
  snprintf(g_choice, sizeof(g_choice), "%s/graphics.txt", app->activity->externalDataPath ? app->activity->externalDataPath : app->activity->internalDataPath);
  FILE* const f = fopen(g_choice, "r");
  if (f) {
    if (fscanf(f, "%15s", name) != 1) {
      name[0] = 0;
    }
    fclose(f);
  }
  g_renderer = strcmp(name, "OPENGL") ? &kVulkan : &kGles;
  app->onAppCmd = command;
  app->onInputEvent = input;
  struct timespec last;
  clock_gettime(CLOCK_MONOTONIC, &last);
  for (int frames = 0;;) {
    struct android_poll_source* source;
    while (ALooper_pollOnce(g_running ? 0 : -1, NULL, NULL, (void**)&source) >= 0) {
      if (source) {
        source->process(app, source);
      }
      if (app->destroyRequested) {
        _exit(0);
      }
    }
    if (!g_running) {
      continue;
    }
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    const float seconds = (float)(now.tv_sec - last.tv_sec) + (float)(now.tv_nsec - last.tv_nsec) * 1e-9f;
    last = now;
    g_input.moveX = g_walkId < 0 ? 0 : limit((g_nowX - g_walkX) * 9); g_input.moveY = g_walkId < 0 ? 0 : limit((g_walkY - g_nowY) * 5);
    g_input.turn = limit(g_turn);
    g_turn *= 0.6f;
    gameStep(&g_input, seconds);
    g_input.start = 0;
    int w = 1, h = 1;
    g_renderer->size(&w, &h);
    gameScene(&scene, g_renderer->name, (float)w / (float)h);
    g_renderer->frame(&scene);
    if (++frames % 300 == 0) {
      LOG("%d frames with %s, the last one in %.1f ms", frames, g_renderer->name, (double)seconds * 1000);
    }
  }
}
