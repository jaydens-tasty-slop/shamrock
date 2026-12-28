#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""The window's program, without a screen or a speaker: the page's keys, the
mouse as a finger, the sound, the pace, and closing it.

    make window; test/window.py PLAYER PACKAGE.tar.xz


SDL draws into memory; window_events.c hands it the events and is its sound card. A GDB halts the player meanwhile: the window still draws and closes."""

import os
import socket
import subprocess
import sys
import tempfile
import time
import wave
from pathlib import Path

import sound
from PIL import Image, ImageChops, ImageDraw

HERE = Path(__file__).resolve().parent
BUILD = HERE.parent / "build"
ESC, DOWN, C = 41, 81, 6
ROUND = {"yp4"}                  # corners
TOUCH = {"yp3-t28m", "ts28", "d30"}
BOOT_MS = 9000


def check(what, ok):
    print(f"window: {'ok  ' if ok else 'FAIL'} {what}")
    check.failed |= not ok


check.failed = False


def run(player, package, folder, events, *args, commands=""):
    script, played = folder / "events", folder / "sound.raw"
    script.write_text("".join(f"{ms} {what}\n" for ms, what in events))
    env = os.environ | {"WINDOW_EVENTS": str(script), "SDL_VIDEODRIVER": "dummy",
                        "LD_PRELOAD": str(folder / "window_events.so"),
                        "SDL_AUDIODRIVER": "dummy", "WINDOW_SOUND": str(played)}
    started = time.monotonic()
    done = subprocess.run([BUILD / "shamrock-window", player, f"package={package}", "window=0",
                           *args], env=env, input=commands, capture_output=True, text=True,
                          timeout=60)
    return done, time.monotonic() - started, played


def press(at, key, ms=100):
    return [(at, f"key {key} 1"), (at + ms, f"key {key} 0")]


def tap(at, x, y):
    return [(at, f"mouse {x} {y} 1"), (at + 80, f"mouse {x} {y} 1"), (at + 100, f"mouse {x} {y} 0")]


def differ(a, b, top=0):
    """Below row TOP, which has the clock"""
    a, b = (Image.open(f).convert("RGB") for f in (a, b))
    box = (0, top, *a.size)
    return ImageChops.difference(a.crop(box), b.crop(box)).getbbox() is not None


def music(player, package, folder):
    """A song played: what the PC's sound card gets is what the player made,
    without a gap"""
    song, wav = folder / "test.wav", folder / "out.wav"
    with wave.open(str(song), "wb") as w:
        w.setnchannels(2)
        w.setsampwidth(2)
        w.setframerate(sound.RATE)
        w.writeframes((sound.signal() * 32767).round().astype("<i2").tobytes())
    there, start = sound.FILES[player]
    lines = [*there, f"wav {wav}", *start, "run 5000", "wav -"]
    _, _, played = run(player, package, folder, [(60000, "quit")], "step=1", f"add=/{song.name}={song}",
                       commands="\n".join([*lines, "quit"]) + "\n")
    with wave.open(str(wav)) as w:
        made = w.readframes(w.getnframes())
    # from the first sound on, less what was still waiting at the end
    first = len(made) - len(made.lstrip(b"\0")) & ~3
    piece = made[first:first + 3 * sound.RATE * 4]
    check(f"three seconds of music reach the PC whole ({len(made) // 4} frames made)",
          len(piece) == 3 * sound.RATE * 4 and piece in played.read_bytes())


def corners(player, package, folder):
    """Covered as by the glass, and whole after C; the rest is the same"""
    covered, whole = folder / "covered.bmp", folder / "whole.bmp"
    run(player, package, folder, [*press(BOOT_MS - 1000, ESC), (BOOT_MS, f"shot {covered}"), *press(BOOT_MS + 200, C),
                                  (BOOT_MS + 700, f"shot {whole}"), (BOOT_MS + 900, "quit")])
    a, b = (Image.open(f).convert("RGB") for f in (covered, whole))
    scale = a.width // 240
    ends = [a.getpixel((x, y)) for x in (1, a.width - 2) for y in (1, a.height - 2)]
    differs = ImageChops.difference(a, b).convert("L").point(lambda v: 255 * (v > 0))
    inside = Image.new("L", a.size)
    edge = 2 * scale            # the arc's steps are a panel pixel wide
    ImageDraw.Draw(inside).rounded_rectangle((edge, edge, a.width - edge - 1, a.height - edge - 1),
                                             64 * scale - edge, fill=255)
    check("round corners, and the whole picture after C",
          not any(map(any, ends)) and differs.getbbox() is not None
          and ImageChops.multiply(differs, inside).getbbox() is None)


def main():
    player, packed = sys.argv[1], Path(sys.argv[2]).resolve()
    flags = subprocess.run(["pkg-config", "--cflags", "sdl2"], capture_output=True, text=True,
                           check=True).stdout.split()
    with tempfile.TemporaryDirectory() as tmp:
        folder = Path(tmp)
        subprocess.run(["cc", "-shared", "-fPIC", "-O2", "-o", folder / "window_events.so",
                        HERE / "window_events.c", *flags], check=True)
        package = folder / "package.tar"        # unpacked: the pace is measured
        with package.open("wb") as out:
            subprocess.run(["xz", "-dc", packed], stdout=out, check=True)
        shots = [folder / f"{i}.bmp" for i in range(4)]
        t = BOOT_MS + 1000
        # past the welcome screen; then a row of the menu
        go = tap(t + 100, 100, 200) if player in TOUCH else press(t + 100, DOWN)
        events = [*press(t - 1000, ESC), (t, f"shot {shots[0]}"), *go,
                  (t + 1500, f"shot {shots[1]}"), (t + 3000, "quit")]
        done, seconds, _ = run(player, package, folder, events)
        check("it says why it ended", "window closed" in done.stderr and not done.returncode)
        check(f"a player's pace: {seconds:.1f} s", (t + 2900) / 1000 < seconds < t / 1000 + 4.5)
        top = Image.open(shots[0]).height // 8
        check("a tap" if player in TOUCH else "Home and a key",
              all(s.exists() for s in shots[:2]) and differ(shots[0], shots[1], top))
        if player in ROUND:
            corners(player, package, folder)
        music(player, package, folder)
        with socket.socket() as probe:
            probe.bind(("127.0.0.1", 0))
            port = probe.getsockname()[1]
        with (folder / "gdb.txt").open("w") as out:
            gdb = subprocess.Popen(["gdb", "-q", "-nx", "-batch", "-ex",
                                    f"target remote 127.0.0.1:{port}", "-ex", "stepi",
                                    "-ex", "python import time; time.sleep(3)",
                                    "-ex", "x/i $pc", "-ex", "stepi"],
                                   stdin=subprocess.DEVNULL, stdout=out,
                                   stderr=subprocess.STDOUT)
            done, seconds, _ = run(player, package, folder, [(1500, f"shot {shots[2]}"),
                                                             (2000, "quit")], f"gdb={port}")
            gdb.wait(20)
        said = (folder / "gdb.txt").read_text()
        check("halted by GDB, it still draws", shots[2].exists())
        check("closed, GDB can still look, and is then told",
              "=> 0x" in said and "exited normally" in said and seconds < 6)
    print(f"window: {'FAILED' if check.failed else 'all passed'}")
    return check.failed


if __name__ == "__main__":
    sys.exit(main())
