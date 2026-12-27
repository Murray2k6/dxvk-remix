#include "game.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#define PI 3.14159265f
enum { kShells = 14, kRocks = 5 };

static struct { float x, z, heading, view, walk, time, hurt, message; int score, best, lives, playing; struct { float x, z; int taken; } shells[kShells]; struct { float x, z, dx, dz, roll; } rocks[kRocks]; uint32_t seed; } g = { .z = 4, .lives = 3, .seed = 7 };

static float random01(void) {
  g.seed = g.seed * 1103515245u + 12345u;
  return (float)(g.seed >> 16 & 0x7fff) / 32767.0f;
}

static float height(float x, float z) {
  return 0.35f * sinf(x * 0.35f) * cosf(z * 0.3f) + 0.11f * (z + 4);
}

// ---------------------------------------------------------------- shapes and pictures

static void put(Mesh* m, const float p[3], const float n[3], float u, float v) {
  Vertex* const x = &m->vertices[m->vertexCount++];
  memcpy(x->p, p, 12);
  memcpy(x->n, n, 12);
  x->uv[0] = u; x->uv[1] = v;
  memset(x->c, 255, 4);
}

static void quad(Mesh* m, uint32_t a, uint32_t b, uint32_t c, uint32_t d) {
  const uint16_t all[6] = { (uint16_t)a, (uint16_t)b, (uint16_t)c, (uint16_t)b, (uint16_t)d, (uint16_t)c };
  memcpy(m->indices + m->indexCount, all, sizeof(all));
  m->indexCount += 6;
}

void gameMeshes(Mesh out[kMeshes]) {
  for (int k = 0; k < kMeshes; ++k) {
    out[k] = (Mesh){ calloc(4096, sizeof(Vertex)), calloc(24576, sizeof(uint16_t)), 0, 0 };
  }
  for (int f = 0; f < 6; ++f) {
    const int axis = f / 2, u = (axis + 1) % 3, v = (axis + 2) % 3;
    const float side = f & 1 ? 1.0f : -1.0f;
    const uint32_t first = out[kBox].vertexCount;
    for (int k = 0; k < 4; ++k) {
      float p[3], n[3] = { 0 };
      p[axis] = side * 0.5f; p[u] = (k & 1 ? 0.5f : -0.5f) * side; p[v] = k & 2 ? 0.5f : -0.5f;
      n[axis] = side;
      put(&out[kBox], p, n, (float)(k & 1), (float)(k >> 1));
    }
    quad(&out[kBox], first, first + 1, first + 2, first + 3);
  }
  for (int j = 0; j <= 12; ++j) {
    for (int i = 0; i <= 20; ++i) {
      const float a = (float)j / 12 * PI, b = (float)i / 20 * 2 * PI, bump = 1 - 0.1f * (float)((i % 20 * 7 + j * 5) % 6) / 6;
      const float n[3] = { sinf(a) * sinf(b), cosf(a), sinf(a) * cosf(b) }, p[3] = { n[0] * bump, n[1] * bump, n[2] * bump };
      put(&out[kBall], p, n, (float)i / 5, (float)j / 4);
      if (j < 12 && i < 20) {
        const uint32_t at = (uint32_t)(j * 21 + i);
        quad(&out[kBall], at, at + 21, at + 1, at + 22);
      }
    }
  }
  for (int which = kGround; which <= kWater; ++which) {
    for (int j = 0; j <= 48; ++j) {
      for (int i = 0; i <= 48; ++i) {
        const float x = ((float)i / 48 - 0.5f) * (which == kWater ? 90 : 60), z = ((float)j / 48 - 0.5f) * (which == kWater ? 90 : 60);
        const float slope = 0.05f, dx = which == kWater ? 0 : (height(x + slope, z) - height(x - slope, z)) / (2 * slope), dz = which == kWater ? 0 : (height(x, z + slope) - height(x, z - slope)) / (2 * slope), length = sqrtf(dx * dx + dz * dz + 1);
        const float p[3] = { x, which == kWater ? 0 : height(x, z), z }, n[3] = { -dx / length, 1 / length, -dz / length };
        put(&out[which], p, n, x / 3, z / 3);
        if (j < 48 && i < 48) {
          const uint32_t at = (uint32_t)(j * 49 + i);
          quad(&out[which], at, at + 49, at + 1, at + 50);
        }
      }
    }
  }
}

