# CD-i / CD-RTOS notes for static recompilation

These are facts worked out while porting *Link: The Faces of Evil*. The Green
Book (CD-i Full Functional Specification, May 1994) describes the APIs but
mostly omits numeric codes. The codes below were inferred from the game's
library wrappers and the parameter lists in the spec. An entry marked *(seen)*
was confirmed by actual use in that game.

## Disc and boot

* Sectors are raw 2352 bytes, Mode 2: sync (12), header (4), subheader
  (file, channel, submode, coding, ×2), then data. Form 1 carries 2048 bytes
  and Form 2 carries 2324 (audio uses 2304).
* The disc label is at LSN 16 (`"CD-I "` at data offset 1). The application
  identifier at label offset 574 names the boot module, for example `cdi_link`.
* Real-time files (`.rtr`, `.rtf`) have file number ≥ 1. Their directory size
  counts only that file's sectors, and padding sectors use file number 0.
  Empty sectors (submode with no V/A/D bit) can still carry EOR, trigger or EOF
  and **must be processed** for play-control purposes.

## OS-9 process start (what the runtime emulates)

* The kernel copies idata into static storage and applies irefs. The first
  table is code-relative (+module base) and the second data-relative (+data
  base).
* On entry, **a6 = static storage + 0x8000**, a5 = a7 = parameter area,
  a3 = module, d5 = parameter size and d6 = total memory.
* MPW-built programs (Link): idata begins with a jump table header
  `[size, a5 offset]` followed by `dc.w seg; jmp abs.l` stubs copied to
  `a5+0x20`. `jsr N(a5)` jumps to a stub in RAM, which costs one extra
  instruction. Count it, or cycle-exact comparisons with the interpreter
  drift. Function names are present as MacsBug symbols after each function.
* Microware C programs (the Philips "bumper"): a6-relative data and calls of
  the form `movea.l #off,aN / jsr d8(pc,aN.l)`.

## Kernel behaviour the games rely on

* **Signals** are delivered asynchronously. Games busy-wait on flags that
  their intercept handlers set, so translated code must yield at backward
  branches.
* **F$Sleep and F$Wait clear the signal mask.** The standard pattern is
  "mask, start an operation, sleep".
* While an intercept routine runs, signals are masked. F$RTE restores the
  context and unmasks.
* F$Alarm `A$Cycle` (d1=2) with time bit 31 set means the time is in 1/256 s.
  Link's 16 Hz game tick is `0x80000010`.
* F$Fork + F$Wait: a forked child (for example the bumper) runs to completion
  while the parent waits. Asynchronous signal sources must target the process
  that requested them.
* Common system call numbers: F$Link 00, F$Load 01, F$UnLink 02, F$Fork 03,
  F$Wait 04, F$Exit 06, F$Send 08, F$Icpt 09, F$Sleep 0A, F$ID 0C, F$Time 15,
  F$UnLoad 1D, F$RTE 1E, F$TLink 21, F$SetSys 27, F$SRqMem 28, F$SRtMem 29,
  F$Alarm 56, F$SigMask 57, F$SRqCMem 5C, I$Create 83, I$Open 84, I$Delete 87,
  I$Seek 88, I$Read 89, I$Write 8A, I$ReadLn 8B, I$WritLn 8C, I$GetStt 8D,
  I$SetStt 8E, I$Close 8F.
* Error codes: E$BMode CB, E$MemFul CF, E$UnkSvc D0, E$EOF D3, E$PNNF D8,
  E$MNF DD, E$DevBsy FA.

## Devices and the CSD

* Games read `/nvr/csd`. It holds text Device Status Descriptors of the form
  `type:name:params` ending in CR. Types:
  * 1 is the CD control unit (`/cd`);
  * 2 is the audio processor (`/ap`);
  * 3 is video (`/vid`, with `LI="525"` or `"625"`);
  * 4 is NVRAM (`/nvr`, `SZ#8`);
  * 5 is the pointer (`/ptr`, `CL="d"` for a manoeuvring device).
* GetStat 0x43 on `/nvr` returns free NVRAM bytes in d2 *(seen)*.

## CDFM (`/cd` files)

| SetStat | Code | Notes |
|---------|------|-------|
| SS_Play | 0x2D | a0 = PCB *(seen)* |
| SS_Abort | 0x31 | *(seen)* |
| SS_Seek | 0x30 | |
| SS_Enable / SS_Disable / SS_Cont / SS_Stop / SS_Pause | 0x39 / 0x38 / 0x37 / 0x36 / 0x33 | probable numbering |

* **PCB:** Stat.w, Sig.w, Rec.l, Chan.l, AChan.w, then CIL pointers for video,
  audio and data.
  * PCB_Sig is sent on EOR, trigger and finish.
  * Rec is decremented on each EOR, and the play ends when it reaches 0.
