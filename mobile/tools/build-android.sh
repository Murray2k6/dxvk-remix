#!/bin/bash
# Builds libRemixPlusMobile.so for Android on Linux. Build-Android.ps1 does the same on Windows.
# usage: tools/build-android.sh [arm64-v8a] [armeabi-v7a] [x86_64]     without a name: the two that the app needs
# Writes dist/ABI/libRemixPlusMobile.so. CONFIG=RelWithDebInfo keeps the debug information.
# Needs the NDK (r26 or later) in ANDROID_NDK_HOME or in the SDK's folder, CMake, Ninja and Python 3.12 or later.
set -e
root=$(cd "$(dirname "$0")/.." && pwd)
[ $# -gt 0 ] || set -- arm64-v8a armeabi-v7a

sdk=${ANDROID_HOME:-$ANDROID_SDK_ROOT}
for d in "$sdk" "$HOME/Android/Sdk"; do [ -n "$d" ] && [ -d "$d" ] && { sdk=$d; break; }; done
ndk=${ANDROID_NDK_HOME:-$ANDROID_NDK_ROOT}
[ -n "$ndk" ] || ndk=$(ls -d "$sdk"/ndk/* 2> /dev/null | sort -V | tail -1)
[ -f "$ndk/build/cmake/android.toolchain.cmake" ] || { echo "NDK not found. Set ANDROID_NDK_HOME, or install it from the SDK Manager." >&2; exit 1; }
for tool in cmake ninja python3 git; do command -v $tool > /dev/null || { echo "$tool not found." >&2; exit 1; }; done

[ -f "$root/../submodules/numos/CMakeLists.txt" ] || git -C "$root" submodule update --init --depth 1 ../submodules/numos
slangc=$(python3 "$root/tools/get_slang.py" "$root/build")

for abi in "$@"; do
  cmake -S "$root" -B "$root/build/$abi" -G Ninja -DCMAKE_TOOLCHAIN_FILE="$ndk/build/cmake/android.toolchain.cmake" \
    -DANDROID_ABI="$abi" -DANDROID_PLATFORM=android-29 -DANDROID_STL=c++_static -DCMAKE_BUILD_TYPE="${CONFIG:-Release}" -DSLANGC="$slangc"
  cmake --build "$root/build/$abi" --target RemixPlusMobile
  mkdir -p "$root/dist/$abi"
  cp "$root/build/$abi/libRemixPlusMobile.so" "$root/dist/$abi/"
  echo "$root/dist/$abi/libRemixPlusMobile.so"
done
