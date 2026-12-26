import time, os, sys, re
sys.path.insert(0, os.path.dirname(__file__)); from phone import *
APP, FIRST = 'remixplus.mobile.app', 'net.minetest.minetest'; COPY = FIRST + '.remixplus'; GAME = FIRST
def world():
    DATA = f'/sdcard/Android/data/{GAME}/files/Minetest'
    sh(f'mkdir -p {DATA}/games {DATA}/worlds'); print(adb('push', 'minetest_game', f'{DATA}/games/minetest_game')[-120:], adb('push', 'world', f'{DATA}/worlds/world')[-120:], adb('push', 'minetest.conf', f'{DATA}/minetest.conf')[-120:]); sh(f'chmod -R 777 /sdcard/Android/data/{GAME}')
print(adb('install', '-g', 'luanti.apk')); print(adb('install', '-g', 'app.apk'))
print(sh(f'pm grant {APP} android.permission.WRITE_SECURE_SETTINGS; appops set {APP} REQUEST_INSTALL_PACKAGES allow'))
def at(x, y): sh(f'input tap {int(x / 900 * 1170)} {int(y / 415 * 540)}')
def in_world():                                                  # the first slot of the hotbar is black, in a gray frame
    a = pixel([(333, 510), (364, 510)]); return len(a[1]) == 3 and max(a[1]) < 8 and all(40 < c < 75 for c in a[0])
def play():                                                      # taps Play Game until the world is there, then lets it load and settle
    until(lambda: in_world() or at(641, 317), 150, 3); time.sleep(12)
world()
sh(f'mkdir -p /sdcard/Android/obb/{FIRST}; echo data > /sdcard/Android/obb/{FIRST}/main.1.{FIRST}.obb; chmod -R 777 /sdcard/Android/obb/{FIRST}'); adb('logcat', '-c'); sh(f'am start -n {APP}/.MainActivity'); time.sleep(7); shot('app'); print(log())
def find(text):                                                  # scrolls the sheet until the button is there
    for _ in range(5):
        if tap(text, 5): return True
        sh('input swipe 585 420 585 180 500'); time.sleep(1)
    return False
