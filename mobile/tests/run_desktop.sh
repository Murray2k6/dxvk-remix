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
# Without waiting for the GPU, as in a real game. The game must go on drawing while the shaders are built and the first frame is traced:
# Android closes a game that does not react for five seconds.
sed 's/syncPresent = True/syncPresent = False/' "$out/remix_mobile.conf" > "$out/paced.conf"
REMIX_DEMO_PACE=40 REMIX_MOBILE_CONF="$out/paced.conf" LD_PRELOAD="$build/libRemixPlusMobilePreload.so" "$build/gles_demo" unity 150 "$out/paced.ppm" | tee "$out/paced.txt"
awk '/longest frame/ { found = 1; if ($3 > 1500) slow = 1 } END { if (!found || slow) { print "the game was kept from drawing for too long"; exit 1 } }' "$out/paced.txt"
if cmp -s "$out/paced.ppm" "$out/unity-raster.ppm"; then echo "nothing was traced without waiting"; exit 1; fi
# Every box has a texture that arrives in another way, or a shader that flips, turns or seems to cut it. Each must keep its hue, and the
# bright and dark corners must stay where the game's own picture has them.
"$build/shader_reader_test"
rm -rf "$out/usd"; mkdir -p "$out/usd"; "$build/usd_test" "$(cd "$(dirname "$0")/usd" && pwd)" "$(cd "$out/usd" && pwd)"
"$build/gles_demo" textures 24 "$out/textures-raster.ppm"
REMIX_MOBILE_CONF="$out/remix_mobile.conf" LD_PRELOAD="$build/libRemixPlusMobilePreload.so" "$build/gles_demo" textures 24 "$out/textures-traced.ppm"
python3 - "$out/textures-raster.ppm" "$out/textures-traced.ppm" <<'PY'
import colorsys, math, sys
def read(name):
    data = open(name, 'rb').read(); return data[len(data) - 640 * 360 * 3:]
a, b = read(sys.argv[1]), read(sys.argv[2]); bad = []
def pixel(d, x, y): return tuple(d[(y * 640 + x) * 3 + k] / 255 for k in range(3))
boxes = ('array, layer attribute', 'array, layer in the coordinates', 'ES 3.1 vertex format, turned', 'changes every frame, upside down', 'drawn by the game', 'no mips yet, only looks like a cutout', 'copied from the screen')
for name, x0 in zip(boxes, (98, 164, 228, 292, 356, 420, 485)):
    hue = steps = same = 0; seen = 0
    for y in range(182, 238):
        for x in range(x0, x0 + 58):
            p, q = pixel(a, x, y), pixel(b, x, y); h, g = colorsys.rgb_to_hsv(*p), colorsys.rgb_to_hsv(*q)
            if h[1] < 0.6: continue                                  # the floor
            if h[2] > 0.8: seen += 1; off = abs(h[0] - g[0]); hue += min(off, 1 - off) > 0.08 or g[1] < 0.3
            for dx, dy in ((3, 0), (0, 3)):
                p2, q2 = pixel(a, x + dx, y + dy), pixel(b, x + dx, y + dy); h2 = colorsys.rgb_to_hsv(*p2)
                if h2[1] < 0.6 or abs(h2[0] - h[0]) > 0.05: continue
                want, got = math.log(max(p2) / max(p)), math.log((max(q2) + .004) / (max(q) + .004))
                if abs(want) > 0.35: steps += 1; same += want * got > 0
    if not seen or hue > seen * 0.1: bad.append(f'{name}: wrong color in {hue} of {seen} pixels')
    if not steps or same < steps * 0.8: bad.append(f'{name}: the corners are not where they belong, {same} of {steps} steps agree')
print('textures: all 7 keep their colors and corners' if not bad else 'textures WRONG\n' + '\n'.join(bad)); sys.exit(bool(bad))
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
