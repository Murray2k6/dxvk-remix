"""The ARM library and an ARM program that stands for a game, run on a PC processor through Google's translator. That translator cannot start a
graphics layer in an app, so the program calls the wrapper itself. The calls to OpenGL have to be caught, and the picture has to be traced."""
import os, sys
sys.path.insert(0, os.path.dirname(__file__)); from phone import *
D = '/data/local/tmp/tr'; print(sh(f'mkdir -p {D}; getprop ro.product.cpu.abilist; ls /system/bin | grep -i translation; ls /system/bin/arm64'))
for f in ('gles_demo_arm', 'mobile/build/libRemixPlusMobile.so'): print(adb('push', f, D)[-100:])
runner = sh('ls /system/bin/*program_runner*arm64* | head -1').strip(); sh(f'chmod 755 {D}/gles_demo_arm'); bad = []
sh(f'printf "rtx.resolutionScale = 1\\nmobile.syncPresent = True\\nmobile.autoResolution = 0\\nmobile.logDraws = True\\n" > {D}/c.conf')
def pixels(f): b = open(f, 'rb').read(); return b[len(b) - 640 * 360 * 3:]
for scene in ('mvp', 'unity', 'blocks'):
    for remix in ('', 'REMIX=1'):
        adb('logcat', '-c'); out = f'{scene}{"-traced" if remix else ""}.ppm'; game = 'REMIX_MOBILE_GAME=com.candyrufusgames.survivalcraft2' if scene == 'blocks' else ''
        print(scene, remix, sh(f'cd {D}; {remix} {game} REMIX_MOBILE_CONF={D}/c.conf {runner} {D}/gles_demo_arm {D}/gles_demo_arm {scene} 16 {D}/{out}; echo exit $?', timeout=900)[-600:]); adb('pull', f'{D}/{out}', out)
        text = log('RemixMobile|F/DEBUG|F/libc'); print(text[:5000])
        if remix and 'calls caught' not in text: bad.append(scene + ': nothing caught')
    if not (os.path.exists(f'{scene}.ppm') and os.path.exists(f'{scene}-traced.ppm')): bad.append(scene + ': no picture'); continue
    subprocess.run(['convert', f'{scene}.ppm', f'{scene}-traced.ppm', '+append', '-quality', '80', f'{scene}.jpg']); data = base64.b64encode(open(f'{scene}.jpg', 'rb').read()).decode(); [print('IMG', f'{scene}.png', data[i:i + 4000]) for i in range(0, len(data), 4000)]
    a, b = pixels(f'{scene}.ppm'), pixels(f'{scene}-traced.ppm'); share = sum(max(abs(x - y) for x, y in zip(a[i:i + 3], b[i:i + 3])) > 12 for i in range(0, len(a), 3)) / (len(a) / 3); print(f'RESULT {scene}: {share:.0%} of the picture is traced')
    if share < 0.3: bad.append(scene + ': not traced')
print('BAD', bad); sys.exit(bool(bad))
