// license:GPLv3+
// vpinball-libretro: Libretro core hosting Visual Pinball X (libvpinball).
//
// VPX is loaded at runtime from <core dir>/vpinball/ or <system dir>/vpinball/ (libvpinball.so, its runtime libraries, assets/, scripts/, docs/).
// Windows (MinGW/UCRT64): vpinball.dll and its DLLs in the same layout, loaded with LoadLibraryExW; paths are UTF-8 at the API boundary.
// The core owns no VPX code: it drives libvpinball through its C API (see patches/ for the upstream changes it relies on).
// Current rendering path: VPX renders into a hidden window and the playfield is read back to CPU memory
// (VPinballCaptureFrame), which is the portable baseline for standard frontends.
#include "libretro.h"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <dlfcn.h>
#include <unistd.h>
#endif

#include <atomic>
#include <chrono>
#include <algorithm>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#ifdef __ANDROID__
#include <android/log.h>
#endif

#ifndef RTLD_DEEPBIND
#define RTLD_DEEPBIND 0 // bionic has no symbol-binding control; the engine's SDL3 is found through its own DT_NEEDED entries
#endif

#ifndef VPX_REVISION
#define VPX_REVISION "unknown"
#endif

namespace {

// ---- libvpinball C API (subset, mirrors lib/include/vpinball/VPinballLib_C.h) ----
enum { EV_INIT_COMPLETE, EV_EXTRACT_SCRIPT, EV_LOADING, EV_PLAYER_READY, EV_PLAYER_CLOSED, EV_PLAYER_FAILED, EV_WEB_SERVER, EV_COMMAND };
typedef void (*EventCb)(int, const char *);
typedef void (*RumbleCb)(float, float, unsigned int);
typedef void (*FrameCb)(const void *, unsigned int, unsigned int, void *);
typedef void (*WindowFrameCb)(int, const void *, unsigned int, unsigned int, void *);
typedef void (*AudioCb)(const void *, unsigned int, unsigned int, unsigned int, int, unsigned int, void *);

#ifdef _WIN32
constexpr const char *ENGINE_LIB = "vpinball.dll";
#else
constexpr const char *ENGINE_LIB = "libvpinball.so";
#endif

struct Engine {
  void *handle = nullptr;
  int (*appInit)() = nullptr;
  void (*appIterate)() = nullptr;
  void (*saveString)(const char *, const char *, const char *) = nullptr; // optional
  void (*appShutdown)() = nullptr; // optional: older libvpinball builds lack it
  void (*init)(EventCb, RumbleCb) = nullptr;
  void (*setHint)(const char *, const char *) = nullptr;
  void (*saveInt)(const char *, const char *, int) = nullptr;
  int (*play)(const char *) = nullptr;
  int (*stop)() = nullptr;
  int (*captureFrame)(FrameCb, void *) = nullptr;
  int (*captureFrames)(unsigned, WindowFrameCb, void *) = nullptr; // optional: the ancillary displays
  int (*setAncillaryCapture)(int, int, int) = nullptr;              // optional
  int (*pushKey)(int, int) = nullptr;
  void (*setAudioCallback)(AudioCb, void *) = nullptr;
  bool initialized = false; // VPinballInit may only run once per process
} engine;

retro_environment_t env_cb;
retro_video_refresh_t video_cb;
retro_audio_sample_batch_t audio_batch_cb;
retro_input_poll_t input_poll_cb;
retro_input_state_t input_state_cb;
retro_log_printf_t log_cb;

unsigned VIEW_W = 540, VIEW_H = 960; // set from the core option at load time

// Sections: with the option `vpinball_sections` = all, the frame carries every display of the table, one under the other, each in
// a region whose size follows from the playfield's width W alone (see docs/sections.md):
//   playfield  W x VIEW_H      backglass  W x 3W/4      score view (DMD, segments)  W x W/4      topper  W x W/4
// A display the table does not use is black. The frame is W x (VIEW_H + 5W/4), so a frontend finds the regions from its size.
enum { WIN_PLAYFIELD, WIN_BACKGLASS, WIN_SCOREVIEW, WIN_TOPPER, WIN_COUNT };
bool sections = false;
unsigned region_h(int window) {
  switch (window) {
  case WIN_PLAYFIELD: return VIEW_H;
  case WIN_BACKGLASS: return VIEW_W * 3 / 4;
  default: return VIEW_W / 4;
  }
}
unsigned region_y(int window) {
  unsigned y = 0;
  for (int i = 0; i < window; ++i) y += region_h(i);
  return y;
}
unsigned canvas_h() { return sections ? region_y(WIN_COUNT - 1) + region_h(WIN_COUNT - 1) : VIEW_H; }

// Core options (applied when content is loaded)
void read_options() {
  retro_variable v{"vpinball_view_size", nullptr};
  unsigned w = 540, h = 960;
  if (env_cb && env_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &v) && v.value) {
    unsigned a = 0, b = 0;
    if (sscanf(v.value, "%ux%u", &a, &b) == 2 && a >= 320 && b >= 240 && a <= 4096 && b <= 4096) { w = a; h = b; }
  }
  VIEW_W = w; VIEW_H = h;
  retro_variable sec{"vpinball_sections", nullptr};
  sections = env_cb && env_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &sec) && sec.value && std::string(sec.value) == "all";
}

