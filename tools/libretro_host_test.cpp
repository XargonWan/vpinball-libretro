// license:GPLv3+
// Minimal Libretro host for automated checks of the core: load/run/unload the same content several times in ONE process.
// usage: libretro_host_test <core.so|core.dll> <content.vpx> [cycles=3] [frames=1500] [save_dir]
//        libretro_host_test <core> : only loads the core and prints retro_api_version / retro_get_system_info (no display, no content)
// Exit code 0 when every cycle loaded, presented at least one real frame, and unloaded cleanly.
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <dlfcn.h>
#endif

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>
#include <cstdint>
#include <thread>

#include "libretro.h"

static std::string save_dir = ".";
static unsigned frames_real = 0, frames_dup = 0, audio_frames = 0;

static bool env_cb(unsigned cmd, void *data) {
  switch (cmd) {
  case RETRO_ENVIRONMENT_SET_PIXEL_FORMAT: return *static_cast<retro_pixel_format *>(data) == RETRO_PIXEL_FORMAT_XRGB8888;
  case RETRO_ENVIRONMENT_GET_SAVE_DIRECTORY:
  case RETRO_ENVIRONMENT_GET_SYSTEM_DIRECTORY: *static_cast<const char **>(data) = save_dir.c_str(); return true;
  case RETRO_ENVIRONMENT_GET_VARIABLE: {
    auto *v = static_cast<retro_variable *>(data);
    const char *o = getenv("VPX_TEST_VIEW");
    if (o && !strcmp(v->key, "vpinball_view_size")) { v->value = o; return true; }
    if (const char *sec = getenv("VPX_TEST_SECTIONS"); sec && !strcmp(v->key, "vpinball_sections")) { v->value = sec; return true; }
    return false;
  }
  case RETRO_ENVIRONMENT_SET_VARIABLES:
  case RETRO_ENVIRONMENT_SET_INPUT_DESCRIPTORS:
  case RETRO_ENVIRONMENT_SET_SUPPORT_NO_GAME: return true;
  default: return false;
  }
}
static unsigned last_w, last_h;
static std::vector<uint32_t> last_frame;
static int16_t audio_peak = 0;
struct Event { int at, hold; unsigned bit; };
static std::vector<Event> sequence; // VPX_TEST_SEQ="<run>:<button>:<runs held>,..." e.g. "120:select:5,160:start:5,300:l:30"
static std::vector<int> dump_at;    // VPX_TEST_DUMP_AT="300,900" with VPX_TEST_DUMP_DIR: frames written as <dir>/frame-<run>.ppm
static unsigned pad_mask = 0; // RETRO_DEVICE_ID_JOYPAD_* bits held by the test
static void video_cb(const void *data, unsigned w, unsigned h, size_t pitch) {
  (data ? frames_real : frames_dup)++;
  last_w = w; last_h = h;
  if (data) {
    last_frame.resize(size_t(w) * h);
    for (unsigned y = 0; y < h; ++y) memcpy(&last_frame[size_t(y) * w], static_cast<const uint8_t *>(data) + y * pitch, w * 4);
  }
}
static void write_ppm(const char *path) {
  FILE *f = fopen(path, "wb");
  if (!f || last_frame.empty()) return;
  fprintf(f, "P6\n%u %u\n255\n", last_w, last_h);
  for (uint32_t px : last_frame) { const uint8_t rgb[3] = {uint8_t(px >> 16), uint8_t(px >> 8), uint8_t(px)}; fwrite(rgb, 1, 3, f); }
  fclose(f);
}
static unsigned colours() { // distinct colours among a sparse sample of the last frame
  std::vector<uint32_t> s;
  for (size_t i = 0; i < last_frame.size(); i += 97) s.push_back(last_frame[i] & 0xF8F8F8);
  std::sort(s.begin(), s.end()); return unsigned(std::unique(s.begin(), s.end()) - s.begin());
}
static void audio_sample_cb(int16_t, int16_t) {}
static size_t audio_batch_cb(const int16_t *d, size_t frames) { audio_frames += frames; for (size_t i = 0; i < frames * 2; ++i) audio_peak = std::max<int16_t>(audio_peak, d[i] < 0 ? -d[i] : d[i]); return frames; }
static void input_poll_cb() {}
static int16_t input_state_cb(unsigned port, unsigned dev, unsigned, unsigned id) { return port == 0 && dev == RETRO_DEVICE_JOYPAD && (pad_mask >> id & 1); }

template <typename T> static T must(void *lib, const char *name) {
#ifdef _WIN32
  T f = reinterpret_cast<T>(reinterpret_cast<void *>(GetProcAddress(static_cast<HMODULE>(lib), name)));
#else
  T f = reinterpret_cast<T>(dlsym(lib, name));
#endif
  if (!f) { fprintf(stderr, "missing %s\n", name); exit(2); }
  return f;
}

