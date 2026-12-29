#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Music over Bluetooth, from an emulated player to the emulator's headset.

    test/headset.py BUILD [--air "loss 20"]... [--out DIR]

BUILD is the build folder of a TS28 or TS17 dev build. The headset is found by its name
and paired, three songs with covers of 1000 x 1000 play into each other in Now
Playing, and the headset's own button pauses them. None may be missing from what the
headset got, it may never have had nothing to play, and in the sound that ffmpeg
decodes from it each song's tones have to be there, without a silent 5 ms.
Needs build/shamrock, ffmpeg, arm-none-eabi-nm and objcopy (PREFIX: others), numpy, Pillow."""

import argparse
import re
import subprocess
import sys
import tempfile
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw

sys.path.insert(0, str(Path(__file__).resolve().parent))
from players import Players  # noqa: E402

SONG_S = 20
SONGS = ((400, 700, "#b03030"), (500, 900, "#3060b0"), (600, 1100, "#309050"))


def song(folder: Path, n: int) -> Path:
    left, right, colour = SONGS[n]
    cover, out = folder / f"{n}.jpg", folder / f"{n}.mp3"
    image = Image.effect_noise((1000, 1000), 60).convert("RGB")
    draw = ImageDraw.Draw(image)
    draw.ellipse((100, 100, 900, 900), fill=colour)
    draw.text((420, 330), str(n + 1), fill="white", font_size=300)
    image.save(cover, quality=90)
    subprocess.run(["ffmpeg", "-v", "error", "-f", "lavfi", "-i", f"sine={left}:d={SONG_S}",
                    "-f", "lavfi", "-i", f"sine={right}:d={SONG_S}", "-i", cover,
                    "-filter_complex", "[0][1]join=inputs=2:channel_layout=stereo,volume=2[a]",
                    "-map", "[a]", "-map", "2", "-c:v", "copy", "-disposition:v", "attached_pic",
                    "-b:a", "192k", "-id3v2_version", "3", "-metadata", f"title=Song {n + 1}",
                    "-metadata", "artist=Two tones", out], check=True)
    return out


def loudest(samples: np.ndarray) -> int:
    """Hz"""
    spectrum = np.abs(np.fft.rfft(samples * np.hanning(len(samples))))
    return round(np.argmax(spectrum) * 44100 / len(samples))


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("build", type=Path)
    parser.add_argument("--air", action="append", default=[])
    parser.add_argument("--out", type=Path)
    args = parser.parse_args()
    bad = 0

    def check(what: str, good: bool, got: object = "") -> None:
        nonlocal bad
        bad += not good
        print(f"{'ok  ' if good else 'FAIL'} {what}{'' if good else f': {got}'}", flush=True)

    with tempfile.TemporaryDirectory() as d:
        folder = Path(d)
        out = args.out or folder
        out.mkdir(parents=True, exist_ok=True)
        info = (args.build / "rockbox-info.txt").read_text()
        name = next(n for n in ("ts28", "ts17") if f"Target: {n}" in info)
        songs = [f"add=/Music/{n}.mp3={song(folder, n)}" for n in range(len(SONGS))]
        players = Players((name, args.build, ["set=bluetooth: on", "set=backlight timeout plugged: on",
                                *songs]))
        player = players.player[0]
        player.boot(usb="1", **{"return": "100000"})

        def headset() -> dict[str, float]:
            return {k: float(v) for k, v in re.findall(r"(\w+)=([\d.]+)", players.command("headset"))}

        players.command("headset on")
        players.run(7000)
        player.shell("bt stack scan")
        players.run(9000)
        found = re.search(r'([\d:A-F]{17}) .*"Shamrock Headset"', player.shell("bt stack list"))
        check("the headset is found", bool(found))
        if not found:
            return 1
        player.shell(f"bt stack connect {found[1]}")
        players.run(4000)
        check("it is connected, and its buttons are", players.command("headset").startswith("open remote=1"),
              players.command("headset"))

        for line in args.air:
            players.command(f"air {line}")
        sbc = folder / "headset.sbc"
        players.command(f"headset record {sbc}")
        player.shell("vol 0")
        player.shell("play " + ";".join(f"/Music/{n}.mp3" for n in range(len(SONGS))))
        player.shell("wps")
        for n in range(len(SONGS)):
            players.run(SONG_S * 1000 - (3000 if n == 0 else 0))
            players.pictures(out / f"song-{n + 1}.png")
        got = headset()
        print(f"    {players.command('headset')}\n    {players.command('bluetooth')}")
        check("nothing is missing", got["missing"] == got["bad"] == 0, got)
        check("it always had something to play", got["gaps"] == 0, got)
        check("the music came in its own time", abs(got["seconds"] - len(SONGS) * SONG_S + 3) < 1, got)

        players.command("headset press pause")
        players.run(8000)
        then = headset()
        # Rockbox sends 3 s of silence first
        check("its button pauses, and the stream ends", players.command("headset").startswith("open")
              and then["seconds"] - got["seconds"] < 4, then)
        players.command(f"headset record {folder / 'ours.pcm'}")
        players.command("headset press play")
        players.run(1500)
        check("and it goes on", headset()["seconds"] > then["seconds"] + .5, headset())
        players.close()
        ours = np.fromfile(folder / "ours.pcm", np.int16)
        check("the headset's own decoder makes sound of it", np.abs(ours[-20000:]).max() > 2000)

        pcm = subprocess.run(["ffmpeg", "-v", "error", "-f", "sbc", "-i", sbc, "-f", "s16le", "-"],
                             check=True, capture_output=True).stdout
        sound = np.frombuffer(pcm, np.int16).reshape(-1, 2)
        for n, (left, right, _) in enumerate(SONGS):
            at = int((n * SONG_S + SONG_S / 2) * 44100)
            heard = [loudest(sound[at:at + 44100, c]) for c in (0, 1)]
            check(f"song {n + 1} is heard", heard == [left, right], heard)
        window = sound[4410:int((len(SONGS) * SONG_S - 4) * 44100), 0]
        window = np.abs(window[:len(window) // 220 * 220].reshape(-1, 220).astype(int)).max(1)
        check("no silence, between the songs either", window.min() > window.max() / 4,
              f"{np.count_nonzero(window <= window.max() / 4) * 220 / 44100:.2f} s of it")
    return 1 if bad else 0


sys.exit(main())
