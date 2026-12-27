#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Taps, a drag and swipes from the edges on a touch player, timed by the
player's own clock and begun at 20 different moments: the firmware looks at
the panel only so often, and each must work whenever it begins.

    test/gestures.py PLAYER PACKAGE.tar.xz

Needs build/shamrock."""

import subprocess
import sys
import tempfile
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
STATUS_BAR = 26
BOOT_MS = 8000       # the screen goes dark at 17 s, and a tap then only lights it
STEP = 8                # ms between a stroke's points


def tap(x: int, y: int) -> list[str]:
    return [f"touch 0 {x} {y} down", "run 90", f"touch 0 {x} {y} up", "run 2000"]


def stroke(x: int, y: int, x2: int, y2: int, hold: int = 0, ms: int = 150) -> list[str]:
    lines = [f"touch 0 {x} {y} down", "run 40"]     # a finger lands before it moves
    for t in range(STEP, ms + 1, STEP):
        lines += [f"run {STEP}", f"touch 0 {x + (x2 - x) * t // ms} {y + (y2 - y) * t // ms} down"]
    return [*lines, f"run {hold}", f"touch 0 {x2} {y2} up", "run 2000"]


# each with the screen it leaves, on the 240x320 players
TALL = {
    "home": tap(90, 36),        # closes a new card's welcome screen
    "settings": tap(120, 212),
    "back": stroke(3, 160, 170, 160),
    "settings again": tap(120, 212),
    "deeper": tap(120, 98),
    "dragged": stroke(120, 270, 120, 150, hold=300),
    "home again": stroke(120, 317, 120, 120),
    # Settings > Playback Settings > Shuffle, at No; Yes; and No once more
    "shuffle off": [*tap(120, 212), *tap(120, 117), *tap(120, 73)],
    "shuffle on": [*tap(120, 117), *tap(120, 73)],
    "shuffle off again": [*tap(120, 73), *tap(120, 73)],
}
# the D30's 240x296: a new card has no welcome screen, and four rows show
WATCH = {
    "home": ["run 500"],
    "settings": tap(120, 268),
    "back": stroke(4, 150, 190, 150),
    "settings again": tap(120, 212),
    "deeper": tap(120, 98),
    "dragged": stroke(120, 240, 120, 120, hold=300),
    "home again": stroke(120, 290, 120, 110),
    "shuffle off": [*tap(120, 212), *tap(120, 155), *tap(120, 98)],
    "shuffle on": [*tap(120, 155), *tap(120, 98)],
    "shuffle off again": [*tap(120, 98), *tap(120, 98)],
}


def wrong(player: str, package: str, later: int) -> list[str]:
    """What went wrong with everything LATER ms later"""
    steps, width, height = (WATCH, 240, 296) if player == "d30" else (TALL, 240, 320)
    with tempfile.TemporaryDirectory(dir=ROOT / "build") as folder:
        lines = [f"run {BOOT_MS + later}"]
        for name, does in steps.items():
            lines += [*does, f"fb {folder}/{name.replace(' ', '-')}"]
        r = subprocess.run([ROOT / "build/shamrock", player, f"package={package}", "time=1766430000"],
                       input="\n".join(lines) + "\n", capture_output=True, text=True, check=True)
        if "error" in r.stdout:
            raise SystemExit(r.stdout)
        shown = {name: (Path(folder) / name.replace(" ", "-")).read_bytes()
                 [-width * (height - STATUS_BAR) * 3:] for name in steps}
    return [what for what, ok in {
        "a tap opens a row": shown["settings"] != shown["home"],
        "a swipe from the left edge goes back": shown["back"] != shown["settings"]
        and shown["settings again"] == shown["settings"],
        "a tap opens a row of the next menu": shown["deeper"] != shown["settings again"],
        "a drag scrolls": shown["dragged"] != shown["deeper"],
        "a swipe up from the bottom edge goes home": shown["home again"] == shown["back"],
        "a tap on a setting's value sets it": shown["shuffle on"] != shown["shuffle off"]
        and shown["shuffle off again"] == shown["shuffle off"],
    }.items() if not ok]


def main() -> int:
    player, package = sys.argv[1:]
    moments = range(0, 40, 2)
    with ThreadPoolExecutor(4) as pool:
        results = list(pool.map(lambda later: wrong(player, package, later), moments))
    for later, what in zip(moments, results):
        if what:
            print(f"FAIL {later} ms later: not so: {'; '.join(what)}")
    print(f"{sum(not w for w in results)} of {len(results)} ok")
    return any(results)


if __name__ == "__main__":
    sys.exit(main())