void gameTexture(int which, uint8_t* rgba) {
  static const float base[kTextures][3] = { { 0.92f, 0.80f, 0.56f }, { 0.20f, 0.50f, 0.58f }, { 0.48f, 0.46f, 0.43f }, { 0.55f, 0.37f, 0.2f }, { 0.80f, 0.80f, 0.80f }, { 0.98f, 0.76f, 0.25f } };
  static const float grain[kTextures] = { 0.16f, 0.2f, 0.5f, 0.2f, 0.15f, 0.1f };
  uint32_t seed = 99u + (uint32_t)which;
  for (int y = 0; y < kTextureSize; ++y) {
    for (int x = 0; x < kTextureSize; ++x) {
      seed = seed * 1103515245u + 12345u;
      float k = 1 - grain[which] * (float)(seed >> 16 & 0x7fff) / 32767.0f;
      if (which == kWood && (x / 16) % 4 == 0) {
        k *= 0.7f;
      }
      if (which == kCloth && ((x / 16) ^ (y / 16)) & 1) {
        k *= 0.75f;
      }
      if (which == kWaves) {
        k *= 0.9f + 0.1f * sinf((float)y / kTextureSize * 8 * PI + 1.5f * sinf((float)x / kTextureSize * 4 * PI));
      }
      for (int c = 0; c < 3; ++c) {
        rgba[(y * kTextureSize + x) * 4 + c] = (uint8_t)(base[which][c] * k * 255);
      }
      rgba[(y * kTextureSize + x) * 4 + 3] = 255;
    }
  }
}

// ---------------------------------------------------------------- the rules

static void placeShells(void) {
  for (int i = 0; i < kShells; ++i) {
    g.shells[i].x = random01() * 24 - 12; g.shells[i].z = random01() * 14 - 1; g.shells[i].taken = 0;
  }
}

static void placeRocks(void) {
  for (int i = 0; i < kRocks; ++i) {
    const float a = random01() * 2 * PI;
    g.rocks[i].x = random01() * 20 - 10; g.rocks[i].z = random01() * 6 - 1; g.rocks[i].dx = sinf(a) * 1.6f; g.rocks[i].dz = cosf(a) * 1.6f; g.rocks[i].roll = 0;
  }
}

void gameStep(const Input* in, float seconds) {
  if (seconds > 0.1f) {
    seconds = 0.1f;
  }
  if (!g.time) {
    placeShells();
    placeRocks();
  }
  g.time += seconds;
  if (g.message > 0) {
    g.message -= seconds;
  }
  if (!g.playing) {
    g.view += seconds * 0.12f;                            // the camera goes around until somebody plays
    if (g.message < 2.5f && (in->start || in->moveX || in->moveY)) {
      g.playing = 1; g.score = 0; g.lives = 3; g.x = 0; g.z = 6; g.view = 0; g.hurt = 2;
      placeShells();
      placeRocks();
    }
  } else {
    g.view -= in->turn * seconds * 2.2f;
    const float length = sqrtf(in->moveX * in->moveX + in->moveY * in->moveY);
    if (length > 0.1f) {
      const float s = sinf(g.view), c = cosf(g.view), dx = c * in->moveX - s * in->moveY, dz = -s * in->moveX - c * in->moveY, speed = 4.2f * (length > 1 ? 1 / length : 1);
      g.x += dx * speed * seconds; g.z += dz * speed * seconds;
      g.heading = atan2f(dx, dz);
      g.walk += seconds * 9 * (length > 1 ? 1 : length);
      g.x = g.x < -14 ? -14 : g.x > 14 ? 14 : g.x; g.z = g.z < -2.5f ? -2.5f : g.z > 14 ? 14 : g.z;
    }
    int left = 0;
    for (int i = 0; i < kShells; ++i) {
      const float dx = g.shells[i].x - g.x, dz = g.shells[i].z - g.z;
      if (!g.shells[i].taken && dx * dx + dz * dz < 0.8f) {
        g.shells[i].taken = 1; ++g.score;
        g.best = g.score > g.best ? g.score : g.best;
      }
      left += !g.shells[i].taken;
    }
    if (!left) {
      placeShells();
    }
  }
  g.hurt = g.hurt > seconds ? g.hurt - seconds : 0;
  for (int i = 0; i < kRocks; ++i) {
    g.rocks[i].x += g.rocks[i].dx * seconds; g.rocks[i].z += g.rocks[i].dz * seconds; g.rocks[i].roll += seconds * 2.2f;
    if (fabsf(g.rocks[i].x) > 13) {
      g.rocks[i].dx = -copysignf(g.rocks[i].dx, g.rocks[i].x);
    }
    if (g.rocks[i].z < -2 || g.rocks[i].z > 13) {
      g.rocks[i].dz = copysignf(g.rocks[i].dz, g.rocks[i].z < 0 ? 1.0f : -1.0f);
    }
    const float dx = g.rocks[i].x - g.x, dz = g.rocks[i].z - g.z;
    if (g.playing && !g.hurt && dx * dx + dz * dz < 1.2f) {
      g.hurt = 2;
      if (!--g.lives) {
        g.playing = 0; g.message = 4;
      }
    }
  }
}