* **PCL:** Ctrl.b, res, SMode.b, Type.b, Sig.w, Nxt.l, Buf.l, BufSz.l (in
  sectors), Err.l, res.w, Cnt.l.
  * When the buffer fills, Ctrl bit 0 is set, the CIL entry advances to Nxt,
    and PCL_Sig is sent.
  * A full PCL that comes round again is an overrun. That ends the play with
    an error.
* Plays run at 75 sectors per second (1×). Audio sectors whose channel is in
  AChan go to the audio processor. Otherwise they go to the audio CIL.

## Audio (`/ap`)

* SS_SM = 0x3B. These are SetStat unless marked GetStat:
  * Creat 0 (coding, groups) returns the id and a0 = data;
  * Out 1 (id, a0 = asynchronous status block);
  * Off 2;
  * Close 3;
  * Info 0 is GetStat and returns a0 = descriptor.
* **SM_Out on a busy processor queues the new soundmap** to start when the
  current sector finishes. Games double-buffer music this way and pace
  themselves on the completion signal (ASY_Sig), so completions must be
  sample-exact.
* SS_SC = 0x3D, SC_Atten d3: bytes 2 and 0 are the direct paths (L→L, R→R),
  bytes 3 and 1 the cross paths. 0xFF is off.
* ADPCM coding byte:
  * bits 0-1 select stereo (01 = stereo);
  * bits 2-3 select the rate (00 = 37.8 kHz, 01 = 18.9 kHz);
  * bits 4-5 select the sample size (00 = 4-bit, 01 = 8-bit).

  A sound group is 128 bytes: 16 parameter bytes (copies at 4..11) followed by
  112 data bytes. The filter coefficients are the XA ones.

## Video (`/vid`)

* SS_DC = 0x56 (d2 = function):

  | Code | Function | Code | Function |
  |------|----------|------|----------|
  | 0 | CrFCT | 0xA | WrLI |
  | 1 | RdFCT | 0xB | DlLCT |
  | 2 | WrFCT | 0xC | FLnk |
  | 3 | RdFI | 0xD | LLnk |
  | 4 | WrFI | 0xE | Exec |
  | 5 | DlFCT | 0x11 | SSig |
  | 6 | CrLCT | 0x12 | Relea |
  | 7 | RdLCT | 0x1B | PRdLCT |
  | 8 | WrLCT | 0x1C | PWrLCT |
  | 9 | RdLI | | |

  Seen: 0, 2, 4, 6, 7, 0xA, 0xC, 0xD, 0xE, 0x11 and 0x1C. 0xF and 0x13 are
  probably Intl and SetCmp; they're ignored.
* LCT line numbers are in UCM coordinates: normal-resolution tables hold half
  the lines. "P" variants use physical lines.
* SS_GC = 0x52: Pos 0, Show 1, Hide 2, Ptn 3, Col 4, Org 5, Blnk 6.
  Coordinates are high resolution (768×480).
* SS_PT = 0x59: Coord 0 (GetStat) returns d0 = buttons (bit 15 = active) and
  d1 = H:V. SSig 1, Relea 2, **Pos 3, Org 4** (note this order).
* Video interrupts come only from DCP instruction `$60`. DC_SSig counts them.
* DCP opcodes:

  | Opcode | Meaning |
  |--------|---------|
  | 10 | NOP |
  | 20 | link (driver-internal) |
  | 40 | display line start |
  | 60 | interrupt |
  | 78 | display parameters (RMS bits 0-1, 10 = run-length) |
  | 80-BF | CLUT entry within the current bank |
  | C0 | coding: CM0 bits 0-3, CM1 bits 8-11, NM bit 19, CS bit 22 |
  | C1 | transparency: TA bits 0-3, TB bits 8-11, bit 23 = no mix |
  | C2 | plane order |
  | C3 | bank |
  | C4 / C6 | transparent colour |
  | C7 / C9 | mask colour |
  | CA / CB | DYUV start values |
  | D0-D7 | mattes |
  | D8 | backdrop |
  | D9 / DA | mosaic |
  | DB / DC | ICF (0-63) |

* RL7: a byte with bit 7 set starts a run of colour b&0x7F whose length is the
  next byte (0 = to the end of the line). Otherwise the byte is a single pixel.
* DYUV deltas: 0,1,4,9,16,27,44,79,128,177,212,229,240,247,252,255.
* Colours are in studio range (black 16, white 235).
* Link draws sprites with **compiled sprite routines loaded from disc into
  RAM**. They run in the interpreter.

## Timing model used by the runtime

* Emulated time counts executed 68k instructions (`CPU_IPS` = 4M per second).
* Video fields (60 Hz), CD sectors (75 Hz), alarms and soundmap completions are
  scheduled on that clock. Pacing to the wall clock happens once per field.
* Translated code yields only at backward branches (`BUDGET`), and the
  interpreter yields by the same rule. That keeps `--interp` runs comparable
  frame for frame.

## Added for Christmas Crisis (PAL, Digital Video Cartridge)

### Boot and kernel

