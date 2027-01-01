// license:GPLv3+
// vpinball-libretro: Milestone 1 skeleton. VPX is not linked yet; the core
// loads, reports metadata and renders a placeholder frame so the Libretro
// lifecycle can be exercised in RetroArch/RetroXR before the engine lands.
#include "libretro.h"
#include <cstdint>
#include <cstring>
#include <vector>

#ifndef VPX_REVISION
#define VPX_REVISION "unknown"
#endif

static retro_environment_t env_cb;
static retro_video_refresh_t video_cb;
static retro_audio_sample_batch_t audio_batch_cb;
static retro_input_poll_t input_poll_cb;
static retro_input_state_t input_state_cb;
static retro_log_printf_t log_cb;

static const unsigned W = 540, H = 960; // portrait playfield
static std::vector<uint32_t> fb;

extern "C" {
RETRO_API void retro_set_environment(retro_environment_t cb) {
  env_cb = cb;
  bool no_game = false;
  cb(RETRO_ENVIRONMENT_SET_SUPPORT_NO_GAME, &no_game);
  retro_log_callback l;
  if (cb(RETRO_ENVIRONMENT_GET_LOG_INTERFACE, &l)) log_cb = l.log;
}
RETRO_API void retro_set_video_refresh(retro_video_refresh_t cb) { video_cb = cb; }
RETRO_API void retro_set_audio_sample(retro_audio_sample_t) {}
RETRO_API void retro_set_audio_sample_batch(retro_audio_sample_batch_t cb) { audio_batch_cb = cb; }
RETRO_API void retro_set_input_poll(retro_input_poll_t cb) { input_poll_cb = cb; }
RETRO_API void retro_set_input_state(retro_input_state_t cb) { input_state_cb = cb; }
RETRO_API unsigned retro_api_version(void) { return RETRO_API_VERSION; }
RETRO_API void retro_init(void) { fb.assign(W * H, 0); }
RETRO_API void retro_deinit(void) { fb.clear(); fb.shrink_to_fit(); }

RETRO_API void retro_get_system_info(retro_system_info *i) {
  std::memset(i, 0, sizeof(*i));
  i->library_name = "Visual Pinball X";
  i->library_version = "0.0.1 (vpx " VPX_REVISION ")";
  i->valid_extensions = "vpx";
  i->need_fullpath = true; // tables come with side files
  i->block_extract = true;
}
RETRO_API void retro_get_system_av_info(retro_system_av_info *a) {
  std::memset(a, 0, sizeof(*a));
  a->geometry = {W, H, W, H, (float)W / H};
  a->timing = {60.0, 48000.0};
}
RETRO_API void retro_set_controller_port_device(unsigned, unsigned) {}
RETRO_API void retro_reset(void) {}

RETRO_API bool retro_load_game(const retro_game_info *g) {
  if (!g || !g->path) return false;
  retro_pixel_format f = RETRO_PIXEL_FORMAT_XRGB8888;
  if (!env_cb(RETRO_ENVIRONMENT_SET_PIXEL_FORMAT, &f)) return false;
  static const retro_input_descriptor desc[] = {
    {0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_L, "Left flipper"},
    {0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_R, "Right flipper"},
    {0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_L2, "Left magna-save"},
    {0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_R2, "Right magna-save"},
    {0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_START, "Start"},
    {0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_SELECT, "Coin"},
    {0, RETRO_DEVICE_ANALOG, RETRO_DEVICE_INDEX_ANALOG_RIGHT, RETRO_DEVICE_ID_ANALOG_Y, "Plunger"},
    {0, RETRO_DEVICE_ANALOG, RETRO_DEVICE_INDEX_ANALOG_LEFT, RETRO_DEVICE_ID_ANALOG_X, "Nudge X"},
    {0, RETRO_DEVICE_ANALOG, RETRO_DEVICE_INDEX_ANALOG_LEFT, RETRO_DEVICE_ID_ANALOG_Y, "Nudge Y"},
    {0, 0, 0, 0, nullptr}};
  env_cb(RETRO_ENVIRONMENT_SET_INPUT_DESCRIPTORS, (void *)desc);
  if (log_cb) log_cb(RETRO_LOG_WARN, "[vpinball] engine not linked yet: placeholder for %s\n", g->path);
  return true;
}
RETRO_API bool retro_load_game_special(unsigned, const retro_game_info *, size_t) { return false; }
RETRO_API void retro_unload_game(void) {}
RETRO_API unsigned retro_get_region(void) { return RETRO_REGION_NTSC; }

RETRO_API void retro_run(void) {
  input_poll_cb();
  bool l = input_state_cb(0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_L);
  bool r = input_state_cb(0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_R);
  for (unsigned y = 0; y < H; ++y)
    for (unsigned x = 0; x < W; ++x)
      fb[y * W + x] = (y > H * 7 / 8 && ((x < W / 2 && l) || (x >= W / 2 && r))) ? 0xffcc00u : 0x102040u;
  video_cb(fb.data(), W, H, W * sizeof(uint32_t));
  static int16_t silence[800 * 2];
  audio_batch_cb(silence, 800);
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
