#!/bin/sh
# Runs the tests on a Linux machine without a phone: Mesa draws the "game", any Vulkan ray query device (lavapipe works) traces it.
# usage: tests/run_desktop.sh BUILD_DIR OUT_DIR [FRAMES]
set -e
build=$1 out=$2 frames=${3:-40}
mkdir -p "$out"
export EGL_PLATFORM=${EGL_PLATFORM:-surfaceless}
printf 'rtx.resolutionScale = 1.0\nmobile.syncPresent = True\n%b' "$EXTRA_CONF" > "$out/remix_mobile.conf"
rm -f "$out"/remix_last_run "$out"/*/remix_last_run   # a run after trouble with the GPU starts smaller
[ -n "$SKIP_API" ] || "$build/api_test" "$out/api.ppm"
# A second window in the same program, Android's own or a web view, must not change the picture. The demo checks that nothing leaks the other way.
for name in RenderThread WebThread; do
  REMIX_MOBILE_CONF="$out/remix_mobile.conf" LD_PRELOAD="$build/libRemixPlusMobilePreload.so" "$build/gles_demo" mvp 12 "$out/one-window.ppm"
  REMIX_DEMO_WINDOW=$name REMIX_MOBILE_CONF="$out/remix_mobile.conf" LD_PRELOAD="$build/libRemixPlusMobilePreload.so" "$build/gles_demo" mvp 12 "$out/two-windows.ppm"
  # Two runs of the same program may differ by one step of a color.
  python3 -c 'import sys; a, b = (open(f, "rb").read() for f in sys.argv[1:]); sys.exit(len(a) != len(b) or max(abs(x - y) for x, y in zip(a, b)) > 2)' "$out/one-window.ppm" "$out/two-windows.ppm" || { echo "second window ($name): the picture changed"; exit 1; }
  echo "second window ($name): same picture"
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
# The GPU gives up twice: ray tracing comes back with nearly the same picture. When it never stops doing that, the game goes on without it.
lost() { REMIX_MOBILE_LOSE_GPU=$1 REMIX_MOBILE_CONF="$out/remix_mobile.conf" LD_PRELOAD="$build/libRemixPlusMobilePreload.so" "$build/gles_demo" textures 40 "$2" > "$out/lost.log" 2>&1 || { cat "$out/lost.log"; exit 1; }; grep -c "the GPU gave up" "$out/lost.log" || true; rm -f "$out/remix_last_run"; }
"$build/gles_demo" textures 40 "$out/lost-raster.ppm" > /dev/null 2>&1
got="$(lost 0 "$out/lost-0.ppm") $(lost 10,8 "$out/lost-2.ppm") $(lost 5,5,5,5 "$out/lost-4.ppm")"; [ "$got" = "0 2 4" ] || { echo "lost GPU WRONG: gave up $got times"; exit 1; }
python3 - "$out"/lost-0.ppm "$out"/lost-2.ppm "$out"/lost-4.ppm "$out"/lost-raster.ppm <<'PY'
import sys
a, b, c, d = (open(f, 'rb').read()[-640 * 360 * 3:] for f in sys.argv[1:])
def far(x, y): return sum(abs(p - q) for p, q in zip(x, y)) / len(x)
ok = far(a, b) < 3 and far(c, d) == 0 and far(a, d) > 3
print(f"lost GPU: back after two failures, error {far(a, b):.1f}; the game's own picture after four" if ok else f'lost GPU WRONG: {far(a, b):.2f} {far(c, d):.2f} {far(a, d):.2f}'); sys.exit(not ok)
PY
"$build/shader_reader_test"
# The Vulkan layer: what is not a game keeps Vulkan. A game with OpenGL ES gets there on every start, one without gets Vulkan on the third.
vk="$out/vulkan"; rm -rf "$vk"; mkdir -p "$vk"; cp "$build/libVkLayer_RemixPlus.so" "$vk/"
echo 'int unity;' | cc -shared -x c - -o "$vk/libunity.so"
echo '{"file_format_version":"1.1.2","layer":{"name":"VK_LAYER_remixplus_mobile","type":"GLOBAL","library_path":"./libVkLayer_RemixPlus.so","api_version":"1.3.0","implementation_version":"1","description":"Remix Plus Mobile"}}' > "$vk/layer.json"
vulkan() { VK_LAYER_PATH="$vk" VK_INSTANCE_LAYERS=VK_LAYER_remixplus_mobile REMIX_MOBILE_VULKAN_MARK="${mark-$vk/mark}" "$build/vulkan_layer_test" "$@" 2> "$vk/log"; }
vulkan
got=$(for i in 1 2 3 4; do vulkan Unity; done; rm "$vk/mark"; for i in 1 2 3 4; do vulkan PPSSPP; rm -f "$vk/mark"; done; mark=/nowhere/mark vulkan Unity
  LD_PRELOAD="$vk/libunity.so" vulkan "A name of its own"; rm "$vk/mark"; LD_PRELOAD="$vk/libunity.so" vulkan ANGLE)
[ "$(echo $got)" = "opengl opengl vulkan vulkan opengl opengl opengl opengl vulkan opengl vulkan" ] || { echo "vulkan layer WRONG: $(echo $got)"; exit 1; }
echo "vulkan layer: games go to OpenGL ES, those without it get Vulkan back"
# A game that draws with Vulkan, with Vulkan's own checker behind the wrapper: traced, its display on top, in every convention for depth and height.
cp "$build/libRemixPlusMobile.so" "$vk/"; printf 'rtx.resolutionScale = 1.0\nmobile.syncPresent = True\n%b' "$EXTRA_CONF" > "$vk/remix.conf"; sed 's/$/\nmobile.traceVulkan = True/' "$vk/remix.conf" > "$vk/keep.conf"
vkgame() { VK_LAYER_PATH="$vk:/usr/share/vulkan/explicit_layer.d" VK_INSTANCE_LAYERS="$layers" REMIX_MOBILE_VULKAN_MARK="$vk/mark" REMIX_MOBILE_CONF="${conf:-$vk/remix.conf}" LD_PRELOAD="${preload:-}" "$build/vulkan_demo" 20 "$vk/$1.ppm" "$vk/$1-shown.ppm" > "$vk/$1.log" 2>&1 || { cat "$vk/$1.log"; exit 1; }; if grep -q VUID "$vk/$1.log"; then grep -m 5 VUID "$vk/$1.log"; exit 1; fi; }
checker=$([ -n "$REMIX_MOBILE_VALIDATION" ] && echo :VK_LAYER_KHRONOS_validation || true)
layers=${checker#:} vkgame plain; layers=VK_LAYER_remixplus_mobile$checker; vkgame traced; REMIX_DEMO_REVERSED=1 vkgame reversed; REMIX_DEMO_FLIPPED=1 vkgame flipped; REMIX_MOBILE_SOFT=1 vkgame soft; for up in 1 2; do { sed "s/resolutionScale = .*/resolutionScale = 0.5/" "$vk/remix.conf"; echo; echo "mobile.upscaler = $up"; } > "$vk/up.conf"; conf="$vk/up.conf" vkgame up$up; done; conf="$vk/keep.conf" REMIX_DEMO_ENGINE=Unity vkgame kept
REMIX_DEMO_IMAGE=1 vkgame image; REMIX_DEMO_COMPUTE=1 vkgame bent; REMIX_DEMO_CHAIN=1 vkgame chain
# As in a PC emulator that translates the game: no loader puts the layer in, the calls are caught in the game itself.
(export REMIX_MOBILE_TRANSLATED=1 REMIX_TEST_VULKAN=1; preload="$build/libRemixPlusMobilePreload.so"; layers=${checker#:} vkgame caught
  # Some games are quicker than the wrapper. One that has its instance is still traced, and one that has its device plays without ray tracing.
  layers=${checker#:}; REMIX_TEST_VULKAN=instance vkgame late; REMIX_TEST_VULKAN=device vkgame missed); grep -q "calls to Vulkan caught" "$vk/caught.log"
python3 - "$vk" <<'PY'
import sys
def read(name): return open(f'{sys.argv[1]}/{name}.ppm', 'rb').read()[-640 * 360 * 3:]
def part(d, x0, y0, x1, y1): return b''.join(d[(y * 640 + x0) * 3:(y * 640 + x1) * 3] for y in range(y0, y1))
def far(a, b): return sum(abs(p - q) for p, q in zip(a, b)) / len(a)
plain, traced = read('plain'), read('traced'); bad = []
if far(part(plain, 0, 60, 640, 360), part(traced, 0, 60, 640, 360)) < 20: bad.append('nothing was traced')
if (d := far(plain, read('missed'))) > 1: bad.append(f'the game that was too quick differs by {d:.1f} from itself')
if far(part(plain, 20, 17, 200, 30), part(traced, 20, 17, 200, 30)) > 1: bad.append('the display is gone')
for name in ('reversed', 'flipped', 'soft', 'up1', 'up2', 'kept', 'image', 'chain', 'caught', 'late'):
    if (d := far(traced, read(name))) > (5 if name == 'up2' else 4): bad.append(f'{name} differs by {d:.1f}')   # GSR 2 is softer while the camera moves
if far(part(traced, 140, 60, 310, 100), part(read('bent'), 140, 60, 310, 100)) < 8: bad.append('the box that a compute shader bends is not bent')
if far(part(read('traced-shown'), 620, 100, 640, 260), part(traced, 620, 100, 640, 260)) < 5: bad.append('there is no menu button')
print('Vulkan game: traced in 12 ways, with its display and the menu' if not bad else 'Vulkan game WRONG: ' + ', '.join(bad)); sys.exit(bool(bad))
PY
"$build/particles_test"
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
# An emulator's picture: black bars around it, the game's display inside it, and every object with its own color. The settings come from games/.
for pixels in "" 1; do
if [ -n "$pixels" ]; then export REMIX_DEMO_PIXELS=1; fi
"$build/gles_demo" psp 24 "$out/streamed-raster.ppm"
REMIX_MOBILE_GAME=org.ppsspp.ppsspp.remixplus REMIX_MOBILE_CONF="$out/remix_mobile.conf" LD_PRELOAD="$build/libRemixPlusMobilePreload.so" "$build/gles_demo" psp 24 "$out/streamed-traced.ppm"
python3 - "$out/streamed-raster.ppm" "$out/streamed-traced.ppm" <<'PY'
import colorsys, sys
def read(name):
    data = open(name, 'rb').read(); return data[len(data) - 640 * 360 * 3:]
a, b = read(sys.argv[1]), read(sys.argv[2]); bad = []
def pixel(d, x, y): return tuple(d[(y * 640 + x) * 3 + k] for k in range(3))
def differ(x0, y0, x1, y1): return sum(max(abs(p - q) for p, q in zip(pixel(a, x, y), pixel(b, x, y))) > 24 for y in range(y0, y1) for x in range(x0, x1)) / ((x1 - x0) * (y1 - y0))
for name, box in (('left bar', (0, 0, 78, 360)), ('top bar', (0, 0, 640, 43)), ("the game's display", (94, 294, 188, 299))):
    if differ(*box) > 0.02: bad.append(f'{name} is not as the game drew it')
if differ(80, 45, 560, 285) < 0.2: bad.append('nothing was traced')
for name, hue in (('red', 0.0), ('blue', 0.63)):
    seen = same = 0
    for y in range(190, 262):
        for x in range(260, 420):
            h, g = (colorsys.rgb_to_hsv(*(v / 255 for v in pixel(d, x, y))) for d in (a, b))
            if h[1] < 0.8 or min(abs(h[0] - hue), 1 - abs(h[0] - hue)) > 0.05: continue
            seen += 1; off = abs(h[0] - g[0]); same += min(off, 1 - off) < 0.06 and g[1] > 0.4
    if not seen or same < seen * 0.9: bad.append(f'the {name} box: {same} of {seen} pixels are right')
print('emulator: bars, display and colors are right' if not bad else 'emulator WRONG\n' + '\n'.join(bad)); sys.exit(bool(bad))
PY
done; unset REMIX_DEMO_PIXELS
# A finger opens the menu and moves it by its top bar. After a restart it is there again, and the button takes it to the other side.
menu() { REMIX_DEMO_PACE=25 REMIX_DEMO_TOUCH="$1" REMIX_MOBILE_CONF="$out/menu.conf" LD_PRELOAD="$build/libRemixPlusMobilePreload.so" "$build/gles_demo" mvp 24 "$out/menu.ppm" > /dev/null 2>&1; got=$(grep menuButton "$out/menu.conf"); echo "menu: $got"; [ "$got" = "mobile.menuButton = $2" ]; }
printf "rtx.resolutionScale = 0.5\nmobile.menuButton = right, 0.38\n" > "$out/menu.conf"
menu "3 tap 0.985 0.4; 14 down 0.60 0.06; 15 move 0.55 0.07; 16 move 0.45 0.07; 17 move 0.40 0.07; 18 up 0.40 0.07" "right, 0.38, 0.57"
menu "3 tap 0.985 0.4; 14 down 0.6 0.8; 15 move 0.6 0.5; 16 up 0.6 0.5; 18 tap 0.575 0.08" "left, 0.38"
menu "3 tap 0.015 0.4; 14 down 0.10 0.06; 15 move 0.3 0.07; 16 move 0.60 0.07; 17 up 0.60 0.07" "right, 0.38"
# A block world that the game draws around a point near the player. Without the setting from games/, the ground is somewhere else.
"$build/gles_demo" blocks 24 "$out/blocks-raster.ppm"
white="rtx.fallbackLightDirection = -0.2, -1, 0.4\nrtx.fallbackLightRadiance = 1.6, 1.8, 2\nmobile.skyZenith = 0.20, 0.35, 0.65\nmobile.skyHorizon = 0.55, 0.62, 0.70\n"   # the colors tell the blocks apart
for on in "" "mobile.movingOrigin = False"; do
  printf "rtx.resolutionScale = 1\nmobile.syncPresent = True\nmobile.autoResolution = 0\n$white$on\n" > "$out/blocks.conf"
  REMIX_MOBILE_GAME=com.candyrufusgames.survivalcraft2trial.remixplus REMIX_MOBILE_CONF="$out/blocks.conf" LD_PRELOAD="$build/libRemixPlusMobilePreload.so" "$build/gles_demo" blocks 24 "$out/blocks-traced${on:+-off}.ppm"
done
# Each block of the sheet has a name of its own that stays the same, so one of them can be left out. This one is the dirt.
printf "rtx.resolutionScale = 1\nmobile.syncPresent = True\nmobile.autoResolution = 0\n${white}mobile.logDraws = True\nrtx.ignoreTextures = 0xCDF88086C6E015E5\n" > "$out/blocks.conf"
REMIX_MOBILE_GAME=com.candyrufusgames.survivalcraft2trial.remixplus REMIX_MOBILE_CONF="$out/blocks.conf" LD_PRELOAD="$build/libRemixPlusMobilePreload.so" "$build/gles_demo" blocks 40 "$out/blocks-traced-tag.ppm" 2> "$out/blocks.txt"
[ "$(grep -c 'of a sheet' "$out/blocks.txt")" = 3 ]
python3 - "$out/blocks-raster.ppm" "$out/blocks-traced.ppm" "$out/blocks-traced-off.ppm" "$out/blocks-traced-tag.ppm" <<'PY'
import sys
game, on, off, tag = (open(f, 'rb').read()[-640 * 360 * 3:] for f in sys.argv[1:])
grass = [i for i in range(0, len(game), 3) if game[i + 1] > 1.4 * max(game[i], game[i + 2]) and game[i + 1] > 60]
def share(d): return sum(d[i + 1] > 1.15 * d[i] for i in grass) / len(grass)
print(f'block world: {share(on):.0%} of the grass is where the game has it, {share(off):.0%} without the setting')
# The sails are parts of one draw with a matrix each, and the water is see-through.
sails = [i for i in range(640 * 30 * 3, 640 * 70 * 3, 3) if min(game[i], game[i + 2]) > 3 * game[i + 1] + 40]
water = [i for i in range(640 * 200 * 3, len(game), 3) if game[i + 2] > 1.3 * game[i] and game[i + 1] > 1.2 * game[i]]
def right(at, test): return sum(test(on[i:i + 3]) for i in at) / max(len(at), 1)
seen = right(sails, lambda p: min(p[0], p[2]) > 1.5 * p[1]), right(water, lambda p: p[2] > 1.4 * p[0])
print(f'block world: {seen[0]:.0%} of the sails and {seen[1]:.0%} of the water are right'); dirt = [i for i in range(640 * 100 * 3, len(game), 3) if game[i] > 1.2 * game[i + 1] and game[i + 1] > 1.2 * game[i + 2] and game[i] < 160]
gone = sum(max(abs(on[i + k] - tag[i + k]) for k in range(3)) > 12 for i in dirt) / max(len(dirt), 1); print(f'block world: with a tag on the dirt, {gone:.0%} of it changes and {share(tag):.0%} of the grass is still there')
sys.exit(share(on) < 0.95 or share(off) > 0.2 or min(seen) < 0.95 or min(len(sails), len(water)) < 500 or gone < 0.8 or share(tag) < 0.9)
PY
# As in a PC emulator that translates the game: the calls are caught in the game itself, and the picture has to be the same.
printf "rtx.resolutionScale = 1\nmobile.syncPresent = True\nmobile.autoResolution = 0\n" > "$out/translated.conf"
for scene in unity mvp textures; do
  REMIX_MOBILE_CONF="$out/translated.conf" LD_PRELOAD="$build/libRemixPlusMobilePreload.so" "$build/gles_demo" $scene 24 "$out/translated-off.ppm"
  REMIX_MOBILE_TRANSLATED=1 REMIX_MOBILE_CONF="$out/translated.conf" LD_PRELOAD="$build/libRemixPlusMobilePreload.so" "$build/gles_demo" $scene 24 "$out/translated-on.ppm" 2> "$out/translated.txt"; cat "$out/translated.txt"
  grep -q "calls caught in the game" "$out/translated.txt"
  python3 - $scene "$out/translated-off.ppm" "$out/translated-on.ppm" <<'PY'
import sys
a, b = (open(f, 'rb').read()[-640 * 360 * 3:] for f in sys.argv[2:])
off = max(abs(x - y) for x, y in zip(a, b)); print(f'{sys.argv[1]} through a translator: the largest difference is {off} of 255'); sys.exit(off > 6)
PY
done
# An emulator's core: loaded late, drawn into an image, with a matrix whose name says nothing, a sky dome before the world, and holes marked by a color.
{ sed 's/ *#.*//' games/com.retroarch*.conf; cat "$out/translated.conf"; printf "$white"; } > "$out/core.conf"
core() { REMIX_MOBILE_LATE_LIBRARY=late_scene REMIX_MOBILE_CONF="$out/core.conf" LD_PRELOAD="$2" "$build/late_core" "$build/liblate_scene.so" 24 "$out/core-$1.ppm"; }
core game ""; core phone "$build/libRemixPlusMobilePreload.so"; REMIX_MOBILE_TRANSLATED=1 core emulator "$build/libRemixPlusMobilePreload.so" 2> "$out/core.txt"; grep "just loaded" "$out/core.txt"
# A core has settings of its own next to the shared ones. Here they switch ray tracing off for this core alone.
rm -rf "$out/cores"; mkdir -p "$out/cores"; cp "$build/liblate_scene.so" "$out/cores/some_libretro_android.so"; cp "$build/liblate_scene.so" "$out/cores/other_libretro_android.so"; cp "$out/core.conf" "$out/cores/remix_mobile.conf"
echo "rtx.enableRaytracing = False   # this core only" > "$out/cores/remix_mobile.some.conf"
for core in some other; do REMIX_MOBILE_CONF="$out/cores/remix_mobile.conf" LD_PRELOAD="$build/libRemixPlusMobilePreload.so" "$build/late_core" "$out/cores/${core}_libretro_android.so" 24 "$out/core-$core.ppm" 2> "$out/core-$core.txt"; done
grep -q "core some: settings from" "$out/core-some.txt"; grep -q "core other: no settings of its own" "$out/core-other.txt"
python3 - "$out" <<'PY'
import sys
some, other, plain = [open(f'{sys.argv[1]}/core-{n}.ppm', 'rb').read() for n in ('some', 'other', 'phone')]
far = lambda a, b: sum(abs(x - y) for x, y in zip(a, b)) / len(a)
print(f'cores: {far(some, plain):.1f} of 255 away with settings of its own, {far(other, plain):.2f} without'); sys.exit(not (far(some, plain) > 5 and far(other, plain) < 0.5))
PY
# The free camera shows the world of a game that clears the depth after its sky, and leaves out hands.
echo "30 set rtx.camera.enableFreeCamera True" > "$out/fly.script"
for fly in on off; do
  if [ $fly = on ]; then export REMIX_TEST_SCRIPT="$out/fly.script"; fi
  REMIX_MOBILE_CONF="$out/core.conf" LD_PRELOAD="$build/libRemixPlusMobilePreload.so" "$build/late_core" "$build/liblate_scene.so" 50 "$out/fly-$fly.ppm" 2> /dev/null; unset REMIX_TEST_SCRIPT
done
python3 - "$out" <<'PY'
import sys
a, b = (open(f'{sys.argv[1]}/fly-{n}.ppm', 'rb').read()[-640 * 360 * 3:] for n in ('on', 'off'))
off = sum(abs(x - y) for x, y in zip(a[640 * 120 * 3:640 * 300 * 3], b[640 * 120 * 3:640 * 300 * 3])) / (640 * 180 * 3)
print(f'free camera: {off:.1f} of 255 from the picture of the game\'s own camera at the start'); sys.exit(off > 12)
PY
# The menu saves to the file of the core.
printf "rtx.resolutionScale = 0.5\nmobile.autoResolution = 0\nmobile.menuButton = right, 0.38\n" > "$out/cores/remix_mobile.conf"; cp "$out/cores/remix_mobile.conf" "$out/cores/before.conf"
REMIX_DEMO_PACE=25 REMIX_DEMO_TOUCH="3 tap 0.985 0.4; 16 tap 0.57 0.48; 24 tap 0.85 0.91" REMIX_MOBILE_CONF="$out/cores/remix_mobile.conf" LD_PRELOAD="$build/libRemixPlusMobilePreload.so $out/cores/other_libretro_android.so" "$build/gles_demo" mvp 34 "$out/menu.ppm" > /dev/null 2>&1
cmp "$out/cores/remix_mobile.conf" "$out/cores/before.conf"; grep -q "rtx.resolutionScale = 0.25" "$out/cores/remix_mobile.other.conf"
{ cat "$out/core.conf"; echo "mobile.otherCameras = True"; } > "$out/cameras.conf"; sed -i "s/^mobile.matrix.find.*//" "$out/cameras.conf"
LATE_CAMERAS=1 REMIX_MOBILE_CONF="$out/cameras.conf" LD_PRELOAD="$build/libRemixPlusMobilePreload.so" "$build/late_core" "$build/liblate_scene.so" 24 "$out/core-cameras.ppm"
# A GPU that never comes back from a frame: the game goes on, and the next starts know about it. After two such runs, ray tracing starts switched off.
rm -rf "$out/stuck"; mkdir -p "$out/stuck"; printf "rtx.resolutionScale = 0.3\n" > "$out/stuck/remix_mobile.conf"
for run in 1 2 3; do
  if [ $run != 3 ]; then export REMIX_MOBILE_STUCK_GPU=12; fi
  REMIX_DEMO_PACE=30 REMIX_MOBILE_CONF="$out/stuck/remix_mobile.conf" LD_PRELOAD="$build/libRemixPlusMobilePreload.so" timeout 60 "$build/gles_demo" textures 80 "$out/stuck/$run.ppm" > "$out/stuck/$run.txt" 2>&1; unset REMIX_MOBILE_STUCK_GPU
done
grep -q "ray tracing is off" "$out/stuck/1.txt"; grep -q "the last run had trouble with the GPU" "$out/stuck/2.txt"; grep -q "the last run had trouble with the GPU" "$out/stuck/3.txt"
"$build/gles_demo" textures 80 "$out/stuck/game.ppm" > /dev/null
python3 - "$out/stuck" <<'PY'
import sys
third, game = [open(f'{sys.argv[1]}/{n}.ppm', 'rb').read()[-640 * 360 * 3:] for n in ('3', 'game')]
other = sum(abs(a - b) > 8 for a, b in zip(third, game)) / len(game)
print(f'stuck GPU: the game goes on, and the third start shows it without ray tracing ({other:.1%} of the picture is other, the menu button)'); sys.exit(other > 0.02)
PY
# The upscalers at half of the resolution, against the full one: OpenGL ES with and without ray tracing hardware, and on a GPU that has too few storage images for GSR 2.
upscaled() { { grep -v resolutionScale "$out/translated.conf"; printf "$white"; echo "rtx.resolutionScale = $2"; echo "mobile.upscaler = $3"; echo "mobile.fullDetail = ${4:-False}"; } > "$out/up.conf"; REMIX_MOBILE_CONF="$out/up.conf" LD_PRELOAD="$build/libRemixPlusMobilePreload.so" "$build/gles_demo" shapes 40 "$out/up-$1.ppm" 2> "$out/up-$1.txt"; }
upscaled full 1 0; upscaled gsr1 0.5 1; upscaled gsr2 0.5 2; upscaled fine1 0.5 1 True; upscaled fine2 0.5 2 True; export REMIX_MOBILE_SOFT=1; upscaled soft-full 1 0; upscaled soft-gsr2 0.5 2; upscaled soft-fine2 0.5 2 True; export REMIX_MOBILE_SOFT=2; upscaled screen-gsr2 0.5 2; unset REMIX_MOBILE_SOFT
grep -q "GSR 2 is ready" "$out/up-gsr2.txt"
python3 - "$out" <<'PY'
import math, sys
def read(n): return open(f'{sys.argv[1]}/up-{n}.ppm', 'rb').read()[-640 * 360 * 3:]
def close(a, b): a, b = read(a), read(b); return 10 * math.log10(65025 * len(a) / sum((x - y) ** 2 for x, y in zip(a, b)))
found = [close('gsr1', 'full'), close('gsr2', 'full'), close('soft-gsr2', 'soft-full'), close('screen-gsr2', 'soft-full')]
fine = [close('fine1', 'full'), close('fine2', 'full'), close('soft-fine2', 'soft-full')]
print('upscalers: GSR 1 %.1f dB, GSR 2 %.1f dB, GSR 2 without ray tracing hardware %.1f dB, GSR 1 in its place %.1f dB' % tuple(found))
print('upscalers with full detail: GSR 1 %.1f dB, GSR 2 %.1f dB, without ray tracing hardware %.1f dB' % tuple(fine)); sys.exit(not (found[0] > 27.5 and found[1] > 31 and found[2] > 31 and found[3] > 27 and fine[0] > 38 and fine[1] > 31.8 and fine[2] > 31.6))
PY
# A tap on the picture finds the texture there, also when the game shows its picture smaller and off the center: above the horizon, below it, and on the border.
{ sed 's/resolutionScale = 1/resolutionScale = 0.2/' "$out/core.conf"; echo "mobile.menuButton = right, 0.38"; } > "$out/pick.conf"
{ printf "2 touch 0 0.985 0.46\n3 touch 1 0.985 0.46\n40 touch 0 0.57 0.33\n41 touch 1 0.57 0.33\n"; for at in "52 0.18 0.5" "62 0.18 0.55" "72 0.03 0.95"; do set -- $at; printf "%d touch 0 %s %s\n%d touch 1 %s %s\n" $1 $2 $3 $(($1 + 1)) $2 $3; done; } > "$out/pick.script"
LATE_VIEW="40 60 380 240" REMIX_TEST_SCRIPT="$out/pick.script" REMIX_MOBILE_CONF="$out/pick.conf" LD_PRELOAD="$build/libRemixPlusMobilePreload.so" "$build/late_core" "$build/liblate_scene.so" 90 "$out/pick.ppm" 2> "$out/pick.txt"
picks=$(sed -n 's/.*picked //p' "$out/pick.txt" | tr '\n' ' '); echo "taps on the picture: $picks"; [ "$picks" = "0x0000000000000000 0x7A4ED846FC7C261B " ]
# As from a core that projects the vertices on the CPU. The scene is rebuilt from their distances, and stays where it is while the camera moves.
{ cat "$out/core.conf"; echo "mobile.fieldOfView = 67"; } > "$out/screen.conf"
for run in "" 1; do for see in on off; do
  preload=$([ $see = off ] || echo "$build/libRemixPlusMobilePreload.so"); if [ -n "$run" ]; then export LATE_WALK=1; fi
  LATE_SCREEN=1 REMIX_MOBILE_CONF="$out/screen.conf" LD_PRELOAD="$preload" "$build/late_core" "$build/liblate_scene.so" 60 "$out/screen$run-$see.ppm"; unset LATE_WALK
done; done
python3 - "$out" <<'PY'
import sys
def read(n): return open(f'{sys.argv[1]}/{n}.ppm', 'rb').read()[-640 * 360 * 3:]
one, still, still_game, walk, walk_game = (read(n) for n in ('core-cameras', 'screen-on', 'screen-off', 'screen1-on', 'screen1-off'))
off = sum(abs(a - b) for a, b in zip(one[640 * 235 * 3:], still[640 * 235 * 3:])) / (640 * 125 * 3)
def missing(on, game):   # the floor of the game that shows sky, or the other way round
    wrong = n = 0
    for i in range(640 * 200 * 3, len(game), 3):
        floor = game[i + 1] > 1.4 * game[i + 2]; n += floor; wrong += floor and not on[i + 1] > 1.15 * on[i + 2] and max(on[i:i + 3]) > 60
    return wrong / max(n, 1)
gone = missing(still, still_game), missing(walk, walk_game); print(f'projected vertices: {off:.1f} of 255 from the picture with matrices, {gone[0]:.1%} and {gone[1]:.1%} of the floor is missing')
sys.exit(off > 3 or max(gone) > 0.02)
PY
python3 - "$out" <<'PY'
import sys
game, phone, emulator, cameras = (open(f'{sys.argv[1]}/core-{n}.ppm', 'rb').read()[-640 * 360 * 3:] for n in ('game', 'phone', 'emulator', 'cameras'))
def at(d, x, y): return d[(y * 640 + x) * 3:(y * 640 + x) * 3 + 3]
# The exposure can differ, so only the shade of the sky counts.
same = max(abs(a - b) for a, b in zip(phone, emulator)); pink = sum(p[0] > 1.6 * p[1] and p[2] > 1.6 * p[1] for p in (phone[i:i + 3] for i in range(0, len(phone), 3)))
sky = max(abs(at(game, 40, y)[k] / at(game, 40, y)[2] - at(phone, 40, y)[k] / max(at(phone, 40, y)[2], 1)) for y in (10, 60, 110) for k in (0, 1)); floor = sum(abs(a - b) for a, b in zip(game[640 * 250 * 3:], phone[640 * 250 * 3:])) / (640 * 110 * 3)
other = sum(abs(a - b) for a, b in zip(phone[640 * 235 * 3:], cameras[640 * 235 * 3:])) / (640 * 125 * 3)
print(f'several cameras: {other:.1f} of 255 from the picture with one')
print(f'core loaded late: {same} of 255 between phone and emulator, the color of the sky off by {sky:.0%}, {pink} pixels of the marker color, floor changed by {floor:.0f}')
sys.exit(same > 6 or sky > 0.08 or pink > 50 or floor < 5 or other > 3)
PY
# The texture categories, each in a scene of its own, with and without the mark.
gold=0x4A61621B73CE8529
light=$white
category() { name=$1; scene=$2; shift 2; { cat "$out/translated.conf"; printf "$light"; for line in "$@"; do echo "$line"; done; } > "$out/category.conf"
  REMIX_MOBILE_CONF="$out/category.conf" LD_PRELOAD="$build/libRemixPlusMobilePreload.so" "$build/category_demo" $scene 40 "$out/category-$name.ppm" 2> "$out/category-$name.txt"; }
for scene in lightmap terrain ball culled light cutout tiles; do category $scene-off $scene "mobile.logDraws = True"; done
category screen-off screen "mobile.logDraws = True"; picture=$(sed -n 's/.*picture \(0x[0-9A-F]*\).*/\1/p' "$out/category-screen-off.txt" | head -1)
category lightmap-on lightmap "rtx.lightmapTextures = 0xB26CD8B10634FD22"; category terrain-on terrain "rtx.terrainTextures = 0x65222DF635D6AFE0"; category ball-on ball "rtx.smoothNormalsTextures = $gold"
category culled-on culled "rtx.antiCulling.antiCullingTextures = $gold"; category culled-all culled "rtx.antiCulling.object.enable = True"; category cutout-on cutout "rtx.opacityMicromapIgnoreTextures = 0x93C733C13C0896CF"; category screen-on screen "rtx.raytracedRenderTargetTextures = $picture"
category light-on light "mobile.gameLights = True"; category light-ignored light "mobile.gameLights = True" "rtx.ignoreLights = $gold, 0x8CFFAB42C5B72798"
blur="rtx.postfx.enable = True
rtx.postfx.enableVignette = False
rtx.postfx.enableChromaticAberration = False"
category moving-off moving "$blur"; category moving-on moving "$blur" "rtx.postfx.enableMotionBlur = True" "rtx.postfx.exposureFraction = 1"
category moving-sharp moving "$blur" "rtx.postfx.enableMotionBlur = True" "rtx.postfx.exposureFraction = 1" "rtx.postfx.motionBlurMaskOutTextures = $gold"
category hair-on cutout "rtx.hairCardTextures = 0x93C733C13C0896CF"; category water-on ball "rtx.animatedWaterTextures = 0x8CFFAB42C5B72798"; category tiles-on tiles "rtx.hexTilingTextures = 0xB26CD8B10634FD22"; category sparks-on light "rtx.particleEmitterTextures = $gold" "rtx.sceneScale = 0.02" "rtx.particles.globalPreset.initialVelocityFromNormal = 60" "rtx.particles.globalPreset.maxSpawnSize = 30"
python3 - "$out" <<'PY'
import sys
W = 640; bad = []
def read(n): return open(f'{sys.argv[1]}/category-{n}.ppm', 'rb').read()[-W * 360 * 3:]
def box(d, x0, y0, x1, y1): return [sum(d[(y * W + x) * 3 + k] for y in range(y0, y1) for x in range(x0, x1)) / ((x1 - x0) * (y1 - y0)) for k in range(3)]
def far(a, b, *r): return sum(abs(p - q) for y in range(r[1], r[3]) for p, q in zip(a[(y * W + r[0]) * 3:(y * W + r[2]) * 3], b[(y * W + r[0]) * 3:(y * W + r[2]) * 3])) / (3 * (r[2] - r[0]) * (r[3] - r[1]))
def need(ok, what): bad.append(what) if not ok else None
def red(c): return c[0] > 1.5 * c[1]
need(not red(box(read('lightmap-off'), 200, 300, 400, 350)) and red(box(read('lightmap-on'), 200, 300, 400, 350)), 'lightmap')
t = read('terrain-on'); left, right = box(t, 60, 290, 200, 340), box(t, 420, 290, 580, 340); need(left[1] > 1.3 * left[0] and red(right), 'terrain')
a, b = read('ball-off'), read('ball-on'); need(far(a, b, 250, 120, 390, 260) > 3 and far(a, b, 420, 260, 600, 350) < 2, 'smooth normals')
a, b = read('culled-off'), read('culled-on'); need(max(sum(box(a, x, y, x + 8, y + 8)) - sum(box(b, x, y, x + 8, y + 8)) for x in range(100, 540, 8) for y in range(230, 352, 8)) > 60, 'anti-culling')
need(max(abs(x - y) for x, y in zip(read('culled-all'), b)) < 3, 'anti-culling of all objects')
need(far(read('cutout-off'), read('cutout-on'), 0, 0, 600, 360) < 0.5, 'cutouts in parts')
a, b, c = read('light-off'), read('light-on'), read('light-ignored'); need(far(a, b, 300, 230, 600, 340) > 15 and far(a, c, 0, 0, 600, 360) < 1, 'lights of the game')
a, b = read('screen-off'), read('screen-on'); need(far(a, b, 340, 130, 470, 260) > 15 and far(b, b, 0, 0, 1, 1) == 0 and red(box(b, 440, 225, 470, 255)), 'screen')
a, b, c = read('moving-off'), read('moving-on'), read('moving-sharp'); need(far(a, b, 290, 225, 365, 270) > 2 * far(a, c, 290, 225, 365, 270) + 0.5, 'motion blur')
need(far(read('ball-off'), read('water-on'), 0, 240, 600, 350) > 4, 'water'); need(far(read('tiles-off'), read('tiles-on'), 0, 230, 600, 350) > 1, 'hidden repetition'); need(far(read('light-off'), read('sparks-on'), 250, 150, 400, 300) > 0.3, 'particles')
print('categories: ' + ('all of them act' if not bad else 'WRONG: ' + ', '.join(bad))); sys.exit(bool(bad))
PY
# An export opens in the RTX Remix Toolkit. Needs the official USD library.
if python3 -c "import pxr" 2> /dev/null; then
  rm -rf "$out/export"; mkdir -p "$out/export"; { cat "$out/translated.conf"; echo "mobile.gameLights = True"; echo "mobile.dataFolders = $(cd "$out/export" && pwd)"; } > "$out/export.conf"; echo "20 export" > "$out/export.script"
  REMIX_TEST_SCRIPT="$out/export.script" REMIX_MOBILE_CONF="$out/export.conf" LD_PRELOAD="$build/libRemixPlusMobilePreload.so" "$build/category_demo" light 40 "$out/export.ppm" 2> "$out/export.txt"
  python3 "$(dirname "$0")/toolkit_check.py" "$out"/export/rtx-remix/captures/*.usda
fi
# The rest of the desktop's settings, each against the picture without it.
"$build/free_camera_test"
ground=0x8CFFAB42C5B72798
light=
look() { name=$1; scene=$2; shift 2; category look-$name $scene "mobile.menu = False" "$@"; }
look plain ball; look light light "mobile.gameLights = True"; look nolamps light "mobile.gameLights = True" "rtx.ignoreGamePointLights = True"
look blur ball "rtx.dof.dofEnable = True" "rtx.dof.focusDistance = 0.4" "rtx.dof.focalLength = 200" "rtx.sceneScale = 0.01"
look focus ball "rtx.dof.dofEnable = True" "rtx.dof.autoFocusEnable = True" "rtx.dof.focalLength = 200" "rtx.sceneScale = 0.01"
look amber ball "rtx.tonemap.gradePreset = Olive Green"
look under ball "rtx.underwater.enable = True" "rtx.underwater.surfaceHeight = 6" "rtx.underwater.unitsPerMeter = 1"
look eye ball "rtx.eyeTextures = $gold"; look hand ball "rtx.viewModelTextures = $gold" "rtx.viewModel.enable = True"
look player ball "rtx.playerModelTextures = $gold"; look shown ball "rtx.playerModelTextures = $gold" "rtx.playerModel.enableInPrimarySpace = True"
look metal ball "rtx.legacyMaterial.metallicConstant = 0.9" "rtx.legacyMaterial.roughnessConstant = 0.1"
look lines light "mobile.gameLights = True" "rtx.lights.enableDebugMode = True"
look bounces ball "rtx.pathMaxBounces = 4"; look one ball "rtx.pathMaxBounces = 1"; look cache ball "rtx.pathMaxBounces = 1" "rtx.sharc.indirectFromCache = True"
look normals ball "rtx.debugView.debugViewIdx = 16"; look several ball "rtx.debugView.composite.compositeViewIdx = 1"; look waveform ball "rtx.debugView.debugViewIdx = 200" "rtx.debugView.displayType = 3"
look fog ball "rtx.volumetrics.enable = True" "rtx.volumetrics.transmittanceMeasurementDistanceMeters = 5"
printf "30 report\n" > "$out/between.script"; { cat "$out/translated.conf"; echo "rtx.frameGenerationType = 2"; } > "$out/between.conf"
REMIX_TEST_SCRIPT="$out/between.script" REMIX_MOBILE_CONF="$out/between.conf" LD_PRELOAD="$build/libRemixPlusMobilePreload.so" "$build/category_demo" moving 30 "$out/between.ppm" > "$out/between.txt" 2>&1
python3 - "$out" <<'PY'
import sys
W = 640; bad = []
def read(n): return open(f'{sys.argv[1]}/category-look-{n}.ppm', 'rb').read()[-W * 360 * 3:]
def far(a, b, x0=0, y0=0, x1=W, y1=360): return sum(abs(p - q) for y in range(y0, y1) for p, q in zip(a[(y * W + x0) * 3:(y * W + x1) * 3], b[(y * W + x0) * 3:(y * W + x1) * 3])) / (3 * (x1 - x0) * (y1 - y0))
def at(d, x, y): return d[(y * W + x) * 3:(y * W + x) * 3 + 3]
def edge(d, y=190, xs=range(380, 400)): return max(abs(at(d, x + 1, y)[k] - at(d, x, y)[k]) for x in xs for k in range(3))
def need(ok, what): bad.append(what) if not ok else None
plain, light = read('plain'), read('light')
need(edge(read('blur')) < 0.6 * edge(plain), 'depth of field'); need(edge(read('focus'), 145, range(310, 330)) > 2 * edge(read('blur'), 145, range(310, 330)), 'auto focus')
need(at(read('amber'), 500, 30)[2] < 0.8 * at(plain, 500, 30)[2], 'color grade')
need(far(read('under'), plain, 0, 240, 600, 350) > 8, 'under water'); need(far(read('eye'), plain, 250, 110, 390, 270) > 4, 'eyes')
shadow = (150, 300); need(sum(at(plain, *shadow)) < 250 < sum(at(read('hand'), *shadow)), 'hands without a shadow'); need(sum(at(read('player'), 320, 190)) != 0 and far(read('player'), plain, 250, 120, 390, 260) > 15 and sum(at(read('player'), *shadow)) < 250, 'player model')
need(far(read('shown'), plain) < 1, 'player model in the picture'); need(far(read('metal'), plain, 0, 240, 600, 350) > 10, 'materials of the game')
need(far(read('nolamps'), light) > 5, 'lights of the game ignored'); need(0.02 < far(read('lines'), light) < 6, 'light debug view')
bounces = read('bounces'); need(far(read('cache'), bounces) <= far(read('one'), bounces) + 0.3, 'light cache')
n = at(read('normals'), 100, 340); need(max(abs(n[0] - 128), abs(n[1] - 255), abs(n[2] - 128)) < 12, 'debug view'); need(far(read('several'), plain) > 20, 'several debug views'); need(max(read('waveform')) > 250, 'waveform')
need(far(read('fog'), plain) > 2, 'fog'); need('frames made in between' in open(f'{sys.argv[1]}/between.txt').read(), 'frame generation')
print('settings of the desktop: ' + ('all of them act' if not bad else 'WRONG: ' + ', '.join(bad))); sys.exit(bool(bad))
PY
# A change of the resolution keeps the light that was collected, and the picture that is shown until the next one is ready.
sharpness() { name=$1; from=$2; change=$3; shift 3; { grep -v resolutionScale "$out/translated.conf"; echo "rtx.resolutionScale = $from"; for line in "$@"; do echo "$line"; done; } > "$out/category.conf"
  REMIX_DEMO_SET="$change" REMIX_MOBILE_CONF="$out/category.conf" LD_PRELOAD="$build/libRemixPlusMobilePreload.so" "$build/category_demo" ball 41 "$out/change-$name.ppm" 2> "$out/change-$name.txt"; }
for soft in 0 1 2; do if [ $soft != 0 ]; then export REMIX_MOBILE_SOFT=$soft; fi
  sharpness $soft-same 0.5 ""; sharpness $soft-up 0.35 "40 rtx.resolutionScale 0.5"; sharpness $soft-down 0.7 "40 rtx.resolutionScale 0.5"; unset REMIX_MOBILE_SOFT
done
REMIX_DEMO_PACE=60 sharpness waiting 0.7 "40 rtx.resolutionScale 0.5" "mobile.syncPresent = False"; "$build/category_demo" ball 41 "$out/change-game.ppm"
python3 - "$out" <<'PY'
import sys
def read(n): return open(f'{sys.argv[1]}/change-{n}.ppm', 'rb').read()[-640 * 360 * 3:]
def far(a, b): return sum(abs(p - q) > 8 for p, q in zip(a, b))
worst = max(far(read(f'{s}-same'), read(f'{s}-{k}')) for s in range(3) for k in ('up', 'down')); shown, game = far(read('0-same'), read('waiting')), far(read('0-same'), read('game'))
print(f'change of resolution: {worst} values differ in the first frame, {shown} while the next one is on its way, {game} without ray tracing'); sys.exit(worst > 6000 or shown > game / 10)
PY
# Tags on one picture of a sheet, which shares its draw with the ground: each acts on that picture, and leaves the ground alone.
gold5=0x8EC1AB9DC2B66F17
sheet() { REMIX_DEMO_SHEET=1 category "$@" "mobile.blockTextures = 4"; }
sheet sheet-none ball
for tag in uiTextures skyBoxTextures ignoreTextures worldSpaceUiTextures particleTextures decalTextures glowTextures lightConverter playerModelTextures smoothNormalsTextures; do sheet sheet-$tag ball "rtx.$tag = $gold5"; done
category middle light "rtx.uiTextures = 0x8CFFAB42C5B72798"; category drawn-off screen; category drawn-on screen "rtx.worldSpaceUiTextures = $picture"
python3 - "$out" <<'PY'
import sys
W = 640; bad = []
def read(n): return open(f'{sys.argv[1]}/category-{n}.ppm', 'rb').read()[-W * 360 * 3:]
def box(d, x0, y0, x1, y1): return [sum(d[(y * W + x) * 3 + k] for y in range(y0, y1) for x in range(x0, x1)) / ((x1 - x0) * (y1 - y0)) for k in range(3)]
def need(ok, what): bad.append(what) if not ok else None
ball, shade, ground = (270, 170, 370, 230), (240, 300, 340, 330), (420, 300, 580, 350); none = read('sheet-none')
def gold(c): return c[0] > 60 and c[1] > 0.6 * c[0] and c[2] < 0.8 * c[1]
def lit(d): return box(d, *shade)[0] > 0.75 * box(d, *ground)[0]
need(gold(box(none, 270, 130, 370, 160)) and not lit(none), 'the scene')
for tag, there, shadow in (('uiTextures', 1, 1), ('skyBoxTextures', 1, 0), ('ignoreTextures', 0, 0), ('worldSpaceUiTextures', 1, 1), ('particleTextures', 1, 0), ('decalTextures', 1, 0), ('glowTextures', 1, 1), ('playerModelTextures', 0, 1), ('smoothNormalsTextures', 1, 1)):
    d = read('sheet-' + tag); g = box(d, *ground)
    need(g[0] > 1.5 * g[1] and g[0] < 1.3 * box(none, *ground)[0], tag + ' reaches the ground'); need(gold(box(d, 270, 130, 370, 160)) == bool(there), tag); need(lit(d) != bool(shadow), 'the shadow with ' + tag)
def flat(d): return max(abs(p - q) for p, q in zip(box(d, 300, 150, 340, 164), box(d, 300, 172, 340, 186)))   # over an edge between two faces
need(flat(read('sheet-smoothNormalsTextures')) < 0.6 * flat(none), 'smoothNormalsTextures'); need(not lit(none) and lit(read('sheet-lightConverter')), 'lightConverter')
c = box(read('middle'), 420, 300, 580, 350); need(c[0] > 100 and c[0] > 2 * c[1], 'UI in the middle of the scene')
a, b = box(read('drawn-off'), 340, 130, 470, 200), box(read('drawn-on'), 340, 130, 470, 200); need(b[2] > 1.4 * a[2], 'a picture that the game draws')
print('tags on a sheet: ' + ('each acts on its own picture' if not bad else 'WRONG: ' + ', '.join(bad))); sys.exit(bool(bad))
PY
# A tag from the menu goes to all pictures of a block: one tap on the ground, Ignore, Save.
{ grep -v resolutionScale "$out/translated.conf"; printf "rtx.resolutionScale = 1\nmobile.blockTextures = 4\nmobile.menuButton = right, 0.38\nmobile.blocks = Floor 0 5, Other 7\n"; } > "$out/block.conf"
n=2; for at in "0.985 0.38" "0.5725 0.335" "0.2 0.9" "0.9125 0.578" "0.826 0.905"; do printf "%d touch 0 $at\n%d touch 1 $at\n" $n $((n + 1)); n=$((n + 8)); done > "$out/block.script"
REMIX_DEMO_SHEET=1 REMIX_TEST_SCRIPT="$out/block.script" REMIX_MOBILE_CONF="$out/block.conf" LD_PRELOAD="$build/libRemixPlusMobilePreload.so" "$build/category_demo" ball 48 "$out/block.ppm" 2> "$out/block.txt"
grep -Eq "^rtx.ignoreTextures = (0xA6D5794FDD8008F9, $gold5|$gold5, 0xA6D5794FDD8008F9)$" "$out/block.conf"; echo "a tag from the menu: for the whole block"
# Terrain on a solid surface has the terrain's own roughness and metal, and cuts nothing out of the draw.
still="rtx.autoExposure.enabled = False"; sheet sheet-plain ball "$still"; sheet sheet-terrain ball "$still" "rtx.terrainTextures = $gold5"; sheet sheet-terrain-metal ball "$still" "rtx.terrainTextures = $gold5" "rtx.terrainBaker.material.properties.metallicConstant = 1" "rtx.terrainBaker.material.properties.roughnessConstant = 0.1"
python3 - "$out" <<'PY'
import sys
def read(n): return open(f'{sys.argv[1]}/category-sheet-{n}.ppm', 'rb').read()[-640 * 360 * 3:]
def far(a, b, x0, y0, x1, y1): return sum(abs(a[(y * 640 + x) * 3 + k] - b[(y * 640 + x) * 3 + k]) for y in range(y0, y1) for x in range(x0, x1) for k in range(3)) / (3 * (x1 - x0) * (y1 - y0))
none, plain, metal = read('plain'), read('terrain'), read('terrain-metal')
ball, ground = (270, 130, 370, 230), (460, 300, 580, 350); found = far(none, plain, *ball), far(none, metal, *ball), far(none, metal, *ground)
print('terrain on a solid surface: changes by %.1f, as metal by %.1f, and the ground by %.1f' % found); sys.exit(not (found[0] < 8 and found[1] > 12 and found[2] < 6))
PY
# Particles rise from the ball that is tagged, in the colors of the preset, and with nothing tagged there are none. A block of a sheet can emit too.
rise="rtx.particles.globalPreset"; for run in particles sheet-particles; do
  if [ $run = particles ]; then ball5=0x4A61621B73CE8529; draw=category; else ball5=$gold5; draw=sheet; fi
  $draw $run ball "rtx.particleEmitterTextures = $ball5" "$rise.spawnRatePerSecond = 2000" "$rise.initialVelocityFromNormal = 200" "$rise.minSpawnColor = 1, 0, 0, 1" "$rise.maxSpawnColor = 1, 0, 0, 1" "$rise.maxTargetColor = 1, 0, 0, 1" "$rise.minTargetColor = 1, 0, 0, 1"
done
category particles-off ball "rtx.particleEmitterTextures = 0x4A61621B73CE8529" "rtx.particles.enable = False"
python3 - "$out" <<'PY'
import sys
def red(n):
    d = open(f'{sys.argv[1]}/category-{n}.ppm', 'rb').read()[-640 * 360 * 3:]
    return sum(d[(y * 640 + x) * 3] > 1.6 * d[(y * 640 + x) * 3 + 2] for y in range(20, 200) for x in range(60, 600) if not 235 < x < 405)
found = red('particles'), red('sheet-particles'), red('particles-off')
print('particles: %d pixels of them in the sky, %d from a block of a sheet, %d switched off' % found); sys.exit(not (found[0] > 150 and found[1] > 150 and found[2] < 20))
PY
# A quarter of the size, with and without the surfaces in full detail. Both are compared with the full size.
for sky in 0 1 soft; do
if [ $sky = soft ]; then export REMIX_MOBILE_SOFT=1; fi
for run in "1 True" "0.25 False" "0.25 True"; do
  set -- $run; printf "rtx.resolutionScale = $1\nmobile.fullDetail = $2\nmobile.syncPresent = True\nmobile.autoResolution = 0\nrtx.skyMode = ${sky#soft}\n$white" > "$out/detail.conf"
  REMIX_MOBILE_CONF="$out/detail.conf" LD_PRELOAD="$build/libRemixPlusMobilePreload.so" "$build/gles_demo" textures 24 "$out/detail-$1-$2.ppm"
done
python3 - "$out/detail-1-True.ppm" "$out/detail-0.25-False.ppm" "$out/detail-0.25-True.ppm" <<'PY'
import sys
full, low, sharp = (open(f, 'rb').read()[-640 * 360 * 3:] for f in sys.argv[1:])
def error(a): return (sum((x - y) ** 2 for x, y in zip(a, full)) / len(full)) ** 0.5
print(f'a quarter of the size: error {error(low):.1f}, in full detail {error(sharp):.1f}'); sys.exit(error(sharp) > error(low) * 0.7)
PY
done; unset REMIX_MOBILE_SOFT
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
