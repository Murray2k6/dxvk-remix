"""Builds everything the NUMOS sky needs at run time, without writing into submodules/numos.

Usage: build_sky.py --numos DIR --slangc PATH --spirv-opt PATH --shaders DIR --out DIR

Writes to --out:
  sky.pack          the SPIR-V of every pass and the night sky's data, each entry compressed with zlib
  numos_passes.inc  NUMOS's pass table for this SPIR-V (NUMOS_PASS_TABLE_FILE)
  sky_passes.inc    the same table for the passes in --shaders
"""
import argparse
import concurrent.futures
import importlib
import os
import pathlib
import struct
import subprocess
import sys
import zlib

NIGHT_SKY = ('stars.bin', 'milkyway.bin', 'starlight_low.bin', 'moon.bin')
ENTRY = struct.Struct('<48sIII')
# Runs NUMOS's build_shaders.py. The released Slang compilers do not know -zero-initialize, which is in the desktop's own build of Slang.
BUILD = '''import sys
sys.path.insert(0, sys.argv.pop(1))
import build_shaders
build_shaders.FLAGS.remove('-zero-initialize')
sys.exit(build_shaders.main())'''


def forget_source_language(spirv):
    """The NDK's spirv-opt refuses modules that say they were written in Slang."""
    words = list(struct.unpack(f'<{len(spirv) // 4}I', spirv))
    at = 5
    while at < len(words):
        if words[at] & 0xffff == 3:  # OpSource
            words[at + 1] = 0
        at += max(words[at] >> 16, 1)
    return struct.pack(f'<{len(words)}I', *words)


def main():
    ap = argparse.ArgumentParser()
    for name in ('numos', 'slangc', 'spirv-opt', 'shaders', 'out'):
        ap.add_argument('--' + name, required=True, type=pathlib.Path)
    ap.add_argument('--jobs', default=os.cpu_count() or 2, type=int)
    a = ap.parse_args()
    if not (a.numos / 'shaders').is_dir():
        sys.exit(f'{a.numos} is empty. Run: git submodule update --init submodules/numos')
    # Python would otherwise leave its cache in the submodule.
    sys.dont_write_bytecode = True
    tools = a.numos / 'tools'
    sys.path.insert(0, str(tools))
    table = importlib.import_module('gen_pass_table')

    files = []
    for name, extra in (('numos', []), ('sky', ['--src', str(a.shaders)])):
        spirv = a.out / (name + '_spirv')
        build = [sys.executable, '-B', '-c', BUILD, str(tools), '--slangc', str(a.slangc), '--jobs', str(a.jobs), '--out', str(spirv)]
        r = subprocess.run(build + extra, capture_output=True, text=True)
        if r.returncode:
            sys.exit(r.stdout[-6000:] + r.stderr[-3000:])
        # Slang's own output is twice as large, and a phone's driver takes long enough as it is. The binding list has to stay as declared.
        def optimize(p):
            p.write_bytes(forget_source_language(p.read_bytes()))
            subprocess.run([str(a.spirv_opt), '--target-env=vulkan1.2', '--scalar-block-layout', '-O', '--preserve-bindings', str(p), '-o', str(p)], check=True)
        with concurrent.futures.ThreadPoolExecutor(a.jobs) as pool:
            list(pool.map(optimize, sorted(spirv.glob('*.spv'))))
        (a.out / (name + '_passes.inc')).write_text(table.generate(spirv), encoding='utf-8')
        files += [(p.name, p.read_bytes()) for p in sorted(spirv.glob('*.spv'))]
    files += [(n, (a.numos / 'assets' / 'nightsky' / n).read_bytes()) for n in NIGHT_SKY]

    packed = [zlib.compress(data, 9) for _, data in files]
    offset = 4 + ENTRY.size * len(files)
    head = struct.pack('<I', len(files))
    for (name, data), z in zip(files, packed):
        head += ENTRY.pack(name.encode(), offset, len(z), len(data))
        offset += len(z)
    (a.out / 'sky.pack').write_bytes(head + b''.join(packed))
    print(f'sky.pack: {len(files)} files, {offset / 1048576:.1f} MB')


if __name__ == '__main__':
    main()
