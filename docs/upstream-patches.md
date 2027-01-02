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

### 0002-add-host-driven-appinit-and-appiterate.patch
C API `VPinballAppInit()` / `VPinballAppIterate()` for hosts that own the main loop (no SDL main callbacks):
AppIterate pumps SDL (runs main-thread callbacks queued by table load) then steps the player game loop once.
- Verified with `tools/libvpinball_smoke.py` on Wayland + dummy audio, table `tests/assets/test000-default-table.vpx`:
  INIT_COMPLETE, LOADING, PLAYER_READY, 300 iterations, Stop, PLAYER_CLOSED, clean exit (RESULT PASS).
- Findings: a real display is still required (SDL `offscreen` driver and no display both fail: BGFX init / no video device),
  and assets/fonts are looked up next to the host executable (no configurable root yet). Both feed patches 3 and 7.

### 0003-add-vpx-hide-windows-hint.patch
`SDL_SetHint("VPX_HIDE_WINDOWS","1")` (via `VPinballSetHint`) makes `Window::Show(true)` a no-op, so an embedding host does not get
VPX windows on the user's desktop. Verified: 600 game-loop iterations with hidden Wayland windows, no stall, clean stop (smoke test
with `VPX_HIDE_WINDOWS=1`). NOT verified yet: that frames are actually rendered while hidden, and how to read them (patch 4).

### 0004-add-vpinballcaptureframe-in-memory-frame-readback.patch
`VPinballCaptureFrame(callback, user)`: reuses the asynchronous BGFX screenshot readback of the playfield window but delivers
8 bit sRGBA pixels to a callback (worker thread) instead of writing a file (filenames with the `vpx-host-frame-` prefix are routed to the sink).
- Verified: hidden windows, 900 iterations, 11 frames received, see `docs/vpx-first-frame.png` (real table render, 540x960 portrait).
- Known: readback is a GPU->CPU copy a few frames late (fine for the standard desktop core, not for the Quest/VR path).

### 0005-keep-desktop-behaviour-for-desktop-libvpinball-hosts.patch
`VPX_LIB_DESKTOP_HOST` (set with `BUILD_LIBVPINBALL`): `__LIBVPINBALL__` no longer implies `g_isMobile`, so windows follow the
settings (windowed, configured size) instead of borderless fullscreen and the touch UI is not forced.
The host configures VPX through the ini API before `VPinballPlay`: `Player/PlayfieldFullScreen=0`, `PlayfieldWidth`, `PlayfieldHeight`,
`StartupWizardVersion=1` (no first-run wizard), `NumberOfTimesToShowTouchMessage=0` (no touch hint). Verified: clean 540x960 frames.

