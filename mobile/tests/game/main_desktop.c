// Plays the game without a screen, by a fixed plan. usage: shell_beach FRAMES OUT.ppm
#include "game.h"

#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

int main(int argc, char** argv) {
  static Scene scene;
  const int frames = argc > 1 ? atoi(argv[1]) : 60;
  if (!kVulkan.start(NULL)) {
    return puts("no Vulkan"), 1;
  }
  int w, h;
  for (int i = 0; i < frames; ++i) {
    const Input in = { .moveX = i > 5 && i % 40 < 20 ? 0.5f : 0, .moveY = i > 5 ? 1 : 0, .turn = i > 5 ? 0.2f : 0, .start = i == 5 };
    gameStep(&in, 1.0f / 30);
    kVulkan.size(&w, &h);
    gameScene(&scene, kVulkan.name, (float)w / (float)h);
    kVulkan.frame(&scene);
  }
  const int saved = argc < 3 || kVulkan.shot(argv[2]);
  printf("%d frames, %d objects, %d bars\n", frames, scene.drawCount, scene.barCount);
  fflush(stdout);
  _exit(!saved);
}
