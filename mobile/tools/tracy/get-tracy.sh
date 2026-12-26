#!/bin/bash
# Builds tracy-capture and tracy-report on Linux, from the version of Tracy that src/tracy is.
# usage: tools/tracy/get-tracy.sh FOLDER     prints the folder with the two programs
# Needs git, CMake, Ninja, pkg-config, libcapstone-dev and libtbb-dev.
set -e
here=$(cd "$(dirname "$0")" && pwd)
mkdir -p "$1"; folder=$(cd "$1" && pwd)
[ -d "$folder/source" ] || git clone -q --depth 1 -b v0.8 https://github.com/wolfpld/tracy "$folder/source" >&2
cmake -S "$here" -B "$folder/build" -G Ninja -DCMAKE_BUILD_TYPE=Release -DTRACY_DIR="$folder/source" > /dev/null
cmake --build "$folder/build" >&2
echo "$folder/build"
