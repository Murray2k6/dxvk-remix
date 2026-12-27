"""An ARM game with the ARM wrapper, on an emulator for PC processors. A translator runs both, as in the emulators that people have on a PC."""
import time, os, sys, re
sys.path.insert(0, os.path.dirname(__file__)); from phone import *
APP, FIRST = 'remixplus.mobile.app', 'net.minetest.minetest'; COPY = FIRST + '.remixplus'
print('TRANSLATOR', sh('getprop ro.product.cpu.abilist; getprop ro.dalvik.vm.native.bridge; ls /system/lib64 | grep -iE "translation|houdini|berberis"'))
print(adb('install', '-g', 'luanti.apk')); print(adb('install', '-g', 'app.apk')); print(sh(f'dumpsys package {APP} | grep -i primaryCpuAbi; dumpsys package {FIRST} | grep -i primaryCpuAbi'))
sh(f'pm grant {APP} android.permission.WRITE_SECURE_SETTINGS; appops set {APP} REQUEST_INSTALL_PACKAGES allow')
def at(x, y): sh(f'input tap {int(x / 900 * 1170)} {int(y / 415 * 540)}')
def find(text):
    for _ in range(5):
        if tap(text, 5): return True
        sh('input swipe 585 420 585 180 500'); time.sleep(1)
    return False
def world(game):
    data = f'/sdcard/Android/data/{game}/files/Minetest'; sh(f'mkdir -p {data}/games {data}/worlds'); adb('push', 'minetest_game', f'{data}/games/minetest_game'); adb('push', 'world', f'{data}/worlds/world'); adb('push', 'minetest.conf', f'{data}/minetest.conf'); sh(f'chmod -R 777 /sdcard/Android/data/{game}')
adb('logcat', '-c'); sh(f'am start -n {APP}/.MainActivity'); time.sleep(12); shot('app'); print(log('RemixMobile|F/DEBUG'))
tap('Luanti.*|.*Minetest.*', 40) or sys.exit(1); shot('sheet'); find('Install a copy') or sys.exit(1); until(lambda: any(t == 'Install' for t, _ in nodes()), 90)
tap('Install|Continue', 60, True); until(lambda: COPY in sh('pm list packages'), 90); time.sleep(4); shot('installed'); world(COPY)
# Without the wrapper first, so that a crash of the translator itself is not blamed on it.
adb('logcat', '-c'); start = sh(f'cmd package resolve-activity --brief {COPY}').strip().split('\n')[-1]; print(sh(f'am start -n {start}')); time.sleep(40); shot('without-remix'); print('WITHOUT', 'alive' if sh(f'pidof {COPY}').strip() else 'gone', 'crashed' if 'F/DEBUG' in log('F/DEBUG') else 'no crash'); sh(f'am force-stop {COPY}; am force-stop {APP}')
sh('settings put system accelerometer_rotation 0; settings put system user_rotation 0; input keyevent 3'); time.sleep(5)   # the game leaves the screen on its side
uid = sh(f'stat -c %u /data/data/{COPY}').strip(); sh(f'printf "rtx.resolutionScale = 0.25\\nrtx.pathMaxBounces = 0\\nmobile.logDraws = True\\n" > /data/data/{COPY}/remix_mobile.conf; chown {uid}:{uid} /data/data/{COPY}/remix_mobile.conf; restorecon /data/data/{COPY}/remix_mobile.conf')
adb('logcat', '-c'); sh(f'am start -n {APP}/.MainActivity'); time.sleep(8); shot('app-again'); tap('Luanti Remix.*', 30); find('Play with Remix Plus') or sys.exit(1); time.sleep(40); shot('with-remix')
for i in range(3): at(641, 317); time.sleep(25); shot(f'play-{i}')
text = log('RemixMobile|E/AndroidRuntime|F/DEBUG|F/libc|ANR in|I/libEGL|ndk_translation'); k = text.find('F/DEBUG'); alive = sh(f'pidof {COPY}').strip(); print('LOG', text[:9000]); print('WITH', 'alive' if alive else 'gone', 'crashed' if k >= 0 else 'no crash')
if k >= 0: print(text[k:k + 5000])
sh(f'am start -n {APP}/.MainActivity'); time.sleep(8); report = sh(f'cat /data/data/{APP}/shared_prefs/reports.xml'); [print('REPORT', l) for l in report.replace('&#10;', '\n').split('\n')]
sys.exit(k >= 0 or not alive)
