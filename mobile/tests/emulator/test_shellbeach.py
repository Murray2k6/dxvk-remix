"""Shell Beach, our own game, played with fingers: as it is, then the copy with Remix Plus on Vulkan and on OpenGL ES."""
import os, re, sys, time, subprocess, glob
sys.path.insert(0, os.path.dirname(__file__)); from phone import *
APP, GAME = 'remixplus.mobile.app', 'remixplus.shellbeach'; COPY = GAME + '.remixplus'
print(adb('install', '-g', 'ShellBeach.apk'), adb('install', '-g', 'app.apk'), sh(f'pm grant {APP} android.permission.WRITE_SECURE_SETTINGS; appops set {APP} REQUEST_INSTALL_PACKAGES allow'))
w, h = map(int, sh('wm size').split()[-1].split('x')); LONG, SHORT = max(w, h), min(w, h)
def turn(sideways): sh(f'settings put system accelerometer_rotation 0; settings put system user_rotation {int(sideways)}'); time.sleep(2)
def start(game): sh(f'am start -n {game}/android.app.NativeActivity')
def walk(ms=2500): sh(f'input swipe {LONG // 4} {SHORT * 3 // 4} {LONG // 4} {SHORT // 2} {ms}')
def game_log(): return log('ShellBeach|RemixMobile|AndroidRuntime|F/DEBUG|F/libc|ANR in')
turn(True); start(GAME); time.sleep(12); shot('title'); walk(); shot('walked'); time.sleep(1); shot('before'); print('WITHOUT', game_log()[-2500:]); before_ok = 'VULKAN runs' in game_log()
sh(f'input tap {LONG * 92 // 100} {SHORT * 6 // 100}'); time.sleep(3); start(GAME); time.sleep(10); shot('opengl'); print('OPENGL', game_log()[-1500:]); gl_ok = 'OPENGL runs' in game_log(); sh(f'am force-stop {GAME}'); turn(False)
def find(text):
    for _ in range(6):
        if tap(text, 5): return True
        sh(f'input swipe {w // 2} {h * 3 // 4} {w // 2} {h // 3} 500'); time.sleep(1)
    return False
sh(f'am start -n {APP}/.MainActivity'); time.sleep(8); find('Shell Beach.*Install') or sys.exit(1); time.sleep(1); shot('sheet'); find('Install a copy') or sys.exit(1); until(lambda: any(t == 'Install' for t, _ in nodes()), 60)
tap('Install|Continue', 60, True); until(lambda: COPY in sh(f'pm list packages {COPY}'), 90); time.sleep(4); shot('installed')
uid = sh(f'stat -c %u /data/data/{COPY}').strip(); sh(f'printf "rtx.resolutionScale = 0.5\\nmobile.logDraws = True\\n" > /data/data/{COPY}/remix_mobile.conf; chown {uid}:{uid} /data/data/{COPY}/remix_mobile.conf; restorecon /data/data/{COPY}/remix_mobile.conf')
adb('logcat', '-c'); find('Shell Beach.*Remix.*'); time.sleep(1); shot('copy-sheet'); find('Play with Remix Plus') or sys.exit(1); turn(True); time.sleep(60); shot('vulkan-remix'); walk(4000); time.sleep(20); shot('vulkan-remix-walked')
vulkan = game_log(); print('VULKAN', vulkan[:7000], '\nLAST', vulkan[-1500:]); symbols(vulkan)
adb('logcat', '-c'); sh(f'input tap {LONG * 92 // 100} {SHORT * 6 // 100}'); time.sleep(4); start(COPY); time.sleep(60); walk(4000); time.sleep(20); shot('opengl-remix'); opengl = game_log(); print('OPENGL', opengl[:6000], '\nLAST', opengl[-1500:]); symbols(opengl)
turn(False); report = sh(f'cat /data/data/{APP}/shared_prefs/reports.xml'); print('REPORT', report.replace('&#10;', '\n')[-6000:])
def small(name): return subprocess.run(['convert', glob.glob(os.environ.get('SHOTS', 'shots') + '/*-' + name + '.png')[0], '-resize', '60x27!', '-depth', '8', 'rgb:-'], capture_output=True).stdout
def change(a, b): a, b = small(a), small(b); return sum(abs(x - y) for x, y in zip(a, b)) / max(len(a), 1)
result = {'without remix, vulkan': before_ok, 'without remix, opengl': gl_ok, 'vulkan runs': 'VULKAN runs' in vulkan, 'vulkan is watched': 'reading the game through' in vulkan, 'opengl runs': 'OPENGL runs' in opengl, 'no crash': 'F/DEBUG' not in vulkan + opengl, 'vulkan picture': change('before', 'vulkan-remix-walked') > 5, 'opengl picture': change('before', 'opengl-remix') > 5}
print('RESULT', result, change('before', 'vulkan-remix-walked'), change('before', 'opengl-remix')); sys.exit(not all(result.values()))
