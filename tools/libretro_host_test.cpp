// license:GPLv3+
// Minimal Libretro host for automated checks of the core: load/run/unload the same content several times in ONE process.
// usage: libretro_host_test <core.so> <content.vpx> [cycles=3] [frames=1500] [save_dir]
// Exit code 0 when every cycle loaded, presented at least one real frame, and unloaded cleanly.
#include <dlfcn.h>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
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
    return false;
  }
  case RETRO_ENVIRONMENT_SET_VARIABLES:
  case RETRO_ENVIRONMENT_SET_INPUT_DESCRIPTORS:
  case RETRO_ENVIRONMENT_SET_SUPPORT_NO_GAME: return true;
  default: return false;
  }
}
static unsigned last_w, last_h;
static void video_cb(const void *data, unsigned w, unsigned h, size_t) { (data ? frames_real : frames_dup)++; last_w = w; last_h = h; }
static void audio_sample_cb(int16_t, int16_t) {}
static size_t audio_batch_cb(const int16_t *, size_t frames) { audio_frames += frames; return frames; }
static void input_poll_cb() {}
static int16_t input_state_cb(unsigned, unsigned, unsigned, unsigned) { return 0; }

template <typename T> static T must(void *lib, const char *name) {
  T f = reinterpret_cast<T>(dlsym(lib, name));
  if (!f) { fprintf(stderr, "missing %s\n", name); exit(2); }
  return f;
}

int main(int argc, char **argv) {
  if (argc < 3) { fprintf(stderr, "usage: %s core.so content [cycles] [frames] [save_dir]\n", argv[0]); return 2; }
  const int cycles = argc > 3 ? atoi(argv[3]) : 3;
  const int frames = argc > 4 ? atoi(argv[4]) : 1500;
  if (argc > 5) save_dir = argv[5];
  void *lib = dlopen(argv[1], RTLD_NOW);
  if (!lib) { fprintf(stderr, "dlopen: %s\n", dlerror()); return 2; }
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
    for (int i = 0; i < frames; ++i) {
      run();
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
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
