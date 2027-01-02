# Feature parity with Visual Pinball X

What was compared, how, and what is not covered. Everything below was run on Linux x86_64 (Fedora, Wayland, Vulkan) against VPX
`36d0ac1ab` (10.9.0 Beta) built two ways from the same tree: `libvpinball` + this core, and the standalone `VPinballX_BGFX` application.

## Method

- `tools/parity_check.py` starts the same table in the core (through `tools/libretro_host_test`, a small Libretro host) and in the standalone
  application (with `VPX_HIDE_WINDOWS`/`VPX_NO_PRESENT`, so no window is shown), then compares the plugins loaded and every ERROR/WARN line
  (numbers and paths normalised), plus the table script's `MsgBox` text.
- `libretro_host_test` also plays a table: `VPX_TEST_SEQ="250:select:25,320:start:25,500:b:60,800:l:45,..."` presses pad buttons at given
  runs, `VPX_TEST_DUMP_AT`/`VPX_TEST_DUMP_DIR` save frames, `tools/frame_diff.py` measures what changed between two frames.
- The standalone application cannot be given input here, so gameplay is checked in the core only, by the score and the picture.

## Tables (downloaded from archive.org's "Visual Pinball (2020 06 20)" collection; not redistributed, not in this repository)

| Table | Needs a PinMAME ROM | Core vs standalone | Played in the core |
|---|---|---|---|
| Back to the Future (Data East 1990, cyberpez 1.4 / Bigus mod) | yes (`bttf_a27`) | same 11 kinds of problems, same script MsgBox; both close the table | not without the ROM |
| Indiana Jones: The Pinball Adventure (Williams 1993, ninuzzu/Tom Tower 1.2) | yes (`ij_l7`) | same 9 kinds of problems; both keep running | not without the ROM |
| Tomb Raider: A Survival is Born (Ivantba 2019) | yes (`dvlsdre`, Devil's Dare) | same 9 kinds; both keep running | not without the ROM |
| Spider-Man (Romicco 1.0) | no | same 2 kinds of problems | yes: score changes (3,800 seen), lights and animations run |
| Alien (GRANIT 1.0) | no | same 6 kinds of problems | yes: the picture changes with coin, start, launch and flippers |
| The Legend of Zelda (JPSalas 1.3.1) | no | same 7 kinds and the same script MsgBox (the table's DMD media folder is not in the download) | yes: "3150 PLAYER 1 BALL 1" seen |

Frames: `docs/parity/original-tables.png` (Spider-Man, Alien, Zelda), `docs/parity/indiana-jones.png`.

"Lara" here is Ivantba's Tomb Raider, which turned out to be a PinMAME table re-themed from Devil's Dare: it needs that ROM. The
ROM-free Tomb Raider on vpuniverse.com (2025) needs an account to download, and none is saved on this machine.

**ROMs are not downloaded or shipped**, the tables that need one are therefore verified up to the point where the ROM would be read: the same
script messages and the same failure in both applications. Put a ROM at `<system dir>/pinmame/roms/<rom>.zip` (RetroXR: `libretro/system/vpinball/pinmame/roms/`).

## Found and fixed by this comparison

- Engine paths were relative when the frontend started the core from a relative path: VPX then could not read `controller.vbs`, the bumper
  textures, ...; the core logged thousands of `Variable is undefined: 'Controller'` (14315 errors on BTTF). Now absolute: the same 11 problem kinds as standalone.
- FlexDMD (a static plugin in `libvpinball`) looks for its fonts beside `libvpinball.so`; without them a table using it crashed the process
  (Zelda). The package now carries them in `vpinball/assets/`. The crash on a missing font is an upstream bug of FlexDMD.
- PinMAME used `~/.pinmame`; it now uses `<system dir>/pinmame` through the `Plugin.PinMAME/PinMAMEPath` setting.

## Not covered (no claim of parity)

- Backglass (B2S/directB2S), DMD, PUP and FlexDMD output are not shown: the core produces the playfield only. Tables that need them still run.
- Audio: sound reaches the frontend (peaks up to full scale on Tomb Raider, Spider-Man, Zelda) but was not listened to and not compared.
- PinMAME gameplay (ROM tables), VR, analog plunger/nudge values, save states (not offered), Windows and Android.
- Pixel-exact comparison of the picture with the standalone application: its window cannot be captured without showing it. The picture was
  judged by eye; the core's view is a fixed portrait camera of 540x960 (option `vpinball_view_size`), not the table's own layout.