static unsigned button_bit(const std::string &n) {
  static const std::pair<const char *, unsigned> names[] = {{"b", RETRO_DEVICE_ID_JOYPAD_B}, {"y", RETRO_DEVICE_ID_JOYPAD_Y}, {"select", RETRO_DEVICE_ID_JOYPAD_SELECT},
    {"start", RETRO_DEVICE_ID_JOYPAD_START}, {"up", RETRO_DEVICE_ID_JOYPAD_UP}, {"down", RETRO_DEVICE_ID_JOYPAD_DOWN}, {"left", RETRO_DEVICE_ID_JOYPAD_LEFT},
    {"right", RETRO_DEVICE_ID_JOYPAD_RIGHT}, {"a", RETRO_DEVICE_ID_JOYPAD_A}, {"x", RETRO_DEVICE_ID_JOYPAD_X}, {"l", RETRO_DEVICE_ID_JOYPAD_L},
    {"r", RETRO_DEVICE_ID_JOYPAD_R}, {"l2", RETRO_DEVICE_ID_JOYPAD_L2}, {"r2", RETRO_DEVICE_ID_JOYPAD_R2}};
  for (auto &e : names) if (n == e.first) return e.second;
  fprintf(stderr, "unknown button %s\n", n.c_str()); exit(2);
}
static std::vector<std::string> split(const std::string &s, char c) { std::vector<std::string> o; size_t a = 0, b; while ((b = s.find(c, a)) != std::string::npos) { o.push_back(s.substr(a, b - a)); a = b + 1; } o.push_back(s.substr(a)); return o; }

