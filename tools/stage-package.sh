#!/usr/bin/env bash
# license:GPLv3+
# Stage a runnable core package: <out>/vpinball_libretro.so + <out>/vpinball/{libvpinball.so, runtime libs, assets, scripts, docs}
# usage: tools/stage-package.sh <vpx-build-dir (with libvpinball.so)> <vpx-source-dir> <out-dir> [runtime-libs-platform (default linux-x64; android-arm64-v8a)] [core-build-dir (default <repo>/build)]
set -euo pipefail
build=$(realpath "$1"); src=$(realpath "$2"); out=$3
core_build=${5:-$(dirname "$0")/../build}
platform=${4:-linux-x64}
mkdir -p "$out/vpinball"
cp -a "$core_build/vpinball_libretro.so" "$out/"
cp -a "$build/libvpinball.so" "$out/vpinball/"
cp -a "$src"/third-party/runtime-libs/$platform/*.so* "$out/vpinball/"
for d in assets scripts docs; do
  rm -rf "$out/vpinball/$d"
  if [ -d "$build/$d" ]; then cp -a "$build/$d" "$out/vpinball/$d"; else cp -a "$src/${d/assets/src\/assets}" "$out/vpinball/$d" 2>/dev/null || cp -a "$src/src/$d" "$out/vpinball/$d"; fi
done
# Static plugins look for their assets beside libvpinball.so (their "plugin path"), not in plugins/<name>/assets as the standalone app's dynamic ones do:
# FlexDMD's fonts and colour tables go in with the engine's own assets (no file name clashes: checked by cp -n below)
if [ -d "$src/plugins/flexdmd/assets" ]; then cp -a -n "$src/plugins/flexdmd/assets/." "$out/vpinball/assets/"; fi
echo "staged in $out"; du -sh "$out"
