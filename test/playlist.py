#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Plays the test files' playlist from the first song to the last in the
emulator, and looks for the middle of each song in what comes out, at its time.

    test/playlist.py PLAYER PACKAGE FOLDER [OUT]

FOLDER: the test files (tools/fetch-extras.sh), with card/. OUT: a picture from
each song goes there. Needs build/shamrock, ffmpeg and numpy."""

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
ROWS = {"ts28": (188, 82), "yp3-t28m": (160, 72)}


def open_playlist(player: str) -> list[str]:
    """From switching on to the first song: Files, its last folder, the one file there"""
    there, start = FILES[player]
    if player in ROWS:
        return [*there, *(x for y in ROWS[player] for x in tap(120, y))]
    ms = 120 if player == "m7" else 80
    return [*there, *press("up", ms=ms), *start, *start]


def main() -> int:
    if len(sys.argv) < 4:
        raise SystemExit(__doc__)
    player, package, card = sys.argv[1], sys.argv[2], Path(sys.argv[3], "card")
    pictures = Path(sys.argv[4]) if len(sys.argv) > 4 else None
    playlist = next(card.glob("Playlists/*.m3u8"))
    songs = [card / line.lstrip("/") for line in playlist.read_text("utf-8-sig").splitlines()
             if line and not line.startswith("#")]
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
        added = [f"add=/{f.relative_to(card)}={f}" for f in sorted(card.rglob("*"))
                 if f.is_file() and ".rockbox" not in f.parts]
        subprocess.run([ROOT / "build/shamrock", player, f"package={package}", *added,
                        f"add=/.rockbox/fixed.cfg={settings}"], check=True, text=True,
                       input="\n".join(lines) + "\n", stdout=subprocess.DEVNULL)
        got, at = read(out), 0.0
        hz = rate(out)
        for i, (song, reference, s) in enumerate(zip(songs, references, seconds, strict=True)):
            middle = at + s / 2 - LOOK_S / 2 - EARLY_S
            want = resampled(read(reference), rate(reference), hz)
            first = int((s - LOOK_S) / 2 * hz)
            want = want[first:first + LOOK_S * hz]
            if song.suffix == ".wma":      # Rockbox's decoder has the other sign than ffmpeg's
                want = -want
            heard = got[int(middle * hz):int((middle + LOOK_S + SEARCH_S) * hz)]
            if len(heard) < len(want) or not heard.any():
                left = right = 0.0
                ratio, late = -99.0, 0.0
            else:       # the song's middle within what was heard then
                n = 1 << (len(heard) + len(want)).bit_length()
                f = np.fft.rfft(heard, n, axis=0) * np.conj(np.fft.rfft(want, n, axis=0))
                lag = min(int(np.argmax(np.fft.irfft(f.sum(axis=1), n)[:SEARCH_S * hz])),
                          len(heard) - len(want))
                left, right, ratio = compare(heard[lag:lag + len(want)], want)
                late = lag / hz - EARLY_S if ratio >= LEAST_DB else 0.0
                at += late
            good = ratio >= LEAST_DB and late <= LATE_S and left > 0 and right > 0
            failed += not good
            print(f"{'ok  ' if good else 'FAIL'} {i + 1:2} {song.suffix[1:]:4} {song.stem}: "
                  f"gain {left:.3f} {right:.3f}, {ratio:.0f} dB, begins at {at:.1f} s"
                  + (f", {late:.1f} s late" if late > .5 else ""))
            at += s
            if pictures:
                pictures.mkdir(parents=True, exist_ok=True)
                (pictures / f"{i + 1:02}.ppm").write_bytes((folder / f"{i}.ppm").read_bytes())
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
