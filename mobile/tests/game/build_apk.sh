#!/bin/bash
# Builds Shell Beach for Android. usage: tests/game/build_apk.sh KEYSTORE PASSWORD OUTPUT.apk [ABI...]     Without an ABI: all of them.
# Needs ANDROID_NDK_HOME, and ANDROID_JAR and the SDK's build-tools as app/build_apk.sh does.
set -e
key=$(readlink -f "$1"); password=$2; output=$(readlink -f "$3"); shift 3
[ $# -gt 0 ] || set -- arm64-v8a armeabi-v7a x86_64
cd "$(dirname "$0")"
bin=$(ls -d "$ANDROID_NDK_HOME"/toolchains/llvm/prebuilt/*/bin | head -1); glslc=$(ls "$ANDROID_NDK_HOME"/shader-tools/*/glslc | head -1); glue="$ANDROID_NDK_HOME/sources/android/native_app_glue"
t=$(mktemp -d); trap 'rm -rf "$t"' EXIT
for s in ../vulkan/scene.vert ../vulkan/scene.frag bars.vert ../vulkan/hud.frag; do n=$(basename $s); "$glslc" --target-env=vulkan1.0 -mfmt=num -o "$t/game_${n/hud/bars}.inc" $s; done
for abi in "$@"; do
  case $abi in arm64-v8a) target=aarch64-linux-android26;; armeabi-v7a) target=armv7a-linux-androideabi26;; *) target=x86_64-linux-android26;; esac
  mkdir -p "$t/apk/lib/$abi"
  "$bin/clang" --target=$target -O2 -Wall -Wextra -std=gnu11 -fPIC -shared -s -I"$t" -I"$glue" -Wl,-z,max-page-size=16384 -Wl,-soname,libshellbeach.so -u ANativeActivity_onCreate -o "$t/apk/lib/$abi/libshellbeach.so" \
    main_android.c game.c draw_vulkan.c draw_gles.c -Wno-unused-parameter "$glue/android_native_app_glue.c" -landroid -lvulkan -lEGL -lGLESv3 -llog -lm
done
aapt package -f -M AndroidManifest.xml -I "$ANDROID_JAR" -F "$t/raw.apk" -0 so "$t/apk" > /dev/null
zipalign -f -p 16384 "$t/raw.apk" "$t/aligned.apk" 2> /dev/null || zipalign -f -p 4 "$t/raw.apk" "$t/aligned.apk"
[ -f "$key" ] || keytool -genkeypair -keystore "$key" -storetype PKCS12 -storepass "$password" -alias game -keyalg EC -groupname secp256r1 -dname "CN=Shell Beach" -validity 10000
apksigner sign --ks "$key" --ks-pass "pass:$password" --out "$output" "$t/aligned.apk"; rm -f "$output.idsig"
apksigner verify --min-sdk-version 26 "$output"
echo "$output"