std::atomic<bool> player_ready{false}, player_failed{false}, player_closed{false};
std::atomic<bool> capture_pending{false};
std::atomic<unsigned> window_frames[4]{};
std::atomic<unsigned> frames_requested{0}, frames_received{0}, request_failures{0};
std::mutex frame_mutex;
std::vector<uint32_t> frame_xrgb; // latest frame, XRGB8888
unsigned frame_w = 0, frame_h = 0;
bool frame_fresh = false;
bool game_loaded = false;

void logf(retro_log_level level, const char *fmt, ...) {
  char buf[1024];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(buf, sizeof(buf), fmt, ap);
  va_end(ap);
  if (log_cb)
    log_cb(level, "[vpinball] %s\n", buf);
  else
    fprintf(stderr, "[vpinball] %s\n", buf);
#ifdef __ANDROID__
  __android_log_write(level == RETRO_LOG_ERROR ? ANDROID_LOG_ERROR : (level == RETRO_LOG_WARN ? ANDROID_LOG_WARN : ANDROID_LOG_INFO), "vpinball", buf);
#endif
}

// Paths cross the libretro/VPX boundary as UTF-8 (POSIX: the native bytes, unchanged)
std::string path_str(const std::filesystem::path &p) {
#ifdef _WIN32
  const auto u = p.u8string();
  return std::string(reinterpret_cast<const char *>(u.data()), u.size());
#else
  return p.string();
#endif
}
std::filesystem::path path_from_utf8(const char *s) {
#ifdef _WIN32
  return std::filesystem::path(std::u8string(reinterpret_cast<const char8_t *>(s)));
#else
  return std::filesystem::path(s);
#endif
}

std::filesystem::path core_dir() {
#ifdef _WIN32
  HMODULE self = nullptr;
  if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, reinterpret_cast<LPCWSTR>(&core_dir), &self)) {
    std::wstring buf(32768, L'\0');
    const DWORD n = GetModuleFileNameW(self, buf.data(), DWORD(buf.size()));
    if (n > 0 && n < buf.size()) return std::filesystem::path(buf.substr(0, n)).parent_path();
  }
#else
  Dl_info info;
  if (dladdr(reinterpret_cast<void *>(&core_dir), &info) && info.dli_fname)
    return std::filesystem::path(info.dli_fname).parent_path();
#endif
  return std::filesystem::current_path();
}

// Environment for the engine: the process environment, also visible to the Win32 API on Windows (SDL reads it from there)
void set_env(const char *name, const char *value) {
#ifdef _WIN32
  _putenv_s(name, value);
  SetEnvironmentVariableA(name, value);
#else
  setenv(name, value, 1);
#endif
}

void on_event(int ev, const char *) {
  switch (ev) {
  case EV_PLAYER_READY: player_ready = true; break;
  case EV_PLAYER_FAILED: player_failed = true; break;
  case EV_PLAYER_CLOSED: player_closed = true; break;
  default: break;
  }
}
void on_rumble(float, float, unsigned int) {}