* Every file on the disc, the programs included, has file number 1, so
  real-time files are told apart by the RT bit (`$40`) in the submode of their
  first sector.
* The application `cdi_starter` does `F$Load cdi_xmas` and then `F$Chain`
  (`$05`) to it (Microware `os9exec` with mode 3). F$Chain keeps the pid and
  paths, drops the intercept routine, queued signals and saved contexts, and
  starts the new module as F$Fork would *(seen)*.
* `cdi_xmas` carries its Microware symbol module `cdi_xmas.stb` in the same
  file, right after the program. Entries are 10 bytes (value.l, type.w,
  name offset.l) from offset `$50`; type bit 2 marks code offsets.
* F$STrap `$0E` *(seen, accepted and ignored)*. F$Julian `$20`: d0 = `00hhmmss`,
  d1 = `yyyymmdd` → d0 = seconds since midnight, d1 = Julian day *(seen)*.
* The game probes `F$Link cdapdriv` repeatedly. The disc carries three
  variants (`cdapdriv.605`, `.min`, `.mon`, type `$E`). A failed link is fine.

### CSD

* `3:/vid:PL#2:LI="625":TV:` and `8:MONITOR:LI="625":` for PAL. The game
  reads `LI=` from the video DSD (string "No 'LI=' in video par").
* `30:/ram:SZ#8:` (memory extension, "extram"), `90:/mv:`, `91:/ma:`.

### CDFM

* After `SS_Abort` the game waits for PCB_Stat bit 8 (play finished).
* MPEG audio sectors (submode audio, coding `$7F`) carry a 2324-byte system
  pack. MPEG video sectors have coding `$0F`.

### UCM

* **DC_Nop = `$10`** *(seen)*: d3 = LCT, d4 = first line (UCM), d5 = first
  column, d6 = lines, d7 = columns. Fills the region with NOPs (`$10000000`).
  `restore_display` clears both LCTs this way (0, 0, 560 lines, 8 columns)
  after a level. Without it plane B keeps the level's display address at line
  15 and the next screen (high scores) is black.
* The game double-buffers plane B by rewriting the `$40` (display address)
  instruction at UCM line 30 of the plane B LCT every frame (DC_WrLI `$0A`).

### Digital Video Cartridge

* The function codes match Chaos Control's: SetStat `$100`-`$116` video,
  `$11E`-`$128` audio; GetStat `$130` MV_Create, `$138` MA_Create.
* Seen: MV_SelStrm `$111` (d4 = `$03000230`), MV_Trigger `$113` (`$0802`, then
  `$0800`), MV_Play `$10E` (d6 = -2), MV_Window `$114` (0,0 736x544), MV_Pos
  `$10F` (16,8), MV_Abort, MA_Cntrl `$120` (`$00800080`), MA_Play `$124` (d6 = 3
  for movies, `$FFFF` for music), MA_Abort.
* All MPEG audio on the disc is MPEG-1 Layer II at 44.1 kHz.

### Hardware reference

MAME's `mcd212.cpp` (process_ica / process_dca) is a useful reference for the
display control instructions. In the ICA (vertical blank), only `$0x` STOP,
`$3x` reload-DCP-and-stop and `$5x` reload-VSR-and-stop end processing for the
field. The DCA (line) pointer is reloaded from DCP every field.

### Pointer origin (`PT_Org`, SS_PT function 4)

* d3 = x:y sets the origin of the coordinates the program sees. PT_Pos (3)
  and PT_Coord (GetStat 0) are relative to it, so coordinates can be negative.
* The menu uses origin 0,0 (absolute coordinates). During play the game sets
  the origin to the screen centre (384,280), sets the position to 0,0, reads
  the signed offset every frame and recentres. With the origin ignored, the
  position was clamped at 0 and Santa could only move right.

### Non-blocking F$Sleep and signals

* For run-ahead and save states, F$Sleep (from the Chaos Control port) does not
  block in the kernel: it yields and returns its own trap address, and the trap
  runs again after the yield. A signal delivered while a process is parked on
  that trap must end the sleep (OS-9 wakes a sleeper on any signal). Otherwise
  the handler returns to the trap, which keeps sleeping. Christmas Crisis'
  `snow()` waits that way for a flag set by its own field handler.

### Christmas Crisis display layout in play

* Plane A: scenery, one buffer the size of the level; it scrolls by moving the
  start address in its LCT at UCM line 30 (physical line 15).
* Plane B: transparent sprite layer (colour 0), two buffers about 2000 lines
  apart, each the size of the level, swapped every field (the game draws into
  one and writes the other's start address); same scroll offset as plane A.
* Lines 0-14 (HUD) come from the FCTs and do not scroll.
* Sprite plotters: `plot_santa` (24x24 block copy to a6-30614), `plot_enemy`
  (compiled sprite routine, destination at record+28, save-under at +40/+44),
  `plot_snowball` (destination a6-30594), `plot_score` (destination
  record+18). `plot_candy` draws into the scenery.
* The game updates every field (50 Hz) during play.
