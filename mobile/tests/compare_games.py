#!/usr/bin/env python3
"""Shows what a change does to each game, so that a fix for one game cannot quietly change another.

usage: tests/compare_games.py BEFORE AFTER OUT [--tools FOLDER] [--meant GAMES] [--only GAMES]

BEFORE and AFTER are build folders. Every test game runs with both libraries, each with settings of its own. The pictures are compared, and
with Tracy's tools (tools/tracy/get-tracy.sh) also the time of each pass. The exit code is 1 when a game that the change was not meant for
looks different or got slower. --meant takes names with commas, or "all". See docs/Profiling.md.
"""
import argparse, json, os, subprocess, sys

# Each one stands for games that hand over their scene in the same way. Add one here for every kind of game that needs a fix.
GAMES = {
    'unity':        dict(scene='unity', about='Unity: a view-projection matrix, a skinned character'),
    'uniforms':     dict(scene='ubo', about='uniform buffers, as in Unreal'),
    'one-matrix':   dict(scene='mvp', about='one matrix for object and camera'),
    'hand':         dict(scene='mvp', env=dict(REMIX_DEMO_HAND='1'), about='a held item, drawn with a camera of its own'),
    'left-handed':  dict(scene='mvp', env=dict(REMIX_DEMO_HAND='1', REMIX_DEMO_MIRRORED='1'), about='a mirrored world'),
    'textures':     dict(scene='textures', frames=24, about='texture arrays, atlases, textures that the game draws'),
    'clouds':       dict(scene='unity', env=dict(REMIX_DEMO_CLOUDS='1'), about='a see-through layer over the scene'),
    'web-view':     dict(scene='mvp', env=dict(REMIX_DEMO_WINDOW='WebThread'), about='a second window, such as an ad'),
    'streamed':     dict(scene='psp', frames=24, env=dict(REMIX_MOBILE_GAME='org.ppsspp.ppsspp'), about='an emulator that sends everything again for each frame and draws into an image of its own'),
    'pixels':       dict(scene='psp', frames=24, env=dict(REMIX_MOBILE_GAME='org.ppsspp.ppsspp', REMIX_DEMO_PIXELS='1'), about='the same, with a shader that places the picture in pixels'),
    'blocks':       dict(scene='blocks', frames=24, env=dict(REMIX_MOBILE_GAME='com.candyrufusgames.survivalcraft2'), about='a block world, drawn around a point that moves with the player'),
    'no-ray-tracing-hardware': dict(scene='unity', env=dict(REMIX_MOBILE_SOFT='1'), about='a phone without ray tracing'),
    'old-gpu':      dict(scene='unity', env=dict(REMIX_MOBILE_SOFT='2'), about='a phone that also has few storage images'),
}
FRAMES = 12
# A light of its own, so that a change of the usual one does not look like a change of every game.
LIGHT = 'rtx.fallbackLightDirection = -0.2, -1, 0.4\nrtx.fallbackLightRadiance = 1.6, 1.8, 2\nmobile.skyZenith = 0.20, 0.35, 0.65\nmobile.skyHorizon = 0.55, 0.62, 0.70\n'
CHANGED_PIXELS = 0.1    # percent of the picture that may differ
SLOWER, SLOWER_MS = 1.5, 3    # a machine that others share is not exact, so both have to be exceeded


def run(build, demo, name, out, tools):
    """Returns the picture and Tracy's report, or None in the place of the report."""
    game = GAMES[name]
    os.makedirs(out, exist_ok=True)
    conf, picture, trace = (os.path.join(out, f) for f in ('remix_mobile.conf', 'picture.ppm', 'game.tracy'))
    with open(conf, 'w') as f:
        f.write('rtx.resolutionScale = 0.5\nmobile.syncPresent = True\n' + LIGHT + ('mobile.profiler = True\n' if tools else '') + game.get('conf', ''))
    for old in (picture, trace):
        if os.path.exists(old):
            os.remove(old)
    env = dict(os.environ, EGL_PLATFORM='surfaceless', REMIX_MOBILE_CONF=conf, LD_PRELOAD=os.path.join(build, 'libRemixPlusMobilePreload.so'), REMIX_MOBILE_PROFILER_WAIT='10', **game.get('env', {}))
    # A library from before the profiler has nothing to connect to.
    with open(os.path.join(build, 'libRemixPlusMobile.so'), 'rb') as f:
        tools = tools if b'mobile.profiler' in f.read() else ''
    recorder = subprocess.Popen([os.path.join(tools, 'tracy-capture'), '-a', '127.0.0.1', '-f', '-o', trace], stdout=subprocess.DEVNULL) if tools else None
    try:
        done = subprocess.run([demo, game['scene'], str(game.get('frames', FRAMES)), picture], env=env, capture_output=True, text=True, timeout=600)
        if done.returncode or not os.path.exists(picture):
            sys.exit(f'{name}: the game stopped with {done.returncode}\n{done.stdout[-2000:]}{done.stderr[-2000:]}')
        if recorder:
            recorder.wait(60)
    finally:
        if recorder and recorder.poll() is None:
            recorder.kill()
            recorder.wait()
    report = None
    if os.path.exists(trace):
        report = json.loads(subprocess.run([os.path.join(tools, 'tracy-report'), trace], capture_output=True, text=True, check=True).stdout)
    with open(picture, 'rb') as f:
        return f.read(), report