// ---------------------------------------------------------------- what it looks like

static void multiply(const float* a, const float* b, float* out) {
  float r[16];
  for (int c = 0; c < 4; ++c) {
    for (int y = 0; y < 4; ++y) {
      r[c * 4 + y] = a[y] * b[c * 4] + a[4 + y] * b[c * 4 + 1] + a[8 + y] * b[c * 4 + 2] + a[12 + y] * b[c * 4 + 3];
    }
  }
  memcpy(out, r, sizeof(r));
}

static void draw(Scene* s, int mesh, int texture, const float* parent, float x, float y, float z, float turnY, float turnX, float sx, float sy, float sz, float r, float green, float b, float a) {
  if (s->drawCount == kMaxDraws) {
    return;
  }
  Draw* const d = &s->draws[s->drawCount++];
  const float cy = cosf(turnY), ny = sinf(turnY), cx = cosf(turnX), nx = sinf(turnX);
  const float own[16] = { cy * sx, 0, -ny * sx, 0, ny * nx * sy, cx * sy, cy * nx * sy, 0, ny * cx * sz, -nx * sz, cy * cx * sz, 0, x, y, z, 1 };
  if (parent) {
    multiply(parent, own, d->world);
  } else {
    memcpy(d->world, own, sizeof(own));
  }
  d->mesh = mesh; d->texture = texture; d->color[0] = r; d->color[1] = green; d->color[2] = b; d->color[3] = a;
}

static void bar(Scene* s, float x, float y, float w, float h, float r, float green, float b, float a) {
  if (s->barCount < kMaxBars) {
    s->bars[s->barCount++] = (Bar){ x, y, x + w, y + h, { r, green, b, a } };
  }
}

static float text(Scene* s, const char* t, float x, float y, float size, float aspect) {
  static const char letters[] = "0123456789ABEGHKLMNOPSTUVRCYW:";
  static const uint16_t shapes[] = { 075557, 026227, 071747, 071717, 055711, 074717, 074757, 071111, 075757, 075717, 025755, 065656, 074647, 074557, 055755, 055655, 044447, 057755, 065555, 025552, 065644, 034216, 072222, 055557, 055552, 065655, 034443, 055222, 055775, 002020 };
  const float w = size / aspect;
  for (; *t; ++t, x += 4 * w) {
    const char* const at = strchr(letters, *t);
    for (int row = 0; at && row < 5; ++row) {
      for (int col = 0; col < 3; ++col) {
        if (shapes[at - letters] >> ((4 - row) * 3 + (2 - col)) & 1) {
          bar(s, x + (float)col * w, y + (float)row * size, w, size, 1, 1, 1, 0.95f);
        }
      }
    }
  }
  return x;
}