// Puts a display's RGBA frame in its region of the canvas: fitted whole, centred, black around, averaged 2 x 2 when it is larger.
void put_region(int window, const uint8_t *rgba, unsigned w, unsigned h) {
  const unsigned rw = VIEW_W, rh = region_h(window), ry = region_y(window);
  if (w == 0 || h == 0) return;
  // the scale that fits (fixed point 16.16 of source pixels per destination pixel)
  const uint64_t fit_w = (uint64_t(w) << 16) / rw, fit_h = (uint64_t(h) << 16) / rh;
  const uint64_t step = fit_w > fit_h ? fit_w : fit_h;
  const unsigned dw = unsigned((uint64_t(w) << 16) / step), dh = unsigned((uint64_t(h) << 16) / step);
  const unsigned ox = (rw - dw) / 2, oy = (rh - dh) / 2;
  uint32_t *dst = frame_xrgb.data() + size_t(ry) * rw;
  std::fill(dst, dst + size_t(rw) * rh, 0u);
  for (unsigned y = 0; y < dh; ++y)
    for (unsigned x = 0; x < dw; ++x) {
      unsigned sx = unsigned((uint64_t(x) * step) >> 16), sy = unsigned((uint64_t(y) * step) >> 16);
      unsigned r = 0, g = 0, b = 0, n = 0;
      for (unsigned dy = 0; dy < 2 && sy + dy < h; ++dy)
        for (unsigned dx = 0; dx < 2 && sx + dx < w; ++dx) {
          const uint8_t *p = rgba + (size_t(sy + dy) * w + sx + dx) * 4;
          r += p[0]; g += p[1]; b += p[2]; ++n;
        }
      if (n) dst[size_t(y + oy) * rw + x + ox] = ((r / n) << 16) | ((g / n) << 8) | (b / n);
    }
}

// Called from a VPX worker thread
void on_window_frame(int window, const void *rgba, unsigned w, unsigned h, void *) {
  if (window >= 0 && window < 4) ++window_frames[window];
  {
    std::lock_guard<std::mutex> lock(frame_mutex);
    const uint8_t *p = static_cast<const uint8_t *>(rgba);
    if (!sections) {
      frame_xrgb.resize(size_t(w) * h);
      for (size_t i = 0, n = size_t(w) * h; i < n; ++i, p += 4)
        frame_xrgb[i] = (uint32_t(p[0]) << 16) | (uint32_t(p[1]) << 8) | uint32_t(p[2]);
      frame_w = w;
      frame_h = h;
    } else if (window >= 0 && window < WIN_COUNT) {
      frame_xrgb.resize(size_t(VIEW_W) * canvas_h());
      if (window == WIN_PLAYFIELD && (w != VIEW_W || h != VIEW_H)) {
        // the table's own view may not follow the size asked for: fitted like the others
      }
      put_region(window, p, w, h);
      frame_w = VIEW_W;
      frame_h = canvas_h();
    }
    frame_fresh = true;
  }
  if (window == WIN_PLAYFIELD) {
    ++frames_received;
    capture_pending = false;
  }
}
void on_frame(const void *rgba, unsigned w, unsigned h, void *user) { on_window_frame(WIN_PLAYFIELD, rgba, w, h, user); }

void *engine_sym(const char *name) {
#ifdef _WIN32
  return reinterpret_cast<void *>(GetProcAddress(static_cast<HMODULE>(engine.handle), name));
#else
  return dlsym(engine.handle, name);
#endif
}

template <typename T> bool sym(T &dst, const char *name) {
  dst = reinterpret_cast<T>(engine_sym(name));
  if (!dst) logf(RETRO_LOG_ERROR, "missing symbol %s in libvpinball", name);
  return dst != nullptr;
}

