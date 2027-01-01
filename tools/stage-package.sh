#!/usr/bin/env bash
# license:GPLv3+
# Stage a runnable core package: <out>/vpinball_libretro.so + <out>/vpinball/{libvpinball.so, runtime libs, assets, scripts, docs}
# usage: tools/stage-package.sh <vpx-build-dir (with libvpinball.so)> <vpx-source-dir> <out-dir>
set -euo pipefail
build=$(realpath "$1"); src=$(realpath "$2"); out=$3
core_build=$(dirname "$0")/../build
mkdir -p "$out/vpinball"
cp -a "$core_build/vpinball_libretro.so" "$out/"
cp -a "$build/libvpinball.so" "$out/vpinball/"
cp -a "$src"/third-party/runtime-libs/linux-x64/*.so* "$out/vpinball/"
for d in assets scripts docs; do
  rm -rf "$out/vpinball/$d"
  if [ -d "$build/$d" ]; then cp -a "$build/$d" "$out/vpinball/$d"; else cp -a "$src/${d/assets/src\/assets}" "$out/vpinball/$d" 2>/dev/null || cp -a "$src/src/$d" "$out/vpinball/$d"; fi
done
echo "staged in $out"; du -sh "$out"
