#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Plays the test files' playlist from the first song to the last in the
emulator, and looks for the middle of each song in what comes out, at its time.

    test/playlist.py PLAYER PACKAGE FOLDER [OUT] [--order N]

FOLDER: the test files (tools/fetch-extras.sh), with card/. OUT: a picture from
each song goes there. --order: -1 the list backwards, 1 and up one of its other
orders: what a song's start finds in the playback buffer depends on the songs
before it. A song that the player skipped is told as such. Needs build/shamrock, ffmpeg and numpy."""

import argparse
import random
import subprocess
import sys
import tempfile
from pathlib import Path

import numpy as np
from sound import FILES, ROOT, compare, press, rate, read, resampled, tap

LOOK_S = 5          # of each song's middle
EARLY_S, LATE_S = 1, 3      # than the songs before it say
SEARCH_S = 15               # so much later it is still found, and told
LEAST_DB = 15       # lossy codecs differ from ffmpeg's; another song is below 0

# The third row of Files, and the first of the folder's
ROWS = {"ts28": (188, 82), "yp3-t28m": (160, 72), "d30": (185, 58)}


def open_playlist(player: str) -> list[str]:
    """From switching on to the first song: Files, its last folder, the one file there"""
    there, start = FILES[player]
    if player in ROWS:
        return [*there, *(x for y in ROWS[player] for x in tap(120, y))]
    ms = 120 if player == "m7" else 80
    return [*there, *press("up", ms=ms), *start, *start]


def main() -> int:
    p = argparse.ArgumentParser(description=__doc__,
                                formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("player")
    p.add_argument("package")
    p.add_argument("folder", type=Path)
    p.add_argument("out", type=Path, nargs="?")
    p.add_argument("--order", type=int, default=0)
    a = p.parse_args()
    player, package, card, pictures = a.player, a.package, a.folder / "card", a.out
    playlist = next(card.glob("Playlists/*.m3u8"))
    songs = [card / line.lstrip("/") for line in playlist.read_text("utf-8-sig").splitlines()
             if line and not line.startswith("#")]
    if a.order < 0:
        songs.reverse()
    elif a.order:
        random.Random(a.order).shuffle(songs)
    failed = 0
    with tempfile.TemporaryDirectory(dir=ROOT / "build") as d:
        folder = Path(d)
        references = []
        for i, song in enumerate(songs):
            references.append(folder / f"{i}.wav")
            subprocess.run(["ffmpeg", "-v", "error", "-i", song, "-map", "a", "-ac", "2",
                            "-c:a", "pcm_s16le", references[-1]], check=True)
        seconds = [len(read(r)) / rate(r) for r in references]
        settings = folder / "fixed.cfg"
        settings.write_text("volume: 0\nshuffle: off\nrepeat: off\ndithering enabled: off\n"
                            "replaygain type: off\nidle poweroff: 0\nbacklight timeout: on\nplayback frequency: 44100\n")
        out = folder / "out.wav"
        lines = [*open_playlist(player)[:-1], f"wav {out}", "run 700"]
        for i, s in enumerate(seconds):
            lines += [f"run {round(s * 500)}", f"fb {folder / f'{i}.ppm'}", f"run {round(s * 500)}"]
        lines += [f"run {SEARCH_S * 1000}", "wav -"]
        ordered = folder / "list.m3u8"
        ordered.write_text("".join(f"/{song.relative_to(card)}\n" for song in songs))
        added = [f"add=/{f.relative_to(card)}={ordered if f == playlist else f}"
                 for f in sorted(card.rglob("*")) if f.is_file() and ".rockbox" not in f.parts]
        subprocess.run([ROOT / "build/shamrock", player, f"package={package}", *added,
                        f"add=/.rockbox/fixed.cfg={settings}"], check=True, text=True,
                       input="\n".join(lines) + "\n", stdout=subprocess.DEVNULL)
        got, at, missed = read(out), 0.0, 0.0
        hz = rate(out)

        def look(i: int, at: float) -> tuple[bool, float, str]:
            """Whether song I plays from AT on, how much later, and what to say"""
            s, song = seconds[i], songs[i]
            middle = at + s / 2 - LOOK_S / 2 - EARLY_S
            want = resampled(read(references[i]), rate(references[i]), hz)
            first = int((s - LOOK_S) / 2 * hz)
            want = want[first:first + LOOK_S * hz]
            if song.suffix == ".wma":      # Rockbox's decoder has the other sign than ffmpeg's
                want = -want
            heard = got[max(0, int(middle * hz)):int((middle + LOOK_S + SEARCH_S) * hz)]
            if len(heard) < len(want) or not heard.any():
                return False, 0.0, "nothing is heard"
            # the song's middle within what was heard then
            n = 1 << (len(heard) + len(want)).bit_length()
            f = np.fft.rfft(heard, n, axis=0) * np.conj(np.fft.rfft(want, n, axis=0))
            lag = min(int(np.argmax(np.fft.irfft(f.sum(axis=1), n)[:SEARCH_S * hz])),
                      len(heard) - len(want))
            left, right, ratio = compare(heard[lag:lag + len(want)], want)
            late = lag / hz - EARLY_S if ratio >= LEAST_DB else 0.0
            return (ratio >= LEAST_DB and late <= LATE_S and left > 0 and right > 0, late,
                    f"gain {left:.3f} {right:.3f}, {ratio:.0f} dB, begins at {at + late:.1f} s"
                    + (f", {late:.1f} s late" if late > .5 else ""))

        said = []
        for i, s in enumerate(seconds):
            good, late, what = look(i, at)
            if not good and missed:         # did it come in place of those not heard?
                good, late, what2 = look(i, at - missed)
                if good:
                    at, what = at - missed, what2
                    said = [(g, "skipped" if not g else w) for g, w in said]
            missed = 0.0 if good else missed + s
            at += late + s
            said.append((good, what))
            if pictures:
                pictures.mkdir(parents=True, exist_ok=True)
                (pictures / f"{i + 1:02}.ppm").write_bytes((folder / f"{i}.ppm").read_bytes())
        for i, (song, (good, what)) in enumerate(zip(songs, said, strict=True)):
            failed += not good
            print(f"{'ok  ' if good else 'FAIL'} {i + 1:2} {song.suffix[1:]:4} {song.stem}: {what}")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