bool load_engine(const std::filesystem::path &dir) {
  if (engine.handle) return true;
  const auto lib = dir / ENGINE_LIB;
#ifdef _WIN32
  // The engine's DLLs (SDL3, FFmpeg, PinMAME, ...) sit beside it: search its folder for them
  engine.handle = LoadLibraryExW(lib.c_str(), nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
  if (!engine.handle) {
    logf(RETRO_LOG_ERROR, "cannot load %s: error %lu", path_str(lib).c_str(), static_cast<unsigned long>(GetLastError()));
    return false;
  }
#else
  // RTLD_DEEPBIND: the frontend may already have its own SDL (RetroArch links SDL2) whose SDL_* symbols would otherwise
  // capture the calls of libvpinball, which is built against the SDL3 shipped next to it
  engine.handle = dlopen(lib.c_str(), RTLD_NOW | RTLD_LOCAL | RTLD_DEEPBIND);
  if (!engine.handle) {
    logf(RETRO_LOG_ERROR, "cannot load %s: %s", lib.c_str(), dlerror());
    return false;
  }
#endif
  if (!(sym(engine.appInit, "VPinballAppInit") && sym(engine.appIterate, "VPinballAppIterate") && sym(engine.init, "VPinballInit") &&
        sym(engine.setHint, "VPinballSetHint") && sym(engine.saveInt, "VPinballSaveValueInt") && sym(engine.play, "VPinballPlay") &&
        sym(engine.stop, "VPinballStop") && sym(engine.captureFrame, "VPinballCaptureFrame") && sym(engine.pushKey, "VPinballPushKey") &&
        sym(engine.setAudioCallback, "VPinballSetAudioCallback"))) {
#ifdef _WIN32
    FreeLibrary(static_cast<HMODULE>(engine.handle));
#else
    dlclose(engine.handle);
#endif
    engine = Engine{};
    return false;
  }
  engine.appShutdown = reinterpret_cast<void (*)()>(engine_sym("VPinballAppShutdown")); // optional
  engine.captureFrames = reinterpret_cast<int (*)(unsigned, WindowFrameCb, void *)>(engine_sym("VPinballCaptureFrames")); // optional
  engine.setAncillaryCapture = reinterpret_cast<int (*)(int, int, int)>(engine_sym("VPinballSetAncillaryCapture"));   // optional
  engine.saveString = reinterpret_cast<void (*)(const char *, const char *, const char *)>(engine_sym("VPinballSaveValueString"));
  return true;
}

#ifdef __ANDROID__
// SDL3 on Android keeps its JavaVM from JNI_OnLoad, which only runs for System.loadLibrary: a plain dlopen() of the engine (this core is
// dlopen()ed by the frontend, and so is libvpinball) never triggers it. Hand SDL the VM the process already has (best effort, see docs/android.md).
void android_sdl_setup_jni() {
  using GetVMs = int (*)(void **, int, int *);
  using OnLoad = int (*)(void *, void *);
  auto get_vms = reinterpret_cast<GetVMs>(dlsym(RTLD_DEFAULT, "JNI_GetCreatedJavaVMs"));
  void *sdl = dlopen("libSDL3.so", RTLD_NOW | RTLD_NOLOAD);
  auto on_load = sdl ? reinterpret_cast<OnLoad>(dlsym(sdl, "JNI_OnLoad")) : nullptr;
  void *vm = nullptr;
  int count = 0;
  if (get_vms && on_load && get_vms(&vm, 1, &count) == 0 && count > 0 && vm) {
    on_load(vm, nullptr);
    logf(RETRO_LOG_INFO, "SDL3 JNI_OnLoad run with the process JavaVM");
  } else
    logf(RETRO_LOG_WARN, "no JavaVM / SDL3 JNI_OnLoad available: SDL3 JNI features (paths, audio devices, ...) may fail");
}
#endif

// ---- input: Libretro pad -> VPX virtual keyboard (SDL_Scancode values, VPX's default keyboard action bindings) ----
constexpr int SC_1 = 30, SC_5 = 34, SC_Z = 29, SC_RETURN = 40, SC_SPACE = 44, SC_SLASH = 56, SC_LCTRL = 224, SC_LSHIFT = 225, SC_RCTRL = 228,
              SC_RSHIFT = 229;
struct KeyBinding {
  int scancode;
  bool down;
} bindings[] = {
    {SC_LSHIFT, false}, // 0 left flipper
    {SC_RSHIFT, false}, // 1 right flipper
    {SC_LCTRL, false},  // 2 left magna-save
    {SC_RCTRL, false},  // 3 right magna-save
    {SC_1, false},      // 4 start
    {SC_5, false},      // 5 add credit
    {SC_RETURN, false}, // 6 launch ball (plunger)
    {SC_Z, false},      // 7 nudge left
    {SC_SLASH, false},  // 8 nudge right
    {SC_SPACE, false},  // 9 nudge up
};
constexpr int ANALOG_THRESHOLD = 0x4000; // half deflection

void push_input() {
  auto pad = [](unsigned id) { return input_state_cb(0, RETRO_DEVICE_JOYPAD, 0, id) != 0; };
  auto analog = [](unsigned index, unsigned axis) { return int(input_state_cb(0, RETRO_DEVICE_ANALOG, index, axis)); };
  const int lx = analog(RETRO_DEVICE_INDEX_ANALOG_LEFT, RETRO_DEVICE_ID_ANALOG_X);
  const int ly = analog(RETRO_DEVICE_INDEX_ANALOG_LEFT, RETRO_DEVICE_ID_ANALOG_Y);
  const int ry = analog(RETRO_DEVICE_INDEX_ANALOG_RIGHT, RETRO_DEVICE_ID_ANALOG_Y);
  const bool want[] = {
      pad(RETRO_DEVICE_ID_JOYPAD_L),      pad(RETRO_DEVICE_ID_JOYPAD_R),     pad(RETRO_DEVICE_ID_JOYPAD_L2),
      pad(RETRO_DEVICE_ID_JOYPAD_R2),     pad(RETRO_DEVICE_ID_JOYPAD_START), pad(RETRO_DEVICE_ID_JOYPAD_SELECT),
      pad(RETRO_DEVICE_ID_JOYPAD_B) || ry > ANALOG_THRESHOLD, // pulling the right stick back launches the ball
      lx < -ANALOG_THRESHOLD,             lx > ANALOG_THRESHOLD,             ly < -ANALOG_THRESHOLD,
  };
  for (size_t i = 0; i < sizeof(bindings) / sizeof(bindings[0]); ++i) {
    if (want[i] != bindings[i].down) {
      bindings[i].down = want[i];
      engine.pushKey(bindings[i].scancode, want[i] ? 1 : 0);
    }
  }
}

void release_input() {
  for (auto &b : bindings)
    if (b.down) {
      b.down = false;
      if (engine.pushKey) engine.pushKey(b.scancode, 0);
    }
}

// ---- audio: VPX mixes and feeds a silent SDL device; a copy of each device's mix is queued here and pulled by retro_run ----
// The SDL dummy device opens at its own default rate (44100 Hz in practice): the core reports that rate and lets the frontend resample.
std::atomic<unsigned> audio_rate{44100};
struct AudioSource {
  unsigned id;
  std::vector<int16_t> fifo; // interleaved stereo
};
std::mutex audio_mutex;
std::vector<AudioSource> audio_sources;

// Called from SDL audio threads
void on_audio(const void *samples, unsigned frames, unsigned channels, unsigned rate, int format, unsigned source, void *) {
  if (channels == 0) return;
  audio_rate = rate; // sample rate of the device VPX opened
  std::lock_guard<std::mutex> lock(audio_mutex);
  AudioSource *src = nullptr;
  for (auto &a : audio_sources)
    if (a.id == source) src = &a;
  if (!src) {
    audio_sources.push_back({source, {}});
    src = &audio_sources.back();
  }
  // keep at most ~4 runs of latency: drop the oldest audio if the frontend does not consume it
  const size_t cap = size_t(rate / 60) * 4 * 2;
  if (src->fifo.size() > cap) src->fifo.erase(src->fifo.begin(), src->fifo.end() - cap / 2);
  for (unsigned f = 0; f < frames; ++f) {
    for (unsigned c = 0; c < 2; ++c) {
      const unsigned ch = c < channels ? c : channels - 1;
      int16_t v;
      if (format == 1) {
        float x = static_cast<const float *>(samples)[f * channels + ch];
        x = x > 1.f ? 1.f : (x < -1.f ? -1.f : x);
        v = static_cast<int16_t>(x * 32767.f);
      } else
        v = static_cast<const int16_t *>(samples)[f * channels + ch];
      src->fifo.push_back(v);
    }
  }
}

// Sums what every source has queued (zero-padded on underrun) into one frame-aligned chunk
void pull_audio(int16_t *out, size_t frames) {
  std::vector<int32_t> acc(frames * 2, 0);
  {
    std::lock_guard<std::mutex> lock(audio_mutex);
    for (auto &a : audio_sources) {
      const size_t n = std::min(a.fifo.size(), frames * 2);
      for (size_t i = 0; i < n; ++i) acc[i] += a.fifo[i];
      a.fifo.erase(a.fifo.begin(), a.fifo.begin() + n);
    }
  }
  for (size_t i = 0; i < frames * 2; ++i) out[i] = static_cast<int16_t>(acc[i] > 32767 ? 32767 : (acc[i] < -32768 ? -32768 : acc[i]));
}

bool wait_for(std::atomic<bool> &flag, double seconds) {
  const auto end = std::chrono::steady_clock::now() + std::chrono::duration<double>(seconds);
  while (!flag && !player_failed && std::chrono::steady_clock::now() < end) {
    engine.appIterate();
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
  }
  return flag;
}

} // namespace

