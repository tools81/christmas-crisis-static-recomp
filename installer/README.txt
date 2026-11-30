Christmas Crisis - native Windows version of the Philips CD-i game
===================================================================

You need your own disc image of Christmas Crisis (Europe) for the CD-i: a .cue
and .bin pair with raw 2352-byte sectors. It is not included.

Starting
--------
Run xmascrisis.exe. The first time, it asks for the disc image (unless the
installer already asked). The path is stored in xmascrisis.ini next to the
program. You can also put the .cue/.bin in a "rom" folder next to it.

Everything the game writes stays in this folder: xmascrisis.ini and the saves
folder (high scores, save states, display settings, recomp.log). Nothing goes
to AppData or your user folder. Copy the folder anywhere, for example to a USB
stick, and it keeps working.

Controls
--------
  Move Santa / pointer  arrow keys (Shift: faster), mouse, gamepad stick or d-pad
  Button 1 (jump/select) Z, Space, A, left mouse button; gamepad A
  Button 2               X, Ctrl, S, right mouse button; gamepad B or Y
  Click in the window to confine the hidden mouse cursor to it (Alt+Tab
  releases it).

  F2   quicksave to the current slot
  F3   next save slot (0-9)
  F4   load the current slot
  F5   invincibility on/off (Santa only; enemies are unaffected)
  F6   sprite interpolation on/off (60 pictures a second)
  F7   run-ahead 0 / 1 / 2 fields (less input lag; default 1)
  F9   aspect ratio: 4:3 with blurred sides, 4:3, stretch, zoom
  F10  filter: sharp, smooth, CRT, nearest, Cartoon HD, Cartoon HD+
  F11  fullscreen (also Alt+Enter)
  Tab  hold to fast-forward
  Esc  quit

xmascrisis.ini options
----------------------
  rom=C:\path\to\Christmas Crisis (Europe).cue
  runahead=1          0, 1 or 2
  interp_sprites=1    0 or 1
  update_check=1      0 turns off the check for a newer version at start-up
  update_token=...    a GitHub token with read access to the release
                      repository; needed while that repository is private
                      (or set XMASCRISIS_GH_TOKEN)

Updates
-------
At start-up the game checks the project's GitHub releases. If a newer version
exists it asks whether to install it, downloads it, replaces the program files
(your saves and xmascrisis.ini are kept) and starts again.

Command line
------------
  xmascrisis.exe [disc image] [--fullscreen] [--windowed] [--filter N]
                 [--aspect N] [--runahead N] [--no-interp-sprites]
                 [--invincible] [--no-update] [--portable] [--version]

The program is always portable; --portable is accepted for scripts and
shortcuts that pass it.
