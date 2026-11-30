# Third-party code

## pl_mpeg.h

MPEG-1 video and MPEG-1 Audio Layer II decoder and MPEG-PS demultiplexer by
Dominic Szablewski (https://github.com/phoboslab/pl_mpeg), used by
`runtime/fmv.c` to emulate the Digital Video Cartridge.

Local changes:

* The SCR/PTS reader shifts in 64 bits. Upstream overflowed an `int` on
  timestamp bit 32 (from the Chaos Control port).
* `plm_audio_decode_header` checks that bitrate, sample rate and mode are
  unchanged only for a header it had to resync to (marked `[recomp change]`).
  Upstream rejects every frame whose mode differs from the first one, which
  silences streams that start with a stereo frame and continue in joint
  stereo (from the Lost Eden port).

MIT License

Copyright (c) 2019 Dominic Szablewski

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