extern "C" {
RETRO_API void retro_set_environment(retro_environment_t cb) {
  env_cb = cb;
  bool no_game = false;
  cb(RETRO_ENVIRONMENT_SET_SUPPORT_NO_GAME, &no_game);
  static const retro_variable vars[] = {
      {"vpinball_sections", "Displays in the frame (restart content to apply); playfield|all"},
      {"vpinball_view_size", "View size (restart content to apply); 540x960|720x1280|1080x1920|960x540|1280x720|1920x1080"},
      {nullptr, nullptr}};
  cb(RETRO_ENVIRONMENT_SET_VARIABLES, const_cast<retro_variable *>(vars));
  retro_log_callback l;
  if (cb(RETRO_ENVIRONMENT_GET_LOG_INTERFACE, &l)) log_cb = l.log;
}
RETRO_API void retro_set_video_refresh(retro_video_refresh_t cb) { video_cb = cb; }
RETRO_API void retro_set_audio_sample(retro_audio_sample_t) {}
RETRO_API void retro_set_audio_sample_batch(retro_audio_sample_batch_t cb) { audio_batch_cb = cb; }
RETRO_API void retro_set_input_poll(retro_input_poll_t cb) { input_poll_cb = cb; }
RETRO_API void retro_set_input_state(retro_input_state_t cb) { input_state_cb = cb; }
RETRO_API unsigned retro_api_version(void) { return RETRO_API_VERSION; }
RETRO_API void retro_init(void) {}
RETRO_API void retro_deinit(void) {}

RETRO_API void retro_get_system_info(retro_system_info *i) {
  std::memset(i, 0, sizeof(*i));
  i->library_name = "Visual Pinball X";
  i->library_version = "0.0.3 (vpx " VPX_REVISION ")";
  i->valid_extensions = "vpx";
  i->need_fullpath = true; // tables come with side files
  i->block_extract = true;
}
RETRO_API void retro_get_system_av_info(retro_system_av_info *a) {
  std::memset(a, 0, sizeof(*a));
  a->geometry = {VIEW_W, canvas_h(), VIEW_W, canvas_h(), (float)VIEW_W / canvas_h()};
  a->timing = {60.0, (double)audio_rate.load()};
}
RETRO_API void retro_set_controller_port_device(unsigned, unsigned) {}
RETRO_API void retro_reset(void) {}

RETRO_API bool retro_load_game(const retro_game_info *g) {
  if (!g || !g->path) return false;
  read_options();
  retro_pixel_format f = RETRO_PIXEL_FORMAT_XRGB8888;
  if (!env_cb(RETRO_ENVIRONMENT_SET_PIXEL_FORMAT, &f)) return false;

  static const retro_input_descriptor desc[] = {
      {0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_L, "Left flipper"},
      {0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_R, "Right flipper"},
      {0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_L2, "Left magna-save"},
      {0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_R2, "Right magna-save"},
      {0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_B, "Launch ball"},
      {0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_START, "Start"},
      {0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_SELECT, "Coin"},
      {0, RETRO_DEVICE_ANALOG, RETRO_DEVICE_INDEX_ANALOG_RIGHT, RETRO_DEVICE_ID_ANALOG_Y, "Plunger (pull back)"},
      {0, RETRO_DEVICE_ANALOG, RETRO_DEVICE_INDEX_ANALOG_LEFT, RETRO_DEVICE_ID_ANALOG_X, "Nudge X"},
      {0, RETRO_DEVICE_ANALOG, RETRO_DEVICE_INDEX_ANALOG_LEFT, RETRO_DEVICE_ID_ANALOG_Y, "Nudge Y"},
      {0, 0, 0, 0, nullptr}};
  env_cb(RETRO_ENVIRONMENT_SET_INPUT_DESCRIPTORS, (void *)desc);

  // Where the engine lives (the folder holding libvpinball.so): VPX_LIBRETRO_ENGINE_DIR (development), else beside the core,
  // else in the frontend's system directory (<system>/vpinball, or <system> itself). The last one matters because some
  // frontends (RetroXR) run a copy of the core from a temporary folder.
  std::filesystem::path engine_dir = core_dir() / "vpinball";
  if (const char *e = getenv("VPX_LIBRETRO_ENGINE_DIR")) {
    engine_dir = path_from_utf8(e);
  } else if (!std::filesystem::exists(engine_dir / ENGINE_LIB)) {
    const char *sys = nullptr;
    if (env_cb(RETRO_ENVIRONMENT_GET_SYSTEM_DIRECTORY, &sys) && sys && *sys) {
      for (const auto &c : {path_from_utf8(sys) / "vpinball", path_from_utf8(sys)})
        if (std::filesystem::exists(c / ENGINE_LIB)) { engine_dir = c; break; }
    }
  }

  // Preferences (ini, nvram, ...) go under the frontend's save directory, not the user's data home
  // (Windows: SDL's pref path is the roaming AppData folder, not redirectable by an environment variable: VPX keeps its ini there)
#ifndef _WIN32
  const char *save_dir = nullptr;
  if (env_cb(RETRO_ENVIRONMENT_GET_SAVE_DIRECTORY, &save_dir) && save_dir && *save_dir) set_env("XDG_DATA_HOME", save_dir);
#endif
  // Audio goes to the frontend: VPX plays on a silent SDL device whose mix is copied to on_audio
  set_env("SDL_AUDIODRIVER", "dummy");
#ifdef __ANDROID__
  // No SDLActivity / ANativeWindow here (the frontend's own Activity owns the display): SDL's offscreen video driver gives VPX windows that
  // exist only in memory; BGFX runs headless (patch 0011) and the playfield is read back
  set_env("SDL_VIDEODRIVER", "offscreen");
#endif

  // Absolute: VPX builds its asset paths from it, and a frontend may start the core from a relative path
  engine_dir = std::filesystem::absolute(engine_dir).lexically_normal();
  if (!load_engine(engine_dir)) return false;
#ifdef __ANDROID__
  if (!engine.initialized) android_sdl_setup_jni();
#endif

  player_ready = player_failed = player_closed = false;
  capture_pending = false;
  frame_fresh = false;
  frame_xrgb.clear();

  {
    std::lock_guard<std::mutex> lock(audio_mutex);
    audio_sources.clear();
  }
  engine.setAudioCallback(on_audio, nullptr);
  engine.setHint("VPX_HIDE_WINDOWS", "1");
  engine.setHint("VPX_NO_PRESENT", "1"); // frames are rendered offscreen and read back: nothing is presented to a window
  const std::string engine_dir_utf8 = path_str(engine_dir);
  engine.setHint("VPX_APP_PATH", engine_dir_utf8.c_str());
  if (!engine.initialized) {
    if (engine.appInit() != 0) { // VPINBALL_STATUS_SUCCESS == 0
      logf(RETRO_LOG_ERROR, "VPinballAppInit failed (no usable video device?)");
      return false;
    }
    engine.init(on_event, on_rumble);
    engine.initialized = true;
  }
  // Output is presented by the frontend: fixed windowed size, no first-run wizard or touch hints in the frames
  engine.saveInt("Player", "StartupWizardVersion", 1);
  engine.saveInt("Player", "NumberOfTimesToShowTouchMessage", 0);
  engine.saveInt("Player", "PlayfieldFullScreen", 0);
  // PinMAME's folder (roms/, nvram/, ...): under the frontend's system directory instead of ~/.pinmame, so that the player puts ROMs
  // where the frontend keeps the core's files (<system>/pinmame/roms/<rom>.zip)
  if (engine.saveString) {
    const char *sys = nullptr;
    if (env_cb(RETRO_ENVIRONMENT_GET_SYSTEM_DIRECTORY, &sys) && sys && *sys) {
      const std::filesystem::path pm = std::filesystem::absolute(path_from_utf8(sys) / "pinmame");
      std::error_code ec;
      std::filesystem::create_directories(pm / "roms", ec);
      const std::string pm_utf8 = path_str(pm);
      engine.saveString("Plugin.PinMAME", "PinMAMEPath", pm_utf8.c_str());
      logf(RETRO_LOG_INFO, "PinMAME folder: %s", pm_utf8.c_str());
    }
  }
  if (sections && engine.setAncillaryCapture && engine.captureFrames) {
    engine.setAncillaryCapture(WIN_BACKGLASS, 1024, 768);
    engine.setAncillaryCapture(WIN_SCOREVIEW, 1024, 256);
    engine.setAncillaryCapture(WIN_TOPPER, 1024, 256);
  } else
    sections = false; // an engine without the displays gives the playfield alone
  engine.saveInt("Player", "PlayfieldWidth", VIEW_W);
  engine.saveInt("Player", "PlayfieldHeight", VIEW_H);

  if (engine.play(g->path) != 0) {
    logf(RETRO_LOG_ERROR, "VPinballPlay refused %s", g->path);
    return false;
  }
  if (!wait_for(player_ready, 180.0)) {
    logf(RETRO_LOG_ERROR, "table did not start: %s", g->path);
    if (!player_failed) engine.stop();
    for (int i = 0; i < 200 && !player_closed; ++i) {
      engine.appIterate();
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    return false;
  }
  logf(RETRO_LOG_INFO, "table started: %s", g->path);
  game_loaded = true;
  return true;
}
RETRO_API bool retro_load_game_special(unsigned, const retro_game_info *, size_t) { return false; }

RETRO_API void retro_unload_game(void) {
  if (!game_loaded) return;
  game_loaded = false;
  release_input();
  if (sections) logf(RETRO_LOG_INFO, "frames by display: playfield %u, backglass %u, score view %u, topper %u", window_frames[0].load(), window_frames[1].load(), window_frames[2].load(), window_frames[3].load());
  logf(RETRO_LOG_INFO, "frame captures: %u requested, %u received, %u refused", frames_requested.load(), frames_received.load(), request_failures.load());
  if (const char *dump = getenv("VPX_LIBRETRO_DUMP_FRAME")) { // diagnostics: write the last presented frame as PPM
    std::lock_guard<std::mutex> lock(frame_mutex);
    if (FILE *fp = fopen(dump, "wb"); fp && !frame_xrgb.empty()) {
      fprintf(fp, "P6\n%u %u\n255\n", frame_w, frame_h);
      for (uint32_t px : frame_xrgb) {
        const uint8_t rgb[3] = {uint8_t(px >> 16), uint8_t(px >> 8), uint8_t(px)};
        fwrite(rgb, 1, 3, fp);
      }
      fclose(fp);
    }
  }
  engine.stop();
  // Wait until the player is gone and no readback callback can still run
  for (int i = 0; i < 1000 && (!player_closed || capture_pending); ++i) {
    engine.appIterate();
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
    if (player_closed && i > 200) break;
  }
  engine.setAudioCallback(nullptr, nullptr);
  if (engine.appShutdown) engine.appShutdown(); // the windows VPX keeps between plays would otherwise outlive the content
  // libvpinball stays loaded on purpose: SDL, BGFX and VPX keep process-wide state that cannot be torn down; a later
  // load_game only needs VPinballPlay again.
}
RETRO_API unsigned retro_get_region(void) { return RETRO_REGION_NTSC; }

RETRO_API void retro_run(void) {
  input_poll_cb();
  push_input();
  engine.appIterate();

  if (!capture_pending.exchange(true)) {
    if ((sections ? engine.captureFrames(0xF, on_window_frame, nullptr) : engine.captureFrame(on_frame, nullptr)) != 0) {
      ++request_failures;
      capture_pending = false;
    } else
      ++frames_requested;
  }

  bool presented = false;
  {
    std::lock_guard<std::mutex> lock(frame_mutex);
    if (frame_fresh) {
      video_cb(frame_xrgb.data(), frame_w, frame_h, frame_w * sizeof(uint32_t));
      frame_fresh = false;
      presented = true;
    }
  }
  if (!presented) video_cb(nullptr, VIEW_W, canvas_h(), 0); // duplicate the previous frame
  // frames per run at the device rate (the remainder is carried over so the average is exact)
  static unsigned audio_carry = 0;
  audio_carry += audio_rate;
  const size_t audio_frames = audio_carry / 60;
  audio_carry %= 60;
  std::vector<int16_t> audio(audio_frames * 2);
  pull_audio(audio.data(), audio_frames);
  audio_batch_cb(audio.data(), audio_frames);
}

// No save states: VPX/PinMAME state cannot be serialized reliably.
RETRO_API size_t retro_serialize_size(void) { return 0; }
RETRO_API bool retro_serialize(void *, size_t) { return false; }
RETRO_API bool retro_unserialize(const void *, size_t) { return false; }
RETRO_API void retro_cheat_reset(void) {}
RETRO_API void retro_cheat_set(unsigned, bool, const char *) {}
RETRO_API void *retro_get_memory_data(unsigned) { return nullptr; }
RETRO_API size_t retro_get_memory_size(unsigned) { return 0; }
}
