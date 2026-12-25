// Starts RemixTouch.java inside the game. Its bytecode travels in this library, so nothing has to be added to the game's APK.
#include "menu.h"
#if defined(__ANDROID__) || defined(REMIX_MOBILE_JNI_TEST)
#include <jni.h>
#include <dlfcn.h>
#include <atomic>
#include <cstdint>
#include <string>
#include <vector>

namespace rpm { void logf(const char* fmt, ...) __attribute__((format(printf, 1, 2))); }
namespace {
const unsigned char kDex[] = {
#include "RemixTouch.dex.inc"
};
std::atomic<JavaVM*> g_vm{ nullptr };

void JNICALL nativeTouch(JNIEnv*, jclass, jint action, jfloat x, jfloat y) { rpm_menu::touch(action, x, y); }
jboolean JNICALL nativeRegion(JNIEnv* env, jclass, jfloatArray out) { const rpm_menu::Region r = rpm_menu::region(); const jfloat v[4] = { r.x0, r.y0, r.x1, r.y1 }; env->SetFloatArrayRegion(out, 0, 4, v); return r.visible; }
void JNICALL nativeDisplay(JNIEnv*, jclass, jfloat dp, jfloat l, jfloat t, jfloat r, jfloat b) { rpm_menu::display({ dp, l, t, r, b }); }

jstring JNICALL nativeReport(JNIEnv* env, jclass) { return env->NewStringUTF(rpm_menu::report().c_str()); }

JavaVM* findVm() {
  if (g_vm) return g_vm;
  using Get = jint (*)(JavaVM**, jsize, jsize*);
  void* helper = dlopen("libnativehelper.so", RTLD_NOW); // public since Android 12
  auto get = reinterpret_cast<Get>(dlsym(helper ? helper : RTLD_DEFAULT, "JNI_GetCreatedJavaVMs"));
  JavaVM* vm = nullptr; jsize n = 0;
  return get && get(&vm, 1, &n) == JNI_OK && n > 0 ? vm : nullptr;
}

const char* startJava(JNIEnv* env) {
  jclass buffer = env->FindClass("java/nio/ByteBuffer"), loader = env->FindClass("java/lang/ClassLoader"), memory = buffer && loader ? env->FindClass("dalvik/system/InMemoryDexClassLoader") : nullptr;
  if (!memory) return "InMemoryDexClassLoader";
  jobject parent = env->CallStaticObjectMethod(loader, env->GetStaticMethodID(loader, "getSystemClassLoader", "()Ljava/lang/ClassLoader;")); if (env->ExceptionCheck()) return "system class loader";
  jobject bytes = env->NewDirectByteBuffer(const_cast<unsigned char*>(kDex), sizeof(kDex));
  jobject own = env->NewObject(memory, env->GetMethodID(memory, "<init>", "(Ljava/nio/ByteBuffer;Ljava/lang/ClassLoader;)V"), bytes, parent); if (env->ExceptionCheck() || !own) return "loading the menu class";
  auto touch = static_cast<jclass>(env->CallObjectMethod(own, env->GetMethodID(loader, "loadClass", "(Ljava/lang/String;)Ljava/lang/Class;"), env->NewStringUTF("remixplus.mobile.RemixTouch"))); if (env->ExceptionCheck() || !touch) return "finding the menu class";
  const JNINativeMethod methods[] = { { const_cast<char*>("nativeTouch"), const_cast<char*>("(IFF)V"), reinterpret_cast<void*>(nativeTouch) }, { const_cast<char*>("nativeRegion"), const_cast<char*>("([F)Z"), reinterpret_cast<void*>(nativeRegion) }, { const_cast<char*>("nativeDisplay"), const_cast<char*>("(FFFFF)V"), reinterpret_cast<void*>(nativeDisplay) },
    { const_cast<char*>("nativeReport"), const_cast<char*>("()Ljava/lang/String;"), reinterpret_cast<void*>(nativeReport) } };
  if (env->RegisterNatives(touch, methods, 4) != JNI_OK) return "native methods";
  env->CallStaticVoidMethod(touch, env->GetStaticMethodID(touch, "start", "()V")); if (env->ExceptionCheck()) return "starting";
  env->NewGlobalRef(touch); // stays loaded with the library
  return nullptr;
}
} // namespace

extern "C" __attribute__((visibility("default"))) jint JNICALL JNI_OnLoad(JavaVM* vm, void*) { g_vm = vm; return JNI_VERSION_1_6; } // only when the game loads the library itself

