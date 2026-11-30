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

The game's NVRAM file (settings and high scores), the display settings and
`recomp.log` go to `saves/`.

### Controls

| Key | Action |
|-----|--------|
| Arrow keys / gamepad stick or d-pad | Move (and the menu pointer); Shift moves faster |
| Z, Space, A / gamepad A | Button 1 |
| X, Ctrl, S / gamepad B, Y | Button 2 |
| C, Enter / gamepad X, Start | Both buttons |
| Tab (hold) | Fast forward |
| Esc | Quit |
| F9 | Aspect mode |
| F10 | Filter (sharp, smooth, CRT) |
| F11 | Fullscreen |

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
  deterministic. A 4000-field fuzzed session (menus, a level, game over, high
  scores) produces bit-identical frames and audio with and without `--interp`.

## Known limits

* MPEG audio is mixed at 44.1 kHz, which is the rate of every stream on this
  disc. Other rates would need resampling in `fmv.c`.
* The game probes for an audio driver module (`cdapdriv`) with `F$Link`. The
  link fails, as on a player that has not loaded it, and the game carries on.
