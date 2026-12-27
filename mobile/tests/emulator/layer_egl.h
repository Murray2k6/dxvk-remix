/* Put in front of gles_demo.c. Calls to EGL go to the wrapper, as Android's layer loader would send them. Calls to OpenGL go to the ARM version
 * of libGLESv2.so like those of any game, so only what the wrapper catches by itself reaches it. */
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <pthread.h>
static inline void* layered(const char* name) {
  static void* (*get)(const char*, void*); static int tried;
  if (!tried) {
    tried = 1; void* lib = getenv("REMIX") ? dlopen("/data/local/tmp/tr/libRemixPlusMobile.so", RTLD_NOW) : NULL; if (getenv("REMIX") && !lib) printf("%s\n", dlerror());
    if (lib) { ((void (*)(void*, void*))dlsym(lib, "AndroidGLESLayer_Initialize"))(NULL, NULL); get = (void* (*)(const char*, void*))dlsym(lib, "AndroidGLESLayer_GetProcAddress"); }
  }
  void* real = dlsym(dlopen("libEGL.so", RTLD_NOW), name); return get ? get(name, real) : real;
}
#define eglMakeCurrent(...) ((__typeof__(&eglMakeCurrent))layered("eglMakeCurrent"))(__VA_ARGS__)
#define eglCreateContext(...) ((__typeof__(&eglCreateContext))layered("eglCreateContext"))(__VA_ARGS__)
#define eglDestroyContext(...) ((__typeof__(&eglDestroyContext))layered("eglDestroyContext"))(__VA_ARGS__)
#define eglSwapBuffers(...) ((__typeof__(&eglSwapBuffers))layered("eglSwapBuffers"))(__VA_ARGS__)
