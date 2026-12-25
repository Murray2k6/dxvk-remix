import time, os, sys
sys.path.insert(0, os.path.dirname(__file__)); from phone import *
APP, GAME = 'remixplus.mobile.app', 'net.minetest.minetest'
DATA = f'/sdcard/Android/data/{GAME}/files/Minetest'
def world():
    sh(f'mkdir -p {DATA}/games {DATA}/worlds'); print(adb('push', 'minetest_game', f'{DATA}/games/minetest_game')[-120:], adb('push', 'world', f'{DATA}/worlds/world')[-120:], adb('push', 'minetest.conf', f'{DATA}/minetest.conf')[-120:]); sh(f'chmod -R 777 /sdcard/Android/data/{GAME}')
print(adb('install', '-g', 'luanti.apk')); print(adb('install', '-g', 'app.apk'))
print(sh(f'pm grant {APP} android.permission.WRITE_SECURE_SETTINGS; appops set {APP} REQUEST_INSTALL_PACKAGES allow'))
def at(x, y): sh(f'input tap {int(x / 900 * 1170)} {int(y / 415 * 540)}')
world(); sh(f'monkey -p {GAME} -c android.intent.category.LAUNCHER 1'); time.sleep(35); at(641, 317); time.sleep(70); shot('untouched-game'); sh(f'input swipe 700 270 450 330 900'); time.sleep(4); shot('untouched-turned'); sh(f'am force-stop {GAME}')
adb('logcat', '-c'); sh(f'am start -n {APP}/.MainActivity'); time.sleep(20); shot('app'); print(log())
tap('Luanti.*|.*Minetest.*') or sys.exit(1); shot('sheet'); tap('I understand.*'); tap('Install Remix Plus'); time.sleep(12); shot('installing')
tap('OK|Uninstall', 40, True); time.sleep(8); shot('after-uninstall'); tap('Install|Continue', 40, True); time.sleep(15); shot('installed'); print(sh(f'pm path {GAME}'))
world(); adb('logcat', '-c')
uid = sh(f'stat -c %u /data/data/{GAME}').strip()
sh(f'printf "rtx.resolutionScale = 0.4\\nrtx.pathMaxBounces = 1\\nmobile.logDraws = True\\n" > /data/data/{GAME}/remix_mobile.conf; chown {uid}:{uid} /data/data/{GAME}/remix_mobile.conf; restorecon /data/data/{GAME}/remix_mobile.conf')
tap('Luanti.*|.*Minetest.*'); tap('Play with Remix Plus')
def at(x, y): sh(f'input tap {int(x / 900 * 1170)} {int(y / 415 * 540)}')
time.sleep(40); shot('menu'); at(641, 317); print('tapped Play Game', flush=True)
time.sleep(75); shot('world')
def look(dx, dy): sh(f'input swipe 700 270 {700 + dx} {270 + dy} 900'); time.sleep(7)
at(887, 165); time.sleep(5); shot('menu-open'); at(807, 31); time.sleep(4); at(870, 31); time.sleep(5); shot('plain'); look(-250, 60); shot('plain-turned')
at(887, 165); time.sleep(5); at(807, 31); time.sleep(4); at(870, 31); time.sleep(8); shot('traced-turned'); look(250, -60); shot('traced')
report = sh(f'cat /data/data/{APP}/shared_prefs/reports.xml'); [print('REPORT', l) for l in report.replace('&#10;', '\n').split('\n')]
text = log('RemixMobile|AndroidRuntime|F/DEBUG|F/libc|ANR in'); k = text.find('F/DEBUG'); print(text[:3000]); print('CRASH', text[k:k + 5000] if k >= 0 else 'none')
sh(f'am start -n {APP}/.MainActivity'); time.sleep(8); tap('Luanti.*|.*Minetest.*'); shot('app-report')
