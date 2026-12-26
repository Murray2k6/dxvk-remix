"""A few fingers and an eye for a phone behind adb."""
import base64, re, subprocess, time, os
SHOTS = os.environ.get('SHOTS', 'shots'); os.makedirs(SHOTS, exist_ok=True); count = 0
def adb(*a, check=False, timeout=180): r = subprocess.run(['adb', *a], capture_output=True, timeout=timeout); out = (r.stdout + r.stderr).decode('utf-8', 'replace'); assert not check or r.returncode == 0, out; return out
def sh(c, **k): return adb('shell', c, **k)
def shot(name):
    global count; count += 1; path = f'{SHOTS}/{count:02d}-{name}.png'; open(path, 'wb').write(subprocess.run(['adb', 'exec-out', 'screencap', '-p'], capture_output=True).stdout); subprocess.run(['convert', path, '-resize', '900x900>', '-quality', '72', path + '.jpg']); data = base64.b64encode(open(path + '.jpg', 'rb').read()).decode() if os.path.exists(path + '.jpg') else ''; [print('IMG', os.path.basename(path), data[i:i + 4000]) for i in range(0, len(data), 4000)]; print('shot', path, sh('dumpsys activity activities | grep -m1 -E "topResumedActivity|mResumedActivity"').strip()[-90:], flush=True)
def pixel(points):
    raw = subprocess.run(['adb', 'exec-out', 'screencap'], capture_output=True).stdout; w = int.from_bytes(raw[:4], 'little'); return [tuple(raw[16 + (y * w + x) * 4:][:3]) for x, y in points]
def until(done, limit=60, every=1):
    end = time.time() + limit
    while time.time() < end:
        if done(): return True
        time.sleep(every)
    print('GAVE UP after', limit, 's', flush=True); return False
def nodes():
    sh('rm -f /sdcard/u.xml; uiautomator dump /sdcard/u.xml'); xml = sh('cat /sdcard/u.xml')
    return [(t or d, tuple(map(int, b))) for t, d, *b in re.findall(r'text="([^"]*)"[^>]*?content-desc="([^"]*)"[^>]*?bounds="\[(\d+),(\d+)\]\[(\d+),(\d+)\]"', xml)]
def tap(text, wait=20, last=False):
    end = time.time() + wait
    while True:
        seen = nodes()
        if any("responding" in t for t, _ in seen):              # the emulator is slow while Android starts
            for t, b in seen:
                if t == 'Wait': sh(f'input tap {(b[0] + b[2]) // 2} {(b[1] + b[3]) // 2}'); time.sleep(2)
            continue
        hit = [b for t, b in seen if re.fullmatch(text, t, re.I) and b[2] - b[0] > 4 and b[3] - b[1] > 4]   # a button that is scrolled away has no size
        if hit: b = hit[-1 if last else 0]; x, y = (b[0] + b[2]) // 2, (b[1] + b[3]) // 2; sh(f'input tap {x} {y}'); print('tapped', text, x, y, flush=True); time.sleep(1.5); return True
        if time.time() > end: print('NOT FOUND', text, [t for t, _ in seen if t][:40], flush=True); return False
        time.sleep(1)
def log(pattern='RemixMobile'): return '\n'.join(l for l in adb('logcat', '-d', '-v', 'time').split('\n') if re.search(pattern, l))
def symbols(text):                                               # names the functions of the wrapper in a crash
    import glob
    tool = glob.glob(os.environ.get('ANDROID_NDK_LATEST_HOME', '') + '/toolchains/llvm/prebuilt/*/bin/llvm-symbolizer'); lib = 'mobile/build/libRemixPlusMobile.so'; seen = list(dict.fromkeys(re.findall(r'pc ([0-9a-f]+) .*?libRemixPlusMobile', text)))
    if tool and seen and os.path.exists(lib): print('SYMBOLS', subprocess.run([tool[0], '--obj=' + lib, '--demangle', '--output-style=GNU', '-a'] + ['0x' + a for a in seen[:12]], capture_output=True, text=True).stdout[:4000], flush=True)