### 0006-add-vpx-app-path-hint.patch
`SDL_SetHint("VPX_APP_PATH", dir)` overrides the application path (normally the executable's directory) where VPX looks for
`assets/`, `scripts/` and `docs/`. Needed when the host is not the VPX executable.

### 0007-add-vpinballpushkey-input-injection.patch
`VPinballPushKey(sdlScancode, pressed)` feeds `InputManager::PushButtonEvent` on the keyboard device, so VPX's normal keyboard
bindings apply (LShift/RShift flippers, LCtrl/RCtrl magna, Return launch ball, Z / slash / space nudge, 5 credit, 1 start).
Verified (`VPX_TEST_INPUT=1 tools/libvpinball_smoke.py` on `docs/Nudge Test and Calibration.vpx`): in the left flipper region 0 pixels
change without input, ~1024 when the key is pressed and ~1027 when released. The default test table has an empty script, so it cannot
show flipper movement (the frame looks identical): use a table whose script reacts to the keys.
Analog plunger and nudge are mapped to the launch-ball and nudge keys for now; proper analog axes are a later patch.

### 0008-add-vpinballsetaudiocallback-host-audio-copy.patch
`VPinballSetAudioCallback(cb, user)`: a copy of each opened audio device's final mix (interleaved s16 or f32, rate, channels, source id)
is handed to the host from the SDL audio thread, in `ma_audio_callback_playback__sdl`. VPX still feeds its SDL device, so the host selects
the silent `dummy` SDL driver. Verified with `VPX_TEST_AUDIO=1 tools/libvpinball_smoke.py`: 2 sources (table + backglass), 44100 Hz stereo s16,
~1.2M frames delivered in a run, and RetroArch takes the rate from the core ("Set audio input rate to: 44100 Hz").
NOT verified: non-silent audio. The available test tables (the VPX default table, the calibration tables) contain no sounds, so
the peak is 0; it needs a table with sound assets (none is redistributable in this repo).

### 0009-render-host-frames-offscreen-without-presenting.patch
Measured problem (`tools/libvpinball_capture_latency.py`): with VPX's window-backbuffer readback and a hidden Wayland window the renderer is
throttled by the compositor (no frame callbacks): 3 fps, ~310 ms per capture. The same test with a visible window gives 60 fps / 32 ms.
Fix: `VPinballCaptureFrame` renders the playfield to VPX's existing offscreen capture target (`EnableCapturePlayfieldOutput`, plain RGBA8)
and reads that target back, and the hint `VPX_NO_PRESENT=1` makes the desktop render loop submit frames without presenting to the window
(and service screenshot/readback requests itself, advancing `m_lastPresentFrameIdx`). Result: ~11 ms per capture, hundreds of captures per second.
Verified with the smoke test (input + audio path + clean 540x960 frame, checked by eye) and 3 load/run/unload cycles in one process
(`tools/libretro_host_test.cpp`: 0.9 s load, 170-245 real frames per 1500 runs of 2 ms, no crash, RESULT PASS).

### 0010-add-vpinballappshutdown.patch
`VPinballAppShutdown()` calls `VPX::Window::ShutdownSharedWindows()`. VPX keeps its windows between plays and destroys them only when the
app object dies; in a host process they were destroyed at exit, where `~Window` waits on the SDL main thread and deadlocks (found when the
RetroXR test suite never exited after the test finished: gdb showed `exit` -> `VPX::Window::~Window` -> `SDL_RunOnMainThread`). The core calls it on unload,
so no window or video subsystem outlives the content. Verified: 3 load/unload cycles in `libretro_host_test` (process exits), and 2 rounds in RetroXR.

### 0013-build-libvpinball-as-dll-on-windows-mingw.patch
`BUILD_LIBVPINBALL` also for `-DPLATFORM=windows-mingw -DARCH=x64` (MSYS2 UCRT64, GCC): `vpinball.dll` from the same library target as Linux, plugins static.
Toolchain choice: MinGW/UCRT64, not MSVC. The library target is the mobile/Linux one (GCC-style flags, static plugins, `VPX_LIB_SOURCES`); the MSVC `windows` platform
only has the editor / standalone player targets, and its dependencies (`platforms/windows-x64/external.sh`) are MSVC static libs. `windows-mingw-x64/external.sh` builds
everything the library needs (BGFX static, SDL3/FreeImage/FFmpeg/PinMAME/... as DLLs with import libraries, libwinevbs).
- Link list uses the `*64` names of that platform (`bgfx64`, `SDL364`, `pinmame64`, ...), `WINBOOL=int`, `WIN32_LEAN_AND_MEAN`, `NOMINMAX`, the wine `msvcrt` include dir and no `__WINESRC__`, like the platform's player target; output is `vpinball.dll` (no `lib` prefix); OpenXR is left out (`-DENABLE_XR=OFF`).
- `WebServer.cpp`: the companion web server (POSIX: dirent, getifaddrs, gmtime_r) is stubbed out on Windows; `src/core/main.cpp` (the player's main) is left out of the library sources.
- LTO is off for this library (the LTO link reports duplicate linkonce `CComObject<...>` thunks with MinGW).
- `VPINBALLAPI` is `dllexport` on `_WIN32` (was `_MSC_VER` only: with GCC it would have been `visibility`, which MinGW ignores).
- The engine's DLLs (SDL3, FFmpeg, PinMAME, ...) are the ones `external.sh` puts in `third-party/runtime-libs/windows-mingw-x64`; `tools/stage-package-windows.sh` ships them beside `vpinball.dll`.
- Verified: see `.github/workflows/windows.yml` (builds, exports `VPinball*`, loads the engine and core DLLs without a GPU). NOT verified: rendering/audio/input at runtime on Windows (no Windows GPU available here).
- Known: VPX's preferences live in the roaming AppData folder on Windows (SDL pref path), the core cannot redirect them to the frontend's save directory; the process code page must be UTF-8 for non-ASCII paths (the manifest of an EXE, not of a DLL, decides that).

## Core status (src/libretro.cpp)
The core dlopens `<core dir>/vpinball/libvpinball.so` (`tools/stage-package.sh` builds that layout), uses `RTLD_DEEPBIND`
(RetroArch links SDL2, whose `SDL_*` symbols would otherwise capture libvpinball's SDL3 calls), puts VPX preferences under the
frontend save directory (`XDG_DATA_HOME`), and shows the playfield frames read back with `VPinballCaptureFrame`.
Reload in the same process verified with `tools/libretro_host_test.cpp` (3 cycles). Verified with RetroArch (null drivers, SDL on Wayland): table starts, frames arrive (`docs/retroarch-frame.png`), clean unload, exit code 0.
Input: the core maps the pad to those keys (`push_input`); that mapping is not exercised by an automated test yet (RetroArch null input). Audio: the core queues each source's mix and sums them per `retro_run`, reporting the device rate (44100 Hz) to the frontend. Core option `vpinball_view_size` (portrait and landscape sizes, applied at load; verified 1280x720 and 540x960). NOT done yet: release packaging, verified CI.

## Planned (from the Milestone 0 analysis):
1. Desktop build of libvpinball without SDL main callbacks / forced mobile mode.
2. (done in 0002) C API single-step iteration. Still open: headless/offscreen init.
3. External HW context or offscreen readback rendering.
4. Injectable simulation clock.
5. Pull-based audio backend.
6. Input injection via InputManager.
7. Configurable root/prefs/PinMAME paths.
8. Synchronous table load/unload.

### 0012-add-vpinballcaptureframes-ancillary-displays.patch
`VPinballSetAncillaryCapture(window, w, h)` (before `VPinballPlay`) makes an ancillary output (1 backglass, 2 score view, 3 topper) an offscreen
capture output, the others being disabled; `VPinballCaptureFrames(mask, cb, user)` reads the chosen windows back in one batch and calls
`cb(window, rgba, w, h, user)` per window. The host frame sink of `RenderDevice` now also gets the request's name, which carries the window.
- Verified: backglass frames arrive (`docs/sections.md`). Not verified: content in the ancillary displays (no test table has any), score view and topper frames.

