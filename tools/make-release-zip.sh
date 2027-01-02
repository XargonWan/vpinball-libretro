#!/usr/bin/env bash
# license:GPLv3+
# Builds the release asset RetroXR's core downloader takes: vpinball_libretro.so.zip holding
#   vpinball_libretro.so            (goes to cores/)
#   system/vpinball/...             (the engine: libvpinball.so, its libraries, assets, scripts, docs; goes to system/)
# usage: tools/make-release-zip.sh <staged-dir (from stage-package.sh)> <out.zip> [core-file-name-in-zip (default vpinball_libretro.so; Android: vpinball_libretro_android.so)]
set -euo pipefail
staged=$(realpath "$1"); out=$(realpath -m "$2"); core=${3:-vpinball_libretro.so}
tmp=$(mktemp -d); trap 'rm -rf "$tmp"' EXIT
mkdir -p "$tmp/system"
cp -a "$staged/vpinball_libretro.so" "$tmp/$core"
cp -a "$staged/vpinball" "$tmp/system/vpinball"
rm -f "$out"; (cd "$tmp" && zip -qr9 "$out" .)
unzip -l "$out" | tail -1
