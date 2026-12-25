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
# Every box has a texture that arrives in another way. Each must keep its hue.
"$build/gles_demo" textures 24 "$out/textures-raster.ppm"
REMIX_MOBILE_CONF="$out/remix_mobile.conf" LD_PRELOAD="$build/libRemixPlusMobilePreload.so" "$build/gles_demo" textures 24 "$out/textures-traced.ppm"
python3 - "$out/textures-raster.ppm" "$out/textures-traced.ppm" <<'PY'
import colorsys, sys
def read(name):
    data = open(name, 'rb').read(); return data[len(data) - 640 * 360 * 3:]
a, b = read(sys.argv[1]), read(sys.argv[2]); bad = []
for name, x, y in (('array, layer attribute, top', 126, 187), ('array, layer attribute, front', 125, 215), ('array, layer in the coordinates', 190, 215), ('ES 3.1 vertex format', 245, 215), ('changes every frame', 310, 215), ('drawn by the game', 380, 215), ('no mips yet', 440, 215), ('copied from the screen', 505, 215)):
    p, q = (tuple(d[(y * 640 + x) * 3 + k] / 255 for k in range(3)) for d in (a, b)); h, g = colorsys.rgb_to_hsv(*p), colorsys.rgb_to_hsv(*q); off = abs(h[0] - g[0]); off = min(off, 1 - off)
    if off > 0.06 or g[1] < 0.3: bad.append(f'{name}: {p} became {q}')
print('textures: all 8 keep their color' if not bad else 'textures WRONG\n' + '\n'.join(bad)); sys.exit(bool(bad))
PY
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
