# Christmas Crisis: CD-i static recompilation

A native Windows build of *Christmas Crisis* (Philips CD-i, PAL/Europe
release). The game's 68000 program is translated ahead of time into C. A
runtime provides the parts of the CD-i the code expects: the CD-RTOS (OS-9)
kernel, the CD file manager, the video decoder (with a Direct3D 11 presenter
at any resolution), the ADPCM audio processor and the **Digital Video
Cartridge** (MPEG-1 video and audio), which the game requires.

The project is built from the CD-i recompilation template that came out of the
*Link: The Faces of Evil* port, with PAL support as in the Zelda's Adventure
and Lost Eden ports and the Digital Video Cartridge driver from the Chaos
Control port. See [What this game needed](#what-this-game-needed).
Version 1.0.0 adds quicksaves, run-ahead, invincibility, 60 fps sprite
interpolation, the Cartoon HD filters, an update check and a portable
installer (from the Chaos Control port, adapted to this game).

You need your own disc image. None of the game's data is included.

## Building and running

1. Put the disc image in `rom/`: `Christmas Crisis (Europe).bin` and `.cue`
   (raw 2352-byte sectors).
2. Run `build.bat`. It extracts the programs from the disc, recompiles them
   into `gen/`, builds with MSVC and copies `xmascrisis.exe` to the project
   root.
3. Run `xmascrisis.exe`. It looks for the disc image in `rom/` next to the
   program, or you can pass the path to the `.cue` or `.bin`.

Requirements: Windows 10+, Visual Studio 2022 (C compiler), CMake 3.19+ and
Python 3.8+. The only third-party code is the bundled single-header
[pl_mpeg](runtime/third_party/README.md) (MIT).

The program is portable: the game's NVRAM file (settings and high scores),
quicksaves, display settings and `recomp.log` go to `saves/` next to the
executable, and the disc image path to `xmascrisis.ini` beside it. Nothing is
written to AppData or the user's home folder. Without a configured image the
game asks for the `.cue`/`.bin` on first start.

### Controls

| Key | Action |
|-----|--------|
| Arrow keys / gamepad stick or d-pad | Move (and the menu pointer); Shift moves faster |
| Z, Space, A / gamepad A | Button 1 |
| X, Ctrl, S / gamepad B, Y | Button 2 |
| C, Enter / gamepad X, Start | Both buttons |
| Mouse | Moves the pointer like the thumbpad; buttons 1 and 2 |
| F2 / F3 / F4 | Quicksave / next slot (0-9) / load |
| F5 | Invincibility (Santa only) |
| F6 | Sprite interpolation (60 pictures a second) on/off |
| F7 | Run-ahead 0 / 1 / 2 fields |
| F9 | Aspect mode |
| F10 | Filter: sharp, smooth, CRT, nearest, Cartoon HD, Cartoon HD+ |
| F11 | Fullscreen (also Alt+Enter) |
| Tab (hold) | Fast forward |
| Esc | Quit |

## Version 1.0 features

* **Quicksaves** (`runtime/state.c`): F2 saves the whole machine (CPU, RAM in
  use, kernel, CDFM, display tables, audio, the MPEG decoders mid-stream) to
  `saves/state_N.sav`, F3 picks the slot (0-9), F4 loads it. A state loaded in
  a new process continues exactly: 300 fields of play after a reload give the
  same 16 MB of RAM as the original run.
* **Run-ahead** (`runtime/frame.c`, default 1 field with a window, F7 for
  0/1/2): after each field the machine is snapshotted, N more fields are run
  with the same input and the last one is shown, then the snapshot is
  restored. That removes N fields (20 ms each) of input lag. The picture shown
  at field N equals field N+1 (or N+2) of a normal run (checked in play).
  This needs `F$Sleep` to yield instead of blocking inside the kernel; a
  signal now wakes a process parked on its sleep trap, as in OS-9.
* **Invincibility** (F5): turns on the game's own invincibility cheat flag
  (a6-28061), which `check_enemies`, the hazard checks in `process_santa` and
  the bonus ride's crash test all honour. Enemies are unaffected; turning it
  off gives the flag back the value of the game's cheat menu. In a scripted
  session Santa lost 2 of 5 lives without it and none with it.
* **Sprite interpolation at 60 fps** (`runtime/sprites.c`, F6): the game
  updates 50 times a second (PAL). Hooks on its plotters (`plot_santa`,
  `plot_enemy`, `plot_snowball`, `plot_score`, via `"hooks"` in
  `game.json`) record each sprite's pixels and what was under them. Each of
  the 60 pictures a second redraws the last field with the scroll and every
  moving sprite placed between their positions in the last two fields (so
  motion is up to one field late, which run-ahead makes up). The hooks only
  read memory: frames and audio are identical with interpolation on or off and
  with `--interp`. Menus, movies and anything without sprite updates are shown
  as they are.
* **Cartoon HD / Cartoon HD+** (F10, `runtime/render_d3d11.c`): GPU upscalers
  for any output size. Cartoon HD smooths with an edge-preserving bilateral
  filter and soft banding; Cartoon HD+ adds outlines and saturation.
* **Update check** (`runtime/update.c`): at start-up the latest GitHub release
  of `tools81/christmas-crisis-static-recomp` is compared with `APP_VERSION`
  (`runtime/version.h`). If it is newer, the player is asked, the release
  `.zip` is downloaded, and a helper replaces the program files (keeping
  `saves/` and the `.ini`) and restarts the game. While the repository is
  private this needs a token with read access: `update_token=` in
  `xmascrisis.ini` or `XMASCRISIS_GH_TOKEN`. Off with `update_check=0` or
  `--no-update`.

## Packaging and releases

`powershell -ExecutionPolicy Bypass -File tools\package.ps1` builds the game
and writes to `dist/`:

* `ChristmasCrisis-<ver>-win64.zip`: the portable folder (statically linked
  executable, README, third-party notices). Unzip anywhere and run.
* `ChristmasCrisis-<ver>-Setup.exe`: an Inno Setup 6 installer
  (`installer/xmascrisis.iss`) that installs per user without administrator
  rights, asks for the disc image and writes it to `xmascrisis.ini`. Its
  shortcuts start the game in its folder; the program is always portable, so
  no flag is needed (`--portable` is accepted anyway).

Publishing a version: set `APP_VERSION` in `runtime/version.h` (and
`"version"` in `game.json`), run the packaging script, then create a GitHub
release tagged `v<ver>` with the zip and the installer attached. The update
check uses the release's zip.

The generated C (`gen/`) and the disc data are never committed: they are
produced from your own disc image at build time.

## What this game needed

Compared with the template:

* **PAL** (`"tv": "pal"` in `game.json`): a 625-line CSD, 50 fields per
  second and 280-line fields.
* **Digital Video Cartridge** (`runtime/fmv.c`): the `/mv` and `/ma`
  devices, listed in the CSD as types 90 and 91 together with the cartridge's
  memory extension (type 30, `SZ#8`), which the game checks. MPEG sectors are
  taken from the PCL rings CDFM fills and decoded with pl_mpeg. Pictures and
  audio frames are presented on the MPEG system clock. The video plane lies
  behind both UCM planes. The Philips logo, the intro movies and every piece
  of music (menu and level tracks) are MPEG.
* **Boot by `F$Chain`.** The disc's application, `cdi_starter`, loads
  `cdi_xmas` and chains to it. The kernel now replaces the program in place and
  unwinds the old program's native call chain.
* **More kernel and driver calls:** `F$STrap` (accepted), `F$Julian`,
  `DC_Nop` (fill a line-table region with NOPs, which the game uses to reset
  the display after a level), `SS_Pause` / `SS_Cont` / `SS_CChan`.
* **Pointer origin (`PT_Org`).** In a level the game reads signed pointer
  offsets from an origin at the screen centre. Ignoring it made left movement
  impossible.
* **`SS_Abort` sets the PCB "finished" bit.** The game polls it after aborting
  a play.
* **MPEG audio sectors** (coding `$7F`) carry 2324 bytes and never go to the
  ADPCM decoder.
* **Tools:**
  * `cdi_extract.py` tells real-time files by the sector submode, because every
    file on this disc has file number 1.
  * `analyze.py` reads the Microware symbol module `cdi_xmas.stb` that is
    stored in the program file right after the program, so every function has
    its real name and is an entry point. It also recognises:
    * branch tables (`jmp T(pc,dN.w)` into consecutive `bra.w`);
    * code pointers in the initialized data (code-relative irefs);
    * the Microware `moveq #N,dK / cmp.l dK,dX` switch bound.
  * `gen.py` compiles very large functions without MSVC's global optimizer.
* **Runtime:** code inside a recompiled module that the analyzer missed runs in
  the interpreter, logged once per address, instead of stopping the game.

## game.json

```json
{
  "title": "Christmas Crisis",
  "exe_name": "xmascrisis",
  "tv": "pal",
  "modules": [
    {"file": "auto", "base": "0x100000", "extra_entries": [], "a5_table": "auto"},
    {"file": "cdi_xmas", "base": "0x102000", "extra_entries": [], "a5_table": "auto"}
  ]
}
```

* **`tv`** is `"pal"` (625 lines, 50 fields/s, 280-line picture) or `"ntsc"`
  (525 lines, 60 fields/s, 240 lines; the default).
* The **first module** is the program the player boots. `"auto"` reads its
  name (`cdi_starter`) from the disc label.
* **`cdi_xmas`** is the game. The starter loads it with `F$Load`, and the
  runtime places it at its `base`. Ranges must not overlap and must stay below
  `0x140000`, where the heap starts.
* **`extra_entries`** are code addresses the analyzer can't discover. None are
  needed for this game. Any address that turns up is logged in
  `saves/recomp.log` as "undiscovered code".

## Layout

| Path | Contents |
|------|----------|
| `tools/cdi_extract.py` | Green Book filesystem reader |
| `tools/m68k.py`, `tools/os9mod.py` | MC68000 decoder, OS-9 module parsing |
| `tools/analyze.py` | Code discovery |
| `tools/gen.py` | 68000→C generator, `gen/game_config.h` |
| `tools/contact.py`, `tools/bmp2png.py` | Contact sheets and PNGs from frame dumps |
| `runtime/os9.c` | OS-9 kernel |
| `runtime/cdfm.c` | CD file manager and real-time play |
| `runtime/video.c` | UCM display control and renderer |
| `runtime/audio.c` | ADPCM audio and the output mixer |
| `runtime/fmv.c` | Digital Video Cartridge: `/mv` and `/ma` |
| `runtime/frame.c` | Frame loop: hotkeys, run-ahead, 60 Hz presentation, invincibility |
| `runtime/state.c` | Save states (quicksaves and run-ahead snapshots) |
| `runtime/sprites.c` | Sprite capture and interpolation |
| `runtime/update.c`, `runtime/version.h` | Update check against the GitHub releases |
| `tools/package.ps1`, `installer/` | Portable zip and Inno Setup installer |
| `runtime/third_party/pl_mpeg.h` | MPEG-1 video / MP2 decoder (MIT, two local fixes) |
| `runtime/render_d3d11.c`, `runtime/host_win32.c` | Presenter, window, input, sound output |
| `docs/CDI_NOTES.md` | CD-i facts and API codes |

## Debugging

* `--trace` / `--trace3` log syscalls with callers, signals, disc activity,
  display-table writes and MPEG driver calls.
* `--headless --frames N --dump K` runs fast without a window and writes every
  Kth field to `saves/` as a BMP. `python tools/contact.py sheet.png
  saves/frame_*.bmp --cols 8 --scale 4` makes a contact sheet.
* `--script "field:key:dur,..."` scripts input (keys `1 2 L R U D`), and
  `--fuzz SEED` drives the game with random input. `--wav out.wav` records the
  audio.
* `--dumpdcp N` logs the display program and sample pixels of field N.
  `--dumpram N` writes emulated RAM to `saves/ram_N.bin` at field N.
* `--interp` runs everything in the interpreter. Headless runs are
  deterministic. A scripted session into a level produces bit-identical
  frames and audio with and without `--interp`, and with and without sprite
  interpolation.
* `--save-at N:S` saves slot S at field N, `--load S` starts from slot S,
  `--runahead N`, `--invincible`, `--no-interp-sprites`, `--no-update`.
* `--dump-interp N` writes the in-between pictures of field N to `saves/`.

## Known limits

* MPEG audio is mixed at 44.1 kHz, which is the rate of every stream on this
  disc. Other rates would need resampling in `fmv.c`.
* The game probes for an audio driver module (`cdapdriv`) with `F$Link`. The
  link fails, as on a player that has not loaded it, and the game carries on.
