#!/bin/sh
# Runs the tests on a Linux machine without a phone: Mesa draws the "game", any Vulkan ray query device (lavapipe works) traces it.
# usage: tests/run_desktop.sh BUILD_DIR OUT_DIR [FRAMES]
set -e
build=$1 out=$2 frames=${3:-40}
mkdir -p "$out"
export EGL_PLATFORM=${EGL_PLATFORM:-surfaceless}
printf 'rtx.resolutionScale = 1.0\nmobile.syncPresent = True\n%b' "$EXTRA_CONF" > "$out/remix_mobile.conf"
[ -n "$SKIP_API" ] || "$build/api_test" "$out/api.ppm"
# A second window in the same program, Android's own or a web view, must not change the picture. The demo checks that nothing leaks the other way.
for name in RenderThread WebThread; do
  REMIX_MOBILE_CONF="$out/remix_mobile.conf" LD_PRELOAD="$build/libRemixPlusMobilePreload.so" "$build/gles_demo" mvp 12 "$out/one-window.ppm"
  REMIX_DEMO_WINDOW=$name REMIX_MOBILE_CONF="$out/remix_mobile.conf" LD_PRELOAD="$build/libRemixPlusMobilePreload.so" "$build/gles_demo" mvp 12 "$out/two-windows.ppm"
  cmp "$out/one-window.ppm" "$out/two-windows.ppm" && echo "second window ($name): same picture"
done
for scene in ${SCENES:-unity ubo mvp}; do
  "$build/gles_demo" $scene "$frames" "$out/$scene-raster.ppm"
  REMIX_MOBILE_CONF="$out/remix_mobile.conf" LD_PRELOAD="$build/libRemixPlusMobilePreload.so" "$build/gles_demo" $scene "$frames" "$out/$scene-traced.ppm"
done
# The same scene stored left-handed. The sun then shines from the other side, so only missing surfaces count: they show as black or sky.
for side in "" 1; do
  REMIX_DEMO_HAND=1 REMIX_DEMO_MIRRORED=$side REMIX_MOBILE_CONF="$out/remix_mobile.conf" LD_PRELOAD="$build/libRemixPlusMobilePreload.so" "$build/gles_demo" mvp 12 "$out/handed$side.ppm"
done
python3 - "$out/handed.ppm" "$out/handed1.ppm" <<'PY'
import sys
def read(name):
    data = open(name, 'rb').read(); head = data.split(b'\n', 3); return head[3] if head[0] == b'P6' and len(head) > 3 else data
a, b = read(sys.argv[1]), read(sys.argv[2]); n = min(len(a), len(b)) // 3
wrong = sum(1 for i in range(0, n * 3, 3) if max(a[i:i + 3]) > 40 and max(b[i:i + 3]) < 12)
print(f'left-handed world: {100 * wrong / n:.2f}% of the picture went black'); sys.exit(wrong > n * 0.01)
PY
