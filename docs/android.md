# Android arm64-v8a (Meta Quest 3)

Status: **builds and links in CI; never run on a device.** Do not read the asset as "works on Quest".

## What is built
`.github/workflows/android.yml` (ubuntu-24.04 + the runner's NDK 27): applies `patches/`, runs upstream's `platforms/android-arm64-v8a/external.sh`
(SDL3, BGFX, PinMAME, FFmpeg, ...), builds `libvpinball.so` with `-DPLATFORM=android -DARCH=arm64-v8a -DBUILD_LIBVPINBALL=ON`
(upstream's own mobile-library target, *without* the Java/JNI binding), builds the core with the NDK CMake toolchain (API 33),
and packs `vpinball_libretro_android.so.zip`: `vpinball_libretro_android.so` (goes to cores/) + `system/vpinball/` (libvpinball.so, SDL3, BGFX deps, PinMAME, FFmpeg, ... all with `RUNPATH=$ORIGIN`, assets/, scripts/, docs/).
On a `v*` tag the asset is attached to the release (`gh release create || gh release upload --clobber`).

Verified by CI: everything compiles and links; the core exports the `retro_*` API; libvpinball exports the `VPinball*` C API.
NOT verified: loading, SDL/BGFX init, rendering, audio, input, performance: nothing ran on Android.

## The hard problem: VPX needs no Activity, SDL3 does
Upstream's Android build is the *app* flavour: `SDLActivity` (Java) owns the window; SDL3's Android video driver
(`SDL_androidwindow.c`, SDL at `SDL_SHA` of `platforms/config.sh`) calls `Android_WaitActiveAndLockActivity()` and `Android_JNI_GetNativeWindow()`
in `SDL_CreateWindow` (it fails or blocks without SDLActivity), and VPX reads `SDL_PROP_WINDOW_ANDROID_WINDOW_POINTER` to create the BGFX swapchain.
Inside RetroXR's Godot Activity none of that exists. What the code allows:

1. **Window / ANativeWindow: solvable, done in patch 0011 (untested).** SDL3's `offscreen` video driver (compiled on every platform) creates in-memory windows. The core sets
   `SDL_VIDEODRIVER=offscreen`. With the hint `VPX_NO_PRESENT=1` (already set by the core) patch 0011 makes BGFX initialise with `swapChain.nwh = nullptr`
   (headless Vulkan, the same mode upstream already uses for its native Quest XR player: `RenderDevice.cpp`, `init.swapChain.nwh = nullptr` under `g_isAndroid`), and the Android render loop no longer
   discards frames when there is no `ANativeWindow`. Frames are rendered to the offscreen capture target and read back with `VPinballCaptureFrame` (patches 0004/0009), like on Linux.
   Unknown until run: whether headless BGFX/Vulkan initialises on Quest's driver without a surface (the desktop code notes that some backends need a surface to report capabilities) and how fast CPU readback is there.
2. **JNI: partly handled, unverified.** SDL3 stores its `JavaVM` in `JNI_OnLoad`, which Android runs only for `System.loadLibrary`, not for a `dlopen()` of the engine.
   The core calls SDL3's `JNI_OnLoad` itself with the VM from `JNI_GetCreatedJavaVMs` (`android_sdl_setup_jni`). SDL's JNI helpers look up `org.libsdl.app.*` classes that do not exist in the Godot app:
   anything that uses them (`SDL_GetPrefPath`, Android audio device enumeration, clipboard, ...) will fail. Audio uses the SDL `dummy` driver (copy sent to the core), so it should not need them; path lookups go through `VPX_APP_PATH`/`XDG_DATA_HOME` - not verified.
3. **Separate Vulkan instance.** BGFX creates its own VkInstance/VkDevice next to Godot's: works in principle, doubles GPU memory use; sharing Godot's device would need a bigger patch (the XR path does `init.platformData.context`), not attempted.
4. **Loading the engine.** The engine folder must be on a filesystem that allows `dlopen` (app-private storage, not shared storage mounted `noexec`). `libvpinball.so` finds its libs through `RUNPATH=$ORIGIN`.
   Bionic has no `RTLD_DEEPBIND` (defined as 0): SDL3 symbol clashes with the frontend are not expected on Android (the frontend does not link SDL3), not verified.
5. **16 KB page size / Quest OS libraries**: upstream's scripts already pass `max-page-size=16384` for FFmpeg; not checked for other libs.

Expected first failure points on a device, in order: `dlopen` of libvpinball (missing library), `VPinballAppInit` (SDL offscreen driver + JNI), BGFX headless Vulkan init, first `CaptureFrame`.

## Files
- `patches/0011-build-libvpinball-for-android-headless.patch`: `BUILD_LIBVPINBALL` on Android (no JNI binding, `RUNPATH=$ORIGIN`, no desktop-host mode), headless BGFX under `VPX_NO_PRESENT`.
- `src/libretro.cpp`: `#ifdef __ANDROID__` only (logcat, JNI setup, offscreen video driver, `RTLD_DEEPBIND` fallback); Linux code unchanged.
- `tools/stage-package.sh`, `tools/make-release-zip.sh`: optional extra arguments (Linux usage unchanged).