tap('How to use'); time.sleep(2); shot('how-to-use'); tap('Games')
tap('Luanti.*|.*Minetest.*') or sys.exit(1); shot('sheet'); find('Install a copy') or sys.exit(1); until(lambda: any(t == 'Install' for t, _ in nodes()), 40); shot('installing')
tap('Install|Continue', 40, True); until(lambda: f'{COPY}.obb' in sh(f'find /sdcard/Android/obb -type f'), 60); time.sleep(3); shot('installed'); print('BOTH', sh(f'pm path {FIRST}; pm path {COPY}; find /sdcard/Android/obb -type f; ls /sdcard/Android/data/{FIRST}/files/Minetest/worlds'))
GAME = COPY
world(); adb('logcat', '-c')
uid = sh(f'stat -c %u /data/data/{GAME}').strip()
sh(f'printf "rtx.resolutionScale = 0.4\\nrtx.pathMaxBounces = 1\\nmobile.logDraws = True\\n" > /data/data/{GAME}/remix_mobile.conf; chown {uid}:{uid} /data/data/{GAME}/remix_mobile.conf; restorecon /data/data/{GAME}/remix_mobile.conf')
tap('Luanti Remix.*'); shot('copy-sheet'); find('Play with Remix Plus')
def at(x, y): sh(f'input tap {int(x / 900 * 1170)} {int(y / 415 * 540)}')
play(); shot('world')
def look(dx, dy): sh(f'input swipe 700 270 {700 + dx} {270 + dy} 900'); time.sleep(7)
at(887, 165); time.sleep(5); shot('menu-open'); at(807, 31); time.sleep(4); at(870, 31); time.sleep(5); shot('plain'); look(-250, 60); shot('plain-turned')
at(887, 165); time.sleep(5); at(807, 31); time.sleep(4); at(870, 31); time.sleep(8); shot('traced-turned'); look(250, -60); shot('traced')
# The Mods page: export, look at the prompt, and find the files where it says.
def px(x, y): sh(f'input tap {x} {y}')
at(887, 165); time.sleep(5); px(936, 165); time.sleep(4); shot('mods-page'); px(936, 350); until(lambda: 'capture_' in sh(f'find /sdcard/Android/media/{GAME} -name "capture_*.usda"'), 60); time.sleep(4); shot('export-prompt'); print('EXPORT', sh(f'find /sdcard/Android/media/{GAME} -name "capture_*"; find /sdcard/Android/media/{GAME} -type f | wc -l'))
print(adb('pull', f'/sdcard/Android/media/{GAME}/rtx-remix/captures', 'captures')[-200:])
# A mod that paints everything green in gold, made from that capture.
import glob, struct
green = []
for f in glob.glob('captures/textures/*.dds'):
    b = open(f, 'rb').read(); px_ = b[128:]; n = max(len(px_) // 4, 1); c = [sum(px_[k::4]) / n for k in range(3)]
    if c[1] > c[0] * 1.3 and c[1] > c[2] * 1.15: green.append(os.path.basename(f)[:-4])
os.makedirs('mod', exist_ok=True); open('mod/mod.usda', 'w').write('#usda 1.0\nover "RootNode"\n{\n    over "Looks"\n    {\n' + ''.join(f'        over "mat_{g}"\n        {{\n            over "Shader"\n            {{\n                color3f inputs:diffuse_color_constant = (0.9, 0.6, 0.2)\n                float inputs:metallic_constant = 1\n                float inputs:reflection_roughness_constant = 0.3\n            }}\n        }}\n' for g in green) + '    }\n}\n'); print('MOD', len(green), 'green textures')
report = sh(f'cat /data/data/{APP}/shared_prefs/reports.xml'); [print('REPORT', l) for l in report.replace('&#10;', '\n').split('\n')]
text = log('RemixMobile|AndroidRuntime|F/DEBUG|F/libc|ANR in'); k = text.find('F/DEBUG'); print(text[:3000]); print('CRASH', text[k:k + 5000] if k >= 0 else 'none')
sh(f'am start -n {APP}/.MainActivity'); time.sleep(8); tap('Luanti Remix.*'); shot('app-report')

# Starts again: plain, with the mod, and with Tracy. Each crash is shown in full.
crashes = []
def again(name):
    adb('logcat', '-c'); sh(f'am force-stop {GAME}'); sh(f'am start -n {APP}/.MainActivity'); time.sleep(6)
    find('Play with Remix Plus') or (tap('Luanti Remix.*'), find('Play with Remix Plus')); play(); time.sleep(5); shot(name)
    text = log('RemixMobile|AndroidRuntime|DEBUG|F/libc|ANR in|Luanti|luanti|minetest'); bad = 'F/DEBUG' in text; alive = sh(f'pidof {GAME}').strip(); print('AGAIN', name, 'crashed' if bad else 'ran', 'alive' if alive else 'gone', flush=True)
    if bad or not alive: crashes.append(name); mine = '\n'.join(l for l in text.split('\n') if re.search('RemixMobile|F/DEBUG|F/libc|E/AndroidRuntime', l)); print(mine[:14000], flush=True); symbols(text)
again('again-plain'); sh(f'cp /data/data/{GAME}/remix_mobile.conf /data/local/tmp/plain.conf; echo "mobile.profiler = True" >> /data/data/{GAME}/remix_mobile.conf'); again('tracy-first'); sh(f'cat /data/local/tmp/plain.conf > /data/data/{GAME}/remix_mobile.conf')
sh(f'mkdir -p /sdcard/Android/media/{GAME}/rtx-remix/mods'); print(adb('push', 'mod', f'/sdcard/Android/media/{GAME}/rtx-remix/mods/gold')[-120:]); sh(f'chmod -R 777 /sdcard/Android/media/{GAME}')
again('again-with-mod'); sh(f'echo "mobile.profiler = True" >> /data/data/{GAME}/remix_mobile.conf'); again('again-with-tracy')
shot('world-with-mod'); at(887, 165); time.sleep(5); px(936, 165); time.sleep(4); shot('mods-page-with-mod'); 
# Tracy: only this game's port, and what the recording says.
import subprocess
tools = os.environ['RUNNER_TEMP'] + '/tracy/build'; done = subprocess.run(['pwsh', '-NoProfile', '-File', 'mobile/tools/Profile-Game.ps1', '-Tracy', tools, '-Seconds', '12', '-Output', 'shots/game.tracy'], capture_output=True, text=True); print('TRACY', done.returncode, (done.stdout + done.stderr)[-1500:])
[print('TRACY', l[:220]) for l in subprocess.run([tools + '/tracy-report', 'shots/game.tracy'], capture_output=True, text=True).stdout.split('\n')]
print('LAST', log('RemixMobile|AndroidRuntime|F/DEBUG|F/libc|ANR in')[-1500:])
print('CRASHES', crashes); sys.exit(bool(crashes) or k >= 0)