// Runs fn with this thread known to Java. Returns what failed, or null.
template <typename F> static const char* withJava(F&& fn) {
  JavaVM* vm = findVm(); if (!vm) return "finding the Java VM (it needs Android 12)";
  void* raw = nullptr; const bool attach = vm->GetEnv(&raw, JNI_VERSION_1_6) == JNI_EDETACHED;
#ifdef __ANDROID__
  if (attach) { JNIEnv* e = nullptr; if (vm->AttachCurrentThread(&e, nullptr) != JNI_OK) return "attaching the thread"; raw = e; }
#else
  if (attach && vm->AttachCurrentThread(&raw, nullptr) != JNI_OK) return "attaching the thread";
#endif
  auto* env = static_cast<JNIEnv*>(raw); if (!env) return "the Java environment";
  const char* failed = "local frame";
  if (env->PushLocalFrame(24) == JNI_OK) { failed = fn(env); if (env->ExceptionCheck()) { env->ExceptionDescribe(); env->ExceptionClear(); if (!failed) failed = "a Java call"; } env->PopLocalFrame(nullptr); }
  if (attach) vm->DetachCurrentThread();
  return failed;
}

static jobject application(JNIEnv* env) {
  jclass thread = env->FindClass("android/app/ActivityThread"); if (!thread) return nullptr; jmethodID current = env->GetStaticMethodID(thread, "currentApplication", "()Landroid/app/Application;"); return current ? env->CallStaticObjectMethod(thread, current) : nullptr;
}
static std::string text(JNIEnv* env, jobject s) { if (!s) return ""; const char* c = env->GetStringUTFChars(static_cast<jstring>(s), nullptr); std::string out = c ? c : ""; if (c) env->ReleaseStringUTFChars(static_cast<jstring>(s), c); return out; }

namespace rpm_menu {
void startTouch() {
  static std::atomic<bool> done{ false }; if (done.exchange(true)) return; // the game and Android's windows both get here
  if (const char* failed = withJava(startJava)) rpm::logf("the menu gets no touches: %s failed", failed);
}

std::vector<std::string> sharedFolders() {
  std::vector<std::string> out;
  const char* failed = withJava([&](JNIEnv* env) -> const char* {
    jobject app = application(env); if (!app) return "finding the game's context"; jclass context = env->GetObjectClass(app); jclass file = env->FindClass("java/io/File"); if (!file) return "File"; jmethodID path = env->GetMethodID(file, "getAbsolutePath", "()Ljava/lang/String;");
    auto media = static_cast<jobjectArray>(env->CallObjectMethod(app, env->GetMethodID(context, "getExternalMediaDirs", "()[Ljava/io/File;"))); if (env->ExceptionCheck()) return "the media folder";
    if (media && env->GetArrayLength(media) > 0) if (jobject f = env->GetObjectArrayElement(media, 0)) out.push_back(text(env, env->CallObjectMethod(f, path)));
    jobject f = env->CallObjectMethod(app, env->GetMethodID(context, "getExternalFilesDir", "(Ljava/lang/String;)Ljava/io/File;"), static_cast<jobject>(nullptr)); if (env->ExceptionCheck()) return "the files folder"; if (f) out.push_back(text(env, env->CallObjectMethod(f, path)));
    return nullptr;
  });
  if (failed) rpm::logf("the folder for captures and mods: %s failed", failed);
  return out;
}

bool copyText(const std::string& s) {
  return !withJava([&](JNIEnv* env) -> const char* {
    jobject app = application(env); if (!app) return "finding the game's context";
    jobject board = env->CallObjectMethod(app, env->GetMethodID(env->GetObjectClass(app), "getSystemService", "(Ljava/lang/String;)Ljava/lang/Object;"), env->NewStringUTF("clipboard")); if (env->ExceptionCheck() || !board) return "the clipboard";
    jclass clip = env->FindClass("android/content/ClipData"); if (!clip) return "ClipData"; jobject data = env->CallStaticObjectMethod(clip, env->GetStaticMethodID(clip, "newPlainText", "(Ljava/lang/CharSequence;Ljava/lang/CharSequence;)Landroid/content/ClipData;"), env->NewStringUTF("Remix"), env->NewStringUTF(s.c_str())); if (env->ExceptionCheck()) return "ClipData";
    env->CallVoidMethod(board, env->GetMethodID(env->GetObjectClass(board), "setPrimaryClip", "(Landroid/content/ClipData;)V"), data); return env->ExceptionCheck() ? "copying" : nullptr;
  });
}
} // namespace rpm_menu
#else
namespace rpm_menu { void startTouch() {} std::vector<std::string> sharedFolders() { return {}; } bool copyText(const std::string&) { return false; } }
#endif
