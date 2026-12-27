#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Opens a picture of each format in a package's Image Viewer while a song
plays, each in an emulator of its own:

    test/pictures.py PLAYER PACKAGE.tar.xz OUT [--jobs N]

A player that stops, a picture whose four colours aren't on the screen, or a
song that isn't heard meanwhile fails (on the YP3 and the YP3-T28M any plugin
ends the music: there it isn't listened to). A touch player's viewer has a hint
over the first picture, which a tap closes, and where a picture needs the
music's memory it asks: the same tap answers, the next one closes the hint. OUT gets pictures.png, for a look. Needs
build/shamrock, ffmpeg, numpy and Pillow."""

import argparse
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

import numpy as np
from everything import HOME, Player, sheets
from gestures import stroke, tap
from PIL import Image
from sound import press, read

COLOURS = ((220, 30, 30), (30, 180, 40), (30, 60, 220), (240, 210, 30))
SMALL, PHOTO = (320, 400), (3000, 4000)
# name, size, what Pillow's save() is told; the large ones have to be shrunk
PICTURES = [
    ("jpeg.jpg", SMALL, {"subsampling": 2}), ("full-colour.jpg", SMALL, {"subsampling": 0}),
    ("grey.jpg", SMALL, {}), ("photo.jpg", PHOTO, {"subsampling": 2}),
    ("progressive.jpg", (1200, 1600), {"progressive": True}),
    ("png.png", SMALL, {}), ("large.png", (1200, 1600), {}), ("bmp.bmp", SMALL, {}),
    ("gif.gif", (90, 120), {}),
]


def draw(path: Path, size: tuple[int, int], how: dict[str, object]) -> None:
    w, h = size
    im = Image.new("RGB", size)
    for i, c in enumerate(COLOURS):
        im.paste(c, (i % 2 * w // 2, i // 2 * h // 2, w, h))
    if path.stem == "grey":
        im = im.convert("L")
    im.save(path, **how)


def missing(screen: Image.Image, grey: bool) -> int:
    """How many of the colours have less than a fiftieth of the screen"""
    want = Image.new("RGB", (len(COLOURS), 1))
    want.putdata(COLOURS)
    if grey:
        want = want.convert("L").convert("RGB")
    seen = np.asarray(screen).astype(int).reshape(-1, 3)
    return sum(float((abs(seen - c).max(axis=1) < 24).mean()) < .02
               for c in np.asarray(want).astype(int).reshape(-1, 3))


def main() -> None:
    p = argparse.ArgumentParser(description=__doc__,
                                formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("player")
    p.add_argument("package", type=Path)
    p.add_argument("out", type=Path)
    p.add_argument("--jobs", type=int, default=4)
    a = p.parse_args()
    a.out.mkdir(parents=True, exist_ok=True)
    plain, song = a.out / "package.tar", a.out / "song.mp3"
    with plain.open("wb") as f:
        subprocess.run(["xz", "-dc", a.package], stdout=f, check=True)
    subprocess.run(["ffmpeg", "-v", "error", "-y", "-f", "lavfi", "-i", "sine=440:duration=120",
                    "-af", "volume=15dB", song], check=True)
    player, failed = Player(a.player, plain, a.out), list[str]()
    # from Now Playing back to the shortcuts, with the first one selected
    back = [*HOME[a.player], *press("up", ms=120)] if not player.touch else stroke(120, 290, 120, 110) if (
        a.player == "d30") else stroke(120, 317, 120, 120)

    def picture(this: tuple[str, tuple[int, int], dict[str, object]]) -> tuple[str, list[Image.Image]]:
        name, size, how = this
        path, sound = a.out / name, a.out / f"{name}.wav"
        draw(path, size, how)
        more = [*tap(120, 225), "run 8000", "fb"] * 2 if player.touch else []
        (_, before, *after), state = player.run(
            name, [("file", "/song.mp3"), ("file", f"/{name}")],
            [*player.item(0), "run 4000", *back, "run 500", *player.item(0), "run 800", "fb",
             *player.item(1), "run 60000", f"wav {sound}", "run 2000", "wav -", "fb", *more],
            {"song.mp3": song, name: path})
        heard = read(sound)
        sound.unlink()
        if state != "running":
            failed.append(f"{name}: the player is {state}")
        elif n := min(missing(s, "grey" in name) for s in after):
            failed.append(f"{name}: {n} of its {len(COLOURS)} colours are missing")
        elif not a.player.startswith("yp3") and (len(heard) < 1.5 * 44100 or abs(heard).max() < .005):
            failed.append(f"{name}: no song")
        return name, [before, *after]

    with ThreadPoolExecutor(a.jobs) as pool:
        sheets(a.out, "pictures", list(pool.map(picture, PICTURES)))
    plain.unlink()
    print(f"{a.player}: {len(PICTURES)} pictures, {len(failed)} failed")
    print("\n".join(f"FAIL {f}" for f in sorted(failed)))
    sys.exit(bool(failed))


if __name__ == "__main__":
    main()
