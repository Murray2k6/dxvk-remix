#!/bin/bash
# Compiles the code that goes into every patched game.
# usage: app/build_starter.sh ANDROID_JAR OUTPUT.dex
set -e
jar=$(readlink -f "$1"); output=$(readlink -f "$2")
cd "$(dirname "$0")"
t=$(mktemp -d)
trap 'rm -rf "$t"' EXIT
mkdir "$t/classes"
javac -nowarn -source 8 -target 8 -bootclasspath "$jar" -d "$t/classes" $(find starter -name '*.java')
if command -v d8 > /dev/null; then
  d8 --release --min-api 21 --lib "$jar" --output "$t" $(find "$t/classes" -name '*.class')
else
  dalvik-exchange --dex --output="$t/classes.dex" "$t/classes"
fi
cp "$t/classes.dex" "$output"