int main(int argc, char **argv) {
  if (const char *q = getenv("VPX_TEST_SEQ")) for (auto &t : split(q, ',')) { auto f = split(t, ':'); if (f.size() == 3) sequence.push_back({atoi(f[0].c_str()), atoi(f[2].c_str()), button_bit(f[1])}); }
  if (const char *q = getenv("VPX_TEST_DUMP_AT")) for (auto &t : split(q, ',')) dump_at.push_back(atoi(t.c_str()));
  if (argc < 2) { fprintf(stderr, "usage: %s core content [cycles] [frames] [save_dir]\n", argv[0]); return 2; }
  const int sleep_ms = getenv("VPX_TEST_SLEEP_MS") ? atoi(getenv("VPX_TEST_SLEEP_MS")) : 2; // 16: about real time
  const int cycles = argc > 3 ? atoi(argv[3]) : 3;
  const int frames = argc > 4 ? atoi(argv[4]) : 1500;
  if (argc > 5) save_dir = argv[5];
#ifdef _WIN32
  void *lib = LoadLibraryA(argv[1]);
  if (!lib) { fprintf(stderr, "LoadLibrary %s: error %lu\n", argv[1], GetLastError()); return 2; }
#else
  void *lib = dlopen(argv[1], RTLD_NOW);
  if (!lib) { fprintf(stderr, "dlopen: %s\n", dlerror()); return 2; }
#endif
  if (argc == 2) { // smoke test: the entry points exist and answer without an engine
    auto api = must<unsigned (*)()>(lib, "retro_api_version");
    auto info = must<void (*)(retro_system_info *)>(lib, "retro_get_system_info");
    for (const char *n : {"retro_init", "retro_deinit", "retro_run", "retro_load_game", "retro_unload_game", "retro_get_system_av_info", "retro_set_environment"}) must<void *>(lib, n);
    retro_system_info si{};
    info(&si);
    printf("retro_api_version %u, library '%s' version '%s' extensions '%s' need_fullpath %d\n", api(), si.library_name, si.library_version, si.valid_extensions, (int)si.need_fullpath);
    bool good = api() == RETRO_API_VERSION && si.library_name && si.valid_extensions && !strcmp(si.valid_extensions, "vpx");
    // VPX_TEST_ENGINE=<path to libvpinball.so / vpinball.dll>: the engine and its libraries also load and answer (no display needed)
    if (const char *engine = getenv("VPX_TEST_ENGINE")) {
#ifdef _WIN32
      void *e = reinterpret_cast<void *>(LoadLibraryExA(engine, nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS));
      if (!e) fprintf(stderr, "LoadLibrary %s: error %lu\n", engine, GetLastError());
#else
      void *e = dlopen(engine, RTLD_NOW);
      if (!e) fprintf(stderr, "dlopen: %s\n", dlerror());
#endif
      if (!e) return 2;
      auto version = must<const char *(*)()>(e, "VPinballGetVersionStringFull");
      for (const char *n : {"VPinballAppInit", "VPinballAppIterate", "VPinballInit", "VPinballPlay", "VPinballStop", "VPinballCaptureFrame", "VPinballPushKey", "VPinballSetAudioCallback", "VPinballAppShutdown"}) must<void *>(e, n);
      printf("engine %s: VPinballGetVersionStringFull = '%s'\n", engine, version());
    }
    printf("RESULT %s\n", good ? "PASS" : "FAIL");
    return good ? 0 : 1;
  }
  if (argc < 3) return 2;
  auto set_env = must<void (*)(retro_environment_t)>(lib, "retro_set_environment");
  auto set_video = must<void (*)(retro_video_refresh_t)>(lib, "retro_set_video_refresh");
  auto set_as = must<void (*)(retro_audio_sample_t)>(lib, "retro_set_audio_sample");
  auto set_ab = must<void (*)(retro_audio_sample_batch_t)>(lib, "retro_set_audio_sample_batch");
  auto set_ip = must<void (*)(retro_input_poll_t)>(lib, "retro_set_input_poll");
  auto set_is = must<void (*)(retro_input_state_t)>(lib, "retro_set_input_state");
  auto init = must<void (*)()>(lib, "retro_init");
  auto deinit = must<void (*)()>(lib, "retro_deinit");
  auto load = must<bool (*)(const retro_game_info *)>(lib, "retro_load_game");
  auto unload = must<void (*)()>(lib, "retro_unload_game");
  auto run = must<void (*)()>(lib, "retro_run");

  set_env(env_cb); set_video(video_cb); set_as(audio_sample_cb); set_ab(audio_batch_cb); set_ip(input_poll_cb); set_is(input_state_cb);
  init();
  bool ok = true;
  for (int c = 1; c <= cycles; ++c) {
    frames_real = frames_dup = audio_frames = 0;
    retro_game_info gi{argv[2], nullptr, 0, nullptr};
    const auto t0 = std::chrono::steady_clock::now();
    if (!load(&gi)) { printf("cycle %d: load FAILED\n", c); ok = false; break; }
    const double load_s = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    // VPX_TEST_PRESS=1: after a third of the run hold both flippers (L, R) and the launch button for a while, then release
    const bool press = getenv("VPX_TEST_PRESS") != nullptr;
    std::vector<uint32_t> earlier, before, during;
    for (int i = 0; i < frames; ++i) {
      if (press) {
        pad_mask = (i >= frames / 3 && i < frames / 2) ? (1u << RETRO_DEVICE_ID_JOYPAD_L | 1u << RETRO_DEVICE_ID_JOYPAD_R) : 0;
        if (i == frames / 3 - 60) earlier = last_frame;
        if (i == frames / 3 - 1) before = last_frame;
        if (i == frames / 2 - 1) during = last_frame;
      }
      if (!sequence.empty()) { pad_mask = 0; for (auto &e : sequence) if (i >= e.at && i < e.at + e.hold) pad_mask |= 1u << e.bit; }
      run();
      if (std::find(dump_at.begin(), dump_at.end(), i) != dump_at.end() && getenv("VPX_TEST_DUMP_DIR")) write_ppm((std::string(getenv("VPX_TEST_DUMP_DIR")) + "/frame-" + std::to_string(i) + ".ppm").c_str());
      std::this_thread::sleep_for(std::chrono::milliseconds(sleep_ms));
    }
    pad_mask = 0;
    if (press && before.size() == during.size() && !before.empty()) {
      // Temporal dithering changes a lot of pixels between any two frames: what the flippers add is measured against two idle frames
      size_t changed = 0, idle = 0;
      for (size_t k = 0; k < before.size(); k += 3) changed += before[k] != during[k];
      if (earlier.size() == before.size()) for (size_t k = 0; k < before.size(); k += 3) idle += earlier[k] != before[k];
      printf("press: %zu sampled pixels differ while the flippers are held, %zu between two idle frames (of %zu)\n", changed, idle, before.size() / 3);
    }
    if (const char *dump = getenv("VPX_TEST_DUMP")) write_ppm(dump);
    printf("frame: %ux%u, ~%u colours, audio peak %d\n", last_w, last_h, colours(), (int)audio_peak);
    unload();
    const bool cycle_ok = frames_real > 0;
    printf("cycle %d: %ux%u, loaded in %.1fs, %d runs: %u real frames, %u duplicates, %u audio frames -> %s\n", c, last_w, last_h, load_s, frames, frames_real, frames_dup,
           audio_frames, cycle_ok ? "ok" : "NO FRAME");
    ok = ok && cycle_ok;
  }
  deinit();
  printf("RESULT %s\n", ok ? "PASS" : "FAIL");
  return ok ? 0 : 1;
}
