#!/usr/bin/env bash
# license:GPLv3+
# Builds the release asset RetroXR's core downloader takes: vpinball_libretro.so.zip (Linux) or vpinball_libretro.dll.zip (Windows) holding
#   vpinball_libretro.so | vpinball_libretro.dll   (goes to cores/)
#   system/vpinball/...                            (the engine: libvpinball.so | vpinball.dll, its libraries, assets, scripts, docs; goes to system/)
# usage: tools/make-release-zip.sh <staged-dir (from stage-package[-windows].sh)> <out.zip> [core-file-name-in-zip (default: the staged core's own name; Android: vpinball_libretro_android.so)]
set -euo pipefail
staged=$(realpath "$1"); out=$(realpath -m "$2"); core=${3:-}
tmp=$(mktemp -d); trap 'rm -rf "$tmp"' EXIT
mkdir -p "$tmp/system"
for c in vpinball_libretro.so vpinball_libretro.dll; do
  [ -e "$staged/$c" ] && cp -a "$staged/$c" "$tmp/${core:-$c}"
done
cp -a "$staged/vpinball" "$tmp/system/vpinball"
rm -f "$out"
if command -v zip >/dev/null; then
  (cd "$tmp" && zip -qr9 "$out" .)
  unzip -l "$out" | tail -1
else # Windows runners: no zip in Git Bash, 7-Zip is there
  (cd "$tmp" && 7z a -tzip -mx=9 "$(cygpath -w "$out" 2>/dev/null || echo "$out")" . >/dev/null)
  7z l "$(cygpath -w "$out" 2>/dev/null || echo "$out")" | tail -3
fi