void gameScene(Scene* s, const char* api, float aspect) {
  s->drawCount = s->barCount = 0; s->time = g.time;
  const float back = g.playing ? 6.5f : 8.5f, up = g.playing ? 3.6f : 5, ground = height(g.x, g.z);
  const float cx = g.playing ? g.x : 0, cz = g.playing ? g.z : 3;
  s->eye[0] = cx + sinf(g.view) * back; s->eye[2] = cz + cosf(g.view) * back;
  const float below = height(s->eye[0], s->eye[2]) + 0.8f, wanted = (g.playing ? ground : 0.6f) + up;
  s->eye[1] = wanted > below ? wanted : below;
  s->at[0] = cx; s->at[1] = (g.playing ? ground : 0.4f) + 1; s->at[2] = cz;

  draw(s, kGround, kSand, NULL, 0, 0, 0, 0, 0, 1, 1, 1, 1, 1, 1, 1);
  static const float stones[7][5] = { { -7, 1, 1.8f, 1.1f, 0.4f }, { 8, 3, 1.3f, 0.9f, 1.2f }, { -10, 9, 2.2f, 1.6f, 2 }, { 5, 11, 1.5f, 1.2f, 0.7f }, { 2, -5, 1.1f, 0.7f, 0 }, { -3, -6, 0.9f, 0.8f, 1 }, { 12, 8, 1.7f, 2.1f, 2.4f } };
  for (int i = 0; i < 7; ++i) {
    draw(s, kBall, kStone, NULL, stones[i][0], height(stones[i][0], stones[i][1]) + 0.1f, stones[i][1], stones[i][4], 0, stones[i][2], stones[i][3], stones[i][2] * 0.8f, 1, 1, 1, 1);
  }
  static const float palms[4][2] = { { -9, 5 }, { 9.5f, 6 }, { -4, 12 }, { 11, 12 } };
  for (int i = 0; i < 4; ++i) {
    const float x = palms[i][0], z = palms[i][1], y = height(x, z);
    for (int k = 0; k < 5; ++k) {
      draw(s, kBox, kWood, NULL, x + 0.05f * (float)(k * k), y + 0.4f + 0.75f * (float)k, z, (float)k, 0, 0.36f - 0.04f * (float)k, 0.8f, 0.36f - 0.04f * (float)k, 1, 1, 1, 1);
    }
    for (int k = 0; k < 7; ++k) {
      const float a = (float)k * 2 * PI / 7 + (float)i, sway = 0.05f * sinf(g.time * 1.3f + (float)(k + i));
      draw(s, kBox, kCloth, NULL, x + 0.8f + sinf(a) * 0.95f, y + 3.75f, z + cosf(a) * 0.95f, a, 0.35f + sway, 0.5f, 0.05f, 2.1f, 0.28f, 0.6f, 0.22f, 1);
    }
  }
  // The house that the shells are for.
  const float hy = height(-1, 13);
  draw(s, kBox, kWood, NULL, -1, hy + 1, 14, 0, 0, 4, 2.4f, 2.6f, 1.2f, 1.1f, 1, 1);
  draw(s, kBox, kCloth, NULL, -1, hy + 2.6f, 13.2f, 0, 0.5f, 4.6f, 0.15f, 2.2f, 0.85f, 0.25f, 0.2f, 1);
  draw(s, kBox, kCloth, NULL, -1, hy + 2.6f, 14.9f, 0, -0.5f, 4.6f, 0.15f, 2.2f, 0.85f, 0.25f, 0.2f, 1);

  for (int i = 0; i < kShells; ++i) {
    if (!g.shells[i].taken) {
      draw(s, kBall, kGold, NULL, g.shells[i].x, height(g.shells[i].x, g.shells[i].z) + 0.45f + 0.08f * sinf(g.time * 3 + (float)i), g.shells[i].z, g.time * 2 + (float)i, 0.4f, 0.28f, 0.28f, 0.12f, 1, 1, 1, 1);
    }
  }
  for (int i = 0; i < kRocks; ++i) {
    draw(s, kBall, kStone, NULL, g.rocks[i].x, height(g.rocks[i].x, g.rocks[i].z) + 0.62f, g.rocks[i].z, atan2f(g.rocks[i].dx, g.rocks[i].dz), g.rocks[i].roll, 0.7f, 0.7f, 0.7f, 1, 0.55f, 0.45f, 1);
  }
  // After a hit it blinks. The protection at the start does not show, because at a low frame rate one would look for the character.
  if (g.playing && !(g.lives < 3 && g.hurt > 0 && (int)(g.hurt * 10) & 1)) {
    const float c = cosf(g.heading), n = sinf(g.heading), step = sinf(g.walk) * 0.7f, body[16] = { c, 0, -n, 0, 0, 1, 0, 0, n, 0, c, 0, g.x, ground, g.z, 1 };
    draw(s, kBox, kCloth, body, 0, 1.05f, 0, 0, 0, 0.55f, 0.7f, 0.32f, 0.2f, 0.45f, 0.95f, 1);
    draw(s, kBox, kCloth, body, 0, 1.62f, 0, 0, 0, 0.36f, 0.36f, 0.36f, 0.95f, 0.75f, 0.6f, 1);
    draw(s, kBox, kCloth, body, 0, 1.82f, 0.02f, 0, 0, 0.6f, 0.08f, 0.6f, 0.95f, 0.85f, 0.4f, 1);
    for (int k = -1; k <= 1; k += 2) {
      const float swing = step * (float)k, side = (float)k;
      draw(s, kBox, kCloth, body, side * 0.15f, 0.7f - 0.35f * cosf(swing), -0.35f * sinf(swing), 0, swing, 0.2f, 0.72f, 0.22f, 0.35f, 0.3f, 0.25f, 1);
      draw(s, kBox, kCloth, body, side * 0.37f, 1.35f - 0.3f * cosf(-swing), 0.3f * sinf(swing), 0, -swing, 0.16f, 0.62f, 0.18f, 0.95f, 0.75f, 0.6f, 1);
    }
  }
  // Water comes last, because it is see-through.
  draw(s, kWater, kWaves, NULL, 0, 0.02f + 0.06f * sinf(g.time * 0.7f), -10, 0, 0, 1, 1, 1, 1, 1, 1, 0.72f);

  const float unit = 0.011f;
  char digits[12] = { 0 };
  int n = 0, value = g.score;
  for (int k = 100; k; k /= 10) {
    digits[n++] = (char)('0' + value / k % 10);
  }
  bar(s, 0.02f, 0.035f, (4 * 11 + 3) * unit / aspect, 0.09f, 0, 0, 0, 0.45f);
  text(s, "SHELLS:", 0.03f, 0.052f, unit, aspect);
  text(s, digits, 0.03f + 31 * unit / aspect, 0.052f, unit, aspect);
  for (int i = 0; i < g.lives; ++i) {
    bar(s, 0.02f + (float)i * 0.05f / aspect, 0.145f, 0.04f / aspect, 0.04f, 0.9f, 0.15f, 0.15f, 0.9f);
  }
  bar(s, 0.985f - 28 * unit / aspect, 0.035f, 28 * unit / aspect, 0.09f, 0.1f, 0.3f, 0.6f, 0.6f);
  text(s, api, 0.995f - 27 * unit / aspect, 0.052f, unit, aspect);
#ifdef __PSP__
  const int buttons = 1;
#else
  const int buttons = 0;
#endif
  if (g.playing && !buttons) {
    bar(s, 0.05f, 0.62f, 0.3f / aspect, 0.3f, 1, 1, 1, 0.12f);
  } else if (!g.playing) {
    const char* const t = g.message > 0 ? "GAME OVER" : buttons ? "PRESS START" : "TOUCH TO START";
    text(s, t, 0.5f - (float)strlen(t) * 2 * 0.018f / aspect, 0.42f, 0.018f, aspect);
  }
}