def changed(a, b):
    """The percentage of pixels that differ by more than what rounding does."""
    if len(a) != len(b):
        return 100.0
    if a == b:
        return 0.0
    width, height = map(int, a.split(None, 3)[1:3])
    first = len(a) - width * height * 3
    return 100 * sum(max(abs(a[i] - b[i]), abs(a[i + 1] - b[i + 1]), abs(a[i + 2] - b[i + 2])) > 6 for i in range(first, len(a), 3)) / (width * height)


def times(report):
    out = {f'GPU, {k}': v['median'] for k, v in report['gpu'].items()}
    if 'Hand over the scene' in report['cpu']:
        out['CPU, reading the scene'] = max(0, report['cpu']['Hand over the scene']['median'] - report['cpu'].get('Wait for the GPU', {}).get('median', 0))
    return out


def main():
    p = argparse.ArgumentParser(); p.add_argument('before'); p.add_argument('after'); p.add_argument('out')
    p.add_argument('--tools', default=''); p.add_argument('--meant', default=''); p.add_argument('--only', default='')
    a = p.parse_args(); before, after = os.path.abspath(a.before), os.path.abspath(a.after); tools = os.path.abspath(a.tools) if a.tools else ''
    listed = lambda text: {n.strip() for n in text.replace('\n', ',').split(',') if n.strip()}
    meant, only = listed(a.meant), listed(a.only) or set(GAMES)
    for name in (meant | only) - set(GAMES) - {'all'}:
        sys.exit(f'there is no test game "{name}". There are: {", ".join(GAMES)}')
    bad, lines = [], []
    for name in [n for n in GAMES if n in only]:
        best = [{}, {}]; pictures = [None, None]
        total, slower = [0, 0], False
        # In turns, so that a busy moment of the machine does not count against one side. The fastest of the runs counts.
        for turn in range(6 if tools else 1):
            if turn >= 2 and not slower:
                break
            for side, build in enumerate((before, after)):
                # The game itself is the same program for both.
                pictures[side], report = run(build, os.path.join(after, 'gles_demo'), name, os.path.join(a.out, name, ('before', 'after')[side]), tools)
                for k, v in (times(report) if report else {}).items():
                    best[side][k] = min(v, best[side].get(k, v))
            total = [sum(b.values()) for b in best]
            slower = bool(best[0] and best[1]) and total[1] > total[0] * SLOWER and total[1] > total[0] + SLOWER_MS
        pixels = changed(*pictures); differs = pixels > CHANGED_PIXELS
        verdict = 'same' if not differs and not slower else ' and '.join(['looks different'] * differs + ['slower'] * slower) + (', as meant' if name in meant or 'all' in meant else '')
        clock = f'{total[0]:.1f} -> {total[1]:.1f} ms' if best[0] and best[1] else f'{total[1]:.1f} ms' if best[1] else 'not measured'
        lines.append((name, f'{pixels:.2f}%', clock, verdict))
        print(f'{name}: {pixels:.2f}% of the picture changed, {clock}, {verdict}', flush=True)
        if slower:
            for k in sorted(best[1], key=lambda k: best[0].get(k, 0) - best[1][k])[:3]:
                print(f'    {k}: {best[0].get(k, 0):.2f} -> {best[1][k]:.2f} ms')
        if (differs or slower) and name not in meant and 'all' not in meant:
            bad.append(name)
    table = '| Game | Stands for | Picture changed | Time of a frame | Result |\n|---|---|---|---|---|\n' + ''.join(f'| {n} | {GAMES[n]["about"]} | {p} | {t} | {v} |\n' for n, p, t, v in lines)
    with open(os.path.join(a.out, 'games.md'), 'w') as f:
        f.write(table)
    if bad:
        print(f'\nThis change also affects games that it was not meant for: {", ".join(bad)}.\nFix that, or name them in the commit message when it is right: "Games: {", ".join(sorted(set(bad) | meant))}"')
        sys.exit(1)
    print('\nNo game changed that was not meant to.')


if __name__ == '__main__':
    main()
