# vpinball-libretro

Independent Libretro core for [Visual Pinball X](https://github.com/vpinball/vpinball).
Status: **Milestone 1 skeleton**. The core builds and runs the Libretro lifecycle
with a placeholder frame; VPX itself is not linked yet.

- VPX is pinned as a submodule in `third-party/vpinball` (revision embedded in the build).
- Upstream changes live in `patches/` and are listed in `docs/upstream-patches.md`.
- No save states are advertised (`savestate = false`).

## Build (Linux)
    git submodule update --init
    cmake -B build -DCMAKE_BUILD_TYPE=Release && cmake --build build

## License
Core code: GPLv3+. VPX carries a mixed GPLv3+/legacy license, see `LICENSE.vpinball`.