void viewProjection(const Scene* s, float aspect, int depth01, float out[16]) {
  float back[3], right[3], up[3];
  for (int k = 0; k < 3; ++k) {
    back[k] = s->eye[k] - s->at[k];
  }
  const float length = sqrtf(back[0] * back[0] + back[1] * back[1] + back[2] * back[2]), flat = sqrtf(back[0] * back[0] + back[2] * back[2]);
  for (int k = 0; k < 3; ++k) {
    back[k] /= length;
  }
  right[0] = back[2] * length / flat; right[1] = 0; right[2] = -back[0] * length / flat;
  up[0] = back[1] * right[2]; up[1] = back[2] * right[0] - back[0] * right[2]; up[2] = -back[1] * right[0];
  const float* const e = s->eye;
  const float view[16] = { right[0], up[0], back[0], 0, right[1], up[1], back[1], 0, right[2], up[2], back[2], 0, -(right[0] * e[0] + right[2] * e[2]), -(up[0] * e[0] + up[1] * e[1] + up[2] * e[2]), -(back[0] * e[0] + back[1] * e[1] + back[2] * e[2]), 1 };
  const float zn = 0.2f, zf = 150, t = 1 / tanf(0.5f);
  const float projection[16] = { t / aspect, 0, 0, 0, 0, depth01 ? -t : t, 0, 0, 0, 0, depth01 ? zf / (zn - zf) : (zf + zn) / (zn - zf), -1, 0, 0, depth01 ? zn * zf / (zn - zf) : 2 * zn * zf / (zn - zf), 0 };
  multiply(projection, view, out);
}
