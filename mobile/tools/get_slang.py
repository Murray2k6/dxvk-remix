"""Downloads the Slang compiler that the Numos sky's shaders are built with, and prints the path of slangc.
usage: get_slang.py FOLDER"""
import io
import os
import platform
import sys
import tarfile
import urllib.request
import zipfile

VERSION = '2025.10.5'


def main():
    folder = os.path.abspath(sys.argv[1])
    windows = os.name == 'nt'
    system = 'windows' if windows else 'macos' if sys.platform == 'darwin' else 'linux'
    machine = 'aarch64' if platform.machine().lower() in ('arm64', 'aarch64') else 'x86_64'
    out = os.path.join(folder, f'slang-{VERSION}')
    tool = os.path.join(out, 'bin', 'slangc.exe' if windows else 'slangc')
    if not os.path.exists(tool):
        name = f'slang-{VERSION}-{system}-{machine}.' + ('zip' if windows else 'tar.gz')
        url = f'https://github.com/shader-slang/slang/releases/download/v{VERSION}/{name}'
        print(f'Downloading {url}', file=sys.stderr)
        data = io.BytesIO(urllib.request.urlopen(url).read())
        os.makedirs(out, exist_ok=True)
        if windows:
            zipfile.ZipFile(data).extractall(out)
        else:
            tarfile.open(fileobj=data).extractall(out, filter='data')
    print(tool)


main()
