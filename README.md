# Shamrock

An emulator for cheap MP3 players that boots real, unmodified Rockbox firmware
images in the browser. You see the player's screen, press its keys and hear its
sound. A headless program does the same for tests.

The YP3 and the TS17 run from releases and dev builds, the YP4, the M7, the D30, the YP3-T28M and
the TS28 from dev builds (Rockbox for those is in development, not released): the last two's menus answer taps, drags and swipes from the edges, and their keys. Vorbis, AAC and
Opus stutter in the YP3-T28M's first dev build, as they did on the player; that is
fixed in Rockbox since. Rockbox has no key yet that switches the YP4 or the M7 off; the
idle timer does.

Works on the YP3, checked in Chromium on a PC:

- A release package boots to the menu, with the card files it came with.
- Keys, the screen and its brightness, sleep and power-off.
- The files the player writes to its card.
- Playing WAV, FLAC, MP3, Vorbis, AAC and Opus: what comes out matches ffmpeg's
  decode of the same file (`test/sound.py`).

On an iPhone 12 only the speed test has run, and it is fast enough for them all
(`docs/cpu-core.md`). Not tested yet: the players themselves there, Firefox, and the sound against a recording
of a real player.

Its USB: the headless program connects the player to a USB/IP
client on this PC, Linux's own among them, with Rockbox's USB stack and driver as they are
(`docs/usb.md`).

The radio (not on the YP4 and the M7) finds a few stations that don't exist, each playing a few notes
(`test/radio.py`). The microphone works in Rockbox's recording screen on every player
(`test/microphone.py`; of the YP4, the M7 and the D30 with a build that records): it hears this
computer's or phone's own, open only while the player records, or a WAV file (`mic=`). A
player's own noise, and how loud its microphone really is, are not there: at Rockbox's default
gain the sound is recorded as loud as it comes.

The TS17 and the TS28 have Bluetooth: two of them find each other, side by side on the page or
in the headless program, and there is a headset to stream to (`docs/bluetooth.md`). The others don't have it yet.
Speeds are close to the player's, not exact, so don't use it to measure how fast
the firmware is. The TS17's and TS28's caches aren't modelled: their code in flash and in the
large RAM runs faster than on the player. On the YP3-T28M, eleven functions that run from flash take within 3% of the
time they take on a YP3-T28M (`test/flashtime.c`); reading data from flash is
charged 6% too much. The card, the display and code in RAM with other memory
traffic haven't been compared, and one build that stuttered with MP3 on a player
plays it cleanly here. On the YP4, the M7 and the D30 a frame takes the
time it does on the players, code in flash runs within 1% of a YP4's speed and reading
data from flash takes 4% longer than on an M7; the card is timed as the YP3's.
Of a real D30 only the lowest brightness has been tried, and its touch chip hasn't answered lately:
both work here.

The page is the player: its screen, and the keys it has. The header names the player and the
build; a tap on one opens a list to pick another. Pause is beside them, everything else under
*More*. Two keys at once are two fingers on the ring, or one thumb at its rim between two
directions: *More* says what they do on that player (Up + Left is Home on the YP3), and on a
computer the keyboard's keys are beside the player.

The page works without a connection: it starts from the browser's own copy. *Keep* beside a build
keeps that one until you delete it, *Keep all* under *More* every player's newest. On an
iPhone add it to the Home Screen first (Share, Add to Home Screen) and keep them there; what
Safari keeps isn't shared with it. *More* also adds test music and books to the players'
cards, and videos where the build has the Video Player.

*Real size*, there too, draws the screen as large as it is on the player, to see what is
too small for a finger. The page knows the iPhones; on anything else a bank card tells it the
display's size. The diagonals are in `web/players.js`, some of them guesses.

It contains no manufacturer's firmware and no boot ROM. It starts the Rockbox
image the way the boot loader would, and models only the hardware Rockbox's
own open drivers use.

## Building

    make                    # build/shamrock, the headless program
    make window             # build/shamrock-window: the same, in a window (SDL2)
    make wasm               # web/emu/shamrock.wasm; uses podman and Emscripten
    tools/fetch-release.sh 8e6f7061fd-261228 yp3 ts17
    python3 -m http.server -d web

`build/shamrock` without arguments prints its commands. `cpu PERCENT` slows the CPU
alone, for a guess at what a TS17 or TS28, faster here than the player, has to spare. arb
takes 50 for them. That is from one point only: an MPEG-1 video that keeps the CPU 52 %
busy here and 95 % on a real TS17. Nothing has been measured on a TS28, nor with other code. The YP3
needs no such guess: 86 songs and settings, played by one build here and on a real YP3-A,
left the CPU idle for the same share within 3 points in all but 4, and 0.5 points less there
on average; the same ten were too slow. A YP3-T28M and its own build agreed as well. The
equalizer and the bass boost cost more here than there, by up to 6 points. The YP4 is slower here: the real one had 5 points more to spare on average. `trap` and `call` let a
host talk to the firmware's own functions: `test/shell.py` uses them in place of a
USB serial port, to type into the shell that Rockbox's dev builds have.

The player's clock starts at the same date and time in every run, so a script gives the same
result on any day: `time=now` for this PC's, as in a window or with `usbip=`.

With `usbip=PORT` the player's USB cable leads to this PC: `docs/usb.md`.

`build/shamrock-window yp3 package=FILE window=0` runs a package in a window: the arrow keys,
Enter and Backspace (Back), Esc or H for Home, M Menu, P Power, + and −, and the mouse as a
finger. C shows what the YP4's round corners hide, and covers it again.

