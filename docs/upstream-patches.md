# Upstream VPX patches

## Applied
### 0001-build-libvpinball-as-shared-library-on-linux.patch
New CMake option `BUILD_LIBVPINBALL` (linux only, default OFF: the standalone build is unchanged).
It builds `libvpinball.so` from the existing mobile library target, with plugins linked statically.
- `VPinballLib_C.cpp`: SDL main callbacks skipped under `VPX_LIB_NO_SDL_MAIN` (a host must own `main`).
- Library links `libbgfx.so` (no separate bx/bimg on linux), adds `dl`/`pthread`.
- `platforms/linux-x64/external.sh`: libmysofa built with `-fPIC` (needed to link a shared object).
- Verified: builds (Release, RENDERER=BGFX), exports 20 `VPinball*` C functions and no `SDL_App*`, loads and answers `VPinballGetVersionStringFull`. Not yet: init/play (needs patch 2, headless init + step).
- Note: still compiled with `__LIBVPINBALL__`, so `g_isMobile` is true; decoupling is a later patch.

## Planned (from the Milestone 0 analysis):
1. Desktop build of libvpinball without SDL main callbacks / forced mobile mode.
2. C API: headless init, single-step iteration.
3. External HW context or offscreen readback rendering.
4. Injectable simulation clock.
5. Pull-based audio backend.
6. Input injection via InputManager.
7. Configurable root/prefs/PinMAME paths.
8. Synchronous table load/unload.
