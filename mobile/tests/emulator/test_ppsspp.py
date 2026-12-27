"""A PSP game in PPSSPP, without and with Remix Plus, the way a player does it: the app installs a copy next to the original."""
import os, re, sys, time
sys.path.insert(0, os.path.dirname(__file__)); from phone import *
APP, FIRST = 'remixplus.mobile.app', 'org.ppsspp.ppsspplegacy' if os.environ.get('GAME') == 'ppsspp-legacy' else 'org.ppsspp.ppsspp'; COPY = FIRST + '.remixplus'
print(sh('getprop ro.product.cpu.abilist'), adb('install', '-g', 'ppsspp.apk'), adb('install', '-g', 'app.apk'))
print(sh(f'pm grant {APP} android.permission.WRITE_SECURE_SETTINGS; appops set {APP} REQUEST_INSTALL_PACKAGES allow'))
def prepare(game, backend="0 (OPENGL)"):                                               # the memory stick, with OpenGL chosen as a player would in the settings
    stick = f'/sdcard/Android/data/{game}/files'; sh(f'mkdir -p {stick}/PSP/SYSTEM {stick}/PSP/GAME/BEACH')
    open('ppsspp.ini', 'w').write('[General]\nFirstRun = False\nScreenRotation = 1\nEnableLogging = True\nCheckForNewVersion = False\n[Graphics]\nGraphicsBackend = ' + backend + '\nInternalResolution = 2\nShowFPSCounter = 0\n[Control]\nShowTouchControls = False\n[Sound]\nEnable = False\n')
    print(adb('push', 'ppsspp.ini', f'{stick}/PSP/SYSTEM/ppsspp.ini')[-90:], adb('push', 'EBOOT.PBP', f'{stick}/PSP/GAME/BEACH/EBOOT.PBP')[-90:]); sh(f'chmod -R 777 {stick}')
    uid = sh(f'stat -c %u /data/data/{game}').strip(); sh(f'mkdir -p /data/data/{game}/files; printf %s {stick} > /data/data/{game}/files/memstick_dir.txt; chown -R {uid}:{uid} /data/data/{game}/files; restorecon -R /data/data/{game}/files')
def turn(sideways): sh(f'settings put system accelerometer_rotation 0; settings put system user_rotation {int(sideways)}'); time.sleep(2)
def play(game, seconds):                                         # opens the PSP game, also in a PPSSPP that runs already
    print(sh(f'am start -n {game}/org.ppsspp.ppsspp.PpssppActivity --es org.ppsspp.ppsspp.Shortcuts /sdcard/Android/data/{game}/files/PSP/GAME/BEACH/EBOOT.PBP')); time.sleep(seconds)
prepare(FIRST, '3 (VULKAN)'); turn(True); play(FIRST, 45); shot('before'); print('WITHOUT REMIX', log('PPSSPP *\\(')[:3500]); sh(f'am force-stop {FIRST}'); turn(False)

sh(f'am start -n {APP}/.MainActivity'); time.sleep(8); shot('app')
w, h = map(int, sh('wm size').split()[-1].split('x'))
def find(text):                                                  # scrolls the sheet until the button is there
    for _ in range(6):
        if tap(text, 5): return True
        sh(f'input swipe {w // 2} {h * 3 // 4} {w // 2} {h // 3} 500'); time.sleep(1)
    return False
find('PPSSPP.*') or sys.exit(1); time.sleep(1); shot('sheet'); find('Install a copy') or sys.exit(1); until(lambda: any(t == 'Install' for t, _ in nodes()), 60); shot('installing')
tap('Install|Continue', 60, True); until(lambda: COPY in sh(f'pm list packages {COPY}'), 90); time.sleep(4); shot('installed'); print('BOTH', sh(f'pm path {FIRST}; pm path {COPY}'))
prepare(COPY, '3 (VULKAN)'); uid = sh(f'stat -c %u /data/data/{COPY}').strip()
sh(f'printf "rtx.resolutionScale = 0.5\\nmobile.logDraws = True\\n{"" if "legacy" in FIRST else "mobile.traceVulkan = True" + chr(92) + "n"}" > /data/data/{COPY}/remix_mobile.conf; chown {uid}:{uid} /data/data/{COPY}/remix_mobile.conf; restorecon /data/data/{COPY}/remix_mobile.conf')
adb('logcat', '-c'); find('PPSSPP.* Remix.*'); time.sleep(1); shot('copy-sheet'); find('Play with Remix Plus') or sys.exit(1); time.sleep(12); turn(True); shot('ppsspp-menu'); play(COPY, 90); shot('after'); time.sleep(20); shot('after-later')
text = log('RemixMobile|AndroidRuntime|F/DEBUG|F/libc|ANR in'); k = text.find('F/DEBUG'); print(text[:9000]); print('LAST', text[-1500:]); print('CRASH', text[k:k + 5000] if k >= 0 else 'none')
traced = re.findall(r'frame \d+: (\d+) traced', text); print('TRACED', traced)
report = sh(f'cat /data/data/{APP}/shared_prefs/reports.xml'); [print('REPORT', l) for l in report.replace('&#10;', '\n').split('\n')]
turn(False); sh(f'am start -n {APP}/.MainActivity'); time.sleep(8); find('PPSSPP.* Remix.*'); time.sleep(1); shot('app-report')
print('WITH REMIX', log('PPSSPP *\\(|RemixMobile.*ulkan|vulkan *\\(')[:6000]); print('GOT VULKAN', re.findall(r'asked for Vulkan.*', text), sh(f'ls -la /data/data/{COPY}/ | grep remix; settings get global gpu_debug_layers'))
def small(name):                                                 # a screenshot, small enough that only the light and the colors count
    import glob; path = [p for p in glob.glob(os.environ.get('SHOTS', 'shots') + '/*-' + name + '.png')][0]; return subprocess.run(['convert', path, '-resize', '60x27!', '-depth', '8', 'rgb:-'], capture_output=True).stdout
import subprocess; a, b = small('before'), small('after-later'); changed = sum(abs(x - y) for x, y in zip(a, b)) / max(len(a), 1); print('PICTURE CHANGED BY %.1f' % changed)
sys.exit(k >= 0 or 'shaders are ready' not in text or ('legacy' not in FIRST and 'reading the game through' not in text) or '>traced' not in report or changed < 5)   # a crash, no ray tracing, or a picture that looks as before
