# Shamrock

An emulator for cheap MP3 players that boots real, unmodified Rockbox firmware
images in the browser. You see the player's screen, press its keys and hear its
sound. A headless program does the same for tests.

**Early test.** The YP3 runs, and the YP3-T28M from a dev build: its menus answer
taps, drags and swipes from the edges, and its keys. Vorbis, AAC and Opus stutter
in its first dev build, as they did on the player; that is fixed in Rockbox since.

Works on the YP3, checked in Chromium on a PC:

- A release package boots to the menu, with the card files it came with.
- Keys, the screen and its brightness, sleep and power-off.
- The files the player writes to its card.
- Playing WAV, FLAC, MP3, Vorbis, AAC and Opus: what comes out matches ffmpeg's
  decode of the same file (`test/sound.py`).

Not tested yet: any iPhone, Safari or Firefox, and the sound against a recording
of a real player.

Not there: the radio, the microphone (it records silence), Bluetooth and USB.
Speeds are close to the player's, not exact, so don't use it to measure how fast
the firmware is. Eleven functions that run from flash take within 3% of the
time they take on a YP3-T28M (`test/flashtime.c`); reading data from flash is
charged 6% too much. The card, the display and code in RAM with other memory
traffic haven't been compared, and one build that stuttered with MP3 on a player
plays it cleanly here.

It contains no manufacturer's firmware and no boot ROM. It starts the Rockbox
image the way the boot loader would, and models only the hardware Rockbox's
own open drivers use.

## Building

    make                    # build/shamrock, the headless program
    make wasm               # web/emu/shamrock.wasm; uses podman and Emscripten
    tools/fetch-release.sh d6e563558b-261222 yp3
    python3 -m http.server -d web

`build/shamrock` without arguments prints its commands.

`tools/dev_build.py` builds a Rockbox commit for the page's list of dev builds.

## Tests

    test/cpu_vs_qemu.py             # the CPU against QEMU's, instruction by instruction
    node test/card.mjs PACKAGE      # the card's saved changes
    test/sound.py yp3 PACKAGE       # decoded sound against ffmpeg's (numpy)
    node test/real.mjs              # the page with a real build (Chromium)
    node test/touch.mjs PACKAGE     # the page with a YP3-T28M build, by touch
    node test/page.mjs              # the page alone, with a stand-in emulator
    test/flashtime.c                # a plugin that times code in flash, here and on a player

`cpu_vs_qemu.py` needs `make build/cputest`, qemu-system-arm and arm-none-eabi-gcc.

## Layout

- `emu/`: the emulator, in C. `cpu.c`, `decode.c`, `fpu.c`: the processor. `sl6801.c`: the
  chip of the YP3 and the YP3-T28M. `yp3.c`, `yp3t28m.c`: their boards. `machine.h`
  is what lies between them.
- `web/`: the page. `docs/interface.md`: what it and the emulator say to each other.
- `docs/cpu-core.md`: why it has its own processor core.

Licence: GPL-2.0-or-later, like Rockbox. See `LICENSE` and `THIRD-PARTY.md`.
