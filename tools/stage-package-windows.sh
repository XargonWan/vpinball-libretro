#!/usr/bin/env bash
# license:GPLv3+
# Stage a runnable Windows core package (MinGW/UCRT64 build):
#   <out>/vpinball_libretro.dll + <out>/vpinball/{vpinball.dll, runtime DLLs, assets, scripts, docs}
# Same layout as tools/stage-package.sh, so tools/make-release-zip.sh packs it unchanged.
# usage: tools/stage-package-windows.sh <vpx-build-dir (with vpinball.dll)> <vpx-source-dir> <out-dir>
set -euo pipefail
build=$(realpath "$1"); src=$(realpath "$2"); out=$3
core_build=$(dirname "$0")/../build
mkdir -p "$out/vpinball"
cp -a "$core_build/vpinball_libretro.dll" "$out/"
cp -a "$build/vpinball.dll" "$out/vpinball/"
# engine runtime: SDL3, FreeImage, FFmpeg, PinMAME, DMD/DOF libraries, winevbs and the MinGW runtime (from external.sh)
cp -a "$src"/third-party/runtime-libs/windows-mingw-x64/*.dll "$out/vpinball/"
cp -a "$src"/third-party/runtime-libs/windows-mingw-x64/pinmame-whatsnew.txt "$out/vpinball/" 2>/dev/null || true
for d in assets scripts docs; do
  rm -rf "$out/vpinball/$d"
  if [ -d "$build/$d" ]; then cp -a "$build/$d" "$out/vpinball/$d"; else cp -a "$src/src/$d" "$out/vpinball/$d"; fi
done
# Static plugins look for their assets beside the engine library (not in plugins/<name>/assets)
if [ -d "$src/plugins/flexdmd/assets" ]; then cp -a -n "$src/plugins/flexdmd/assets/." "$out/vpinball/assets/"; fi
echo "staged in $out"; du -sh "$out"