Both are GDB servers too, for the core, plugins and codecs: `docs/debugging.md`.

`tools/dev_build.py` builds a Rockbox commit for the page's list of dev builds, a touch
player's `--flavour vanilla` too; `--note` says what is new in it.

## Tests

    test/cpu_vs_qemu.py             # the CPU against QEMU's, instruction by instruction
    node test/card.mjs PACKAGE      # the card's saved changes
    test/open.py PLAYER PACKAGE...     # a link opens a plugin (?open)
    node test/demos.mjs [SITE]         # opens every demo; test/demo.mjs ENGINE: their pages
    node test/embed.mjs ENGINE PLAYER PACKAGE   # the slim view in another site's page (?embed)
    test/card_file.py PLAYER PACKAGE   # the card's image, written again over an older one
    test/sound.py PLAYER PACKAGE    # decoded sound against ffmpeg's (numpy)
    test/radio.py PLAYER PACKAGE    # the radio: scan, seek, names, sound, a song after it
    test/microphone.py PLAYER PACKAGE   # a WAV file into Rockbox's recording screen, sample for sample (mtools)
    test/playlist.py PLAYER PACKAGE FOLDER   # the test files from the first song to the last
    test/gestures.py PLAYER PACKAGE # taps, drags and swipes on a touch player
    test/window.py PLAYER PACKAGE   # the window, without a screen or a speaker (Pillow)
    test/everything.py PLAYER PACKAGE OUT   # every plugin and theme opened, with pictures; --before: what changed
    test/pictures.py PLAYER PACKAGE OUT    # pictures of every format in the Image Viewer, over a song
    test/shell.py PLAYER ELF PACKAGE       # a dev build's shell, by trap and call
    make build/test-musb && build/test-musb   # the SL6801's and SL6806's USB controller alone, high speed too
    test/usb.py PLAYER PACKAGE      # the player as a USB disk: read, write, pull the cable, eject
    make build/test-btc && build/test-btc     # the Bluetooth controller and the headset alone, and nonsense
    test/bluetooth.py BUILD BUILD   # two players linked by Bluetooth, dev builds; --games: Pong, chat, chess
    test/headset.py BUILD           # music with covers to the Bluetooth headset
    test/charge.py PLAYER PACKAGE   # an SL6806 player: when Rockbox charges it (minutes)
    test/usb_linux.py PLAYER PACKAGE    # the same by Linux's drivers, in a virtual machine
    node test/real.mjs              # the page with a real build (Chromium)
    node test/touch.mjs PLAYER PACKAGE    # the page with a touch player's build
    node test/two.mjs PACKAGE             # two players side by side: Pong by Bluetooth
    node test/microphone.mjs PACKAGE      # the page's microphone: asked for, recorded, off again (a YP3's)
    node test/talkie.mjs PACKAGE          # two players side by side talk with Rockie Talkie
    node test/headset.mjs PACKAGE         # music to the page's Bluetooth headset, from the menus
    node test/edges.mjs webkit PLAYER PACKAGE   # swipes from beside the screen (or chromium), ten of each
    node test/chords.mjs PACKAGE    # two fingers and long presses on the YP3's ring
    node test/keys.mjs PACKAGE      # quick presses after a hiccup, on the YP3
    node test/slow.mjs PLAYER PACKAGE     # the page on a host too slow for the player
    node test/even.mjs ENGINE PLAYER PACKAGE   # how evenly a flicked list scrolls on the page
    node test/page.mjs              # the page alone, with a stand-in emulator
    node test/webkit.mjs PLAYER PACKAGE   # keeping builds, in Safari's engine (playwright)
    node test/live.mjs, test/update.mjs   # the published page: a new visitor's, and one kept from before an update
    test/fetch_dev.py               # the site takes every player's dev build (jq)
    test/package_player.py          # which player a package is for
    test/flashtime.c                # a plugin that times code in flash, here and on a player

`cpu_vs_qemu.py` needs `make build/cputest`, qemu-system-arm and arm-none-eabi-gcc.

## Layout

- `emu/`: the emulator, in C. `cpu.c`, `decode.c`, `fpu.c`: the processor. `sl6801.c`: the
  chip of the YP3 and the YP3-T28M, and its sibling in the YP4, the M7 and the D30, the SL6806.
  `yp3.c`, `yp3t28m.c`, `yp4.c`, `m7.c`, `d30.c`: their boards. `lark.c`: the
  chip of the TS17 and the TS28. `tengsen.c`: their boards. `larkusb.c`: their USB controller. `larkbt.c`,
  `btc.c`, `air.c`: their Bluetooth, and what is between two of them; `headset.c`, `sbc.c`: a headset. `musb.c`: the USB controller of the
  first five; `usbhost.c`, `usbip.c`: the PC at the other end of its cable. `machine.h` is what lies between them.
- `web/`: the page. `app.js` runs it, `picker.js` has the lists of players and builds, `keep.js`
  what is kept, `players.js` the players: screens, keys, help. `drawing.js` draws them. `two.html`: two players side by side. `docs/interface.md`: what it and the emulator say to each other.
- `docs/cpu-core.md`: why it has its own processor core.

Licence: GPL-2.0-or-later, like Rockbox (`LICENSE`). Shamrock is a derived work: it learned from QEMU,
rsemu, zmu and mini-gdbstub, and contains XZ Embedded. `THIRD-PARTY.md` says what came from where.
