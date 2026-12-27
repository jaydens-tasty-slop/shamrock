#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Plays a stereo test signal in several formats in the emulator and compares
what comes out with ffmpeg's decode of the same file: level, channels, pitch,
gaps, pauses (the output waits, but no sample is lost), and how far below the signal
the difference is.

    test/sound.py PLAYER PACKAGE.tar.xz [wps=NAME] [FORMAT...]

wps=rockbox_failsafe: a Now Playing screen whose level meter is drawn all the time.

Needs build/shamrock, ffmpeg and numpy."""

import subprocess
import sys
import tempfile
import wave
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

import numpy as np

ROOT = Path(__file__).resolve().parent.parent
RATE, SECONDS = 44100, 14
# Of each song's middle: the output may lack so much of it. A block is 6 ms at most.
WHOLE_MS, PAUSED_MS = 10000, 12
# format: encoder arguments, and the least signal-to-difference ratio in dB.
# Rounding to 16 bits at the player's -8 dB for "volume 0" leaves 76.
FORMATS = {"wav": ([], 75), "flac": ([], 75), "mp3": (["-b:a", "192k"], 60),
           "ogg": (["-c:a", "libvorbis", "-q:a", "6"], 60),
           "m4a": (["-c:a", "aac", "-b:a", "192k"], 60),
           # pages of half a second: with ffmpeg's 1 s ones this signal is at the YP3s' limit, 28 KB
           "opus": (["-c:a", "libopus", "-b:a", "128k", "-page_duration", "500000"], 40)}



def signal() -> np.ndarray:
    """Left a sweep, right a chord under a tremolo, both with silence at the
    ends so that the start can be found"""
    t = np.arange(RATE * SECONDS) / RATE
    left = .5 * np.sin(2 * np.pi * (200 * t + (4000 - 200) / (2 * SECONDS) * t * t))
    right = .15 * sum(np.sin(2 * np.pi * f * t) for f in (440, 554.37, 659.25))
    right *= 1 + .5 * np.sin(2 * np.pi * 3 * t)
    edge = np.minimum(1, np.minimum(t, SECONDS - t) * 20)
    return np.stack([left * edge, right * edge], axis=1)


def rate(path: Path) -> int:
    with wave.open(str(path)) as w:
        return w.getframerate()


def read(path: Path) -> np.ndarray:
    with wave.open(str(path)) as w:
        return np.frombuffer(w.readframes(w.getnframes()), "<i2").reshape(-1, 2) / 32768


def press(*keys: str, ms: int = 80) -> list[str]:
    return [f"key {k} down" for k in keys] + [f"run {ms}"] + [f"key {k} up" for k in keys] + [
        "run 700"]


def tap(x: int, y: int) -> list[str]:
    return [f"touch 0 {x} {y} down", "run 90", f"touch 0 {x} {y} up", "run 1500"]


# From switching on to the list of the card's files with the test file in it, and
# what plays it: past the welcome screen where there is one, home, Files.
FILES = {"yp3": (["run 7000", *press("up", "left"), *press("select")], press("select")),
         "yp3-t28m": (["run 8000", *tap(90, 36), "run 3000", *tap(120, 75)], tap(120, 75)),
         "yp4": (["run 8000", *press("select")], press("select")),
         "m7": (["run 8000", *press("select", ms=120)], press("select", ms=120)),
         "d30": (["run 8000", *tap(120, 98)], tap(120, 98)),
         "ts17": (["run 7000", *press("power"), *press("select")], press("select")),
         "ts28": (["run 8000", *tap(90, 36), "run 1500", *tap(120, 75)], tap(120, 75))}


def play(player: str, package: str, file: Path, out: Path, wps: str = "") -> str:
    """The first file on the card, played from Files; the seconds it took"""
    settings = file.with_suffix(".cfg")
    settings.write_text("talk menu: off\nvolume: 0\nshuffle: off\nrepeat: off\ndithering enabled: off\n" + wps)
    there, start = FILES[player]
    parts = [out.with_suffix(f".{n}.wav") for n in range(3)]
    lines = [*there, f"wav {parts[0]}", *start, "run 1200", f"wav {parts[1]}", f"run {WHOLE_MS}",
             f"wav {parts[2]}", "run 6000", "wav -", "stats", f"fb {out.with_suffix('.ppm')}"]
    r = subprocess.run([ROOT / "build/shamrock", player, f"package={package}",
                        f"add=/{file.name}={file}", f"add=/.rockbox/fixed.cfg={settings}"],
                       input="\n".join(lines) + "\n", capture_output=True, text=True)
    with wave.open(str(out), "wb") as whole:
        whole.setparams((2, 2, max(map(rate, parts)), 0, "NONE", ""))
        for part in parts:
            with wave.open(str(part)) as w:
                whole.writeframes(w.readframes(w.getnframes()))
    return next((x for x in r.stdout.splitlines() if "instructions" in x), r.stdout + r.stderr)


def paused(out: Path) -> float:
    """ms that the output stood still in the song's middle"""
    with wave.open(str(out.with_suffix(".1.wav"))) as w:
        return WHOLE_MS - w.getnframes() * 1000 / w.getframerate()


def resampled(x: np.ndarray, rate_in: int, rate_out: int) -> np.ndarray:
    """X at RATE_OUT, with the step Rockbox's resampler takes: in 16.16 fixed
    point, so 48 kHz drifts by 0.4 samples a second"""
    if rate_in == rate_out:
        return x
    step = (rate_in << 16) // rate_out / 65536
    n = 1 << len(x).bit_length()
    fine = np.fft.irfft(np.fft.rfft(x, n, axis=0), n * 8, axis=0)[:len(x) * 8] * 8
    at = np.arange(int(len(x) / step)) * step * 8
    return np.stack([np.interp(at, np.arange(len(fine)), fine[:, c]) for c in (0, 1)], axis=1)


def compare(got: np.ndarray, want: np.ndarray) -> tuple[float, float, float]:
    """Gains of left and right, and signal over difference in dB, at the best
    alignment; resampling shifts by parts of a sample"""
    n = 1 << (len(got) + len(want)).bit_length()
    f_got, f_want = np.fft.rfft(got, n, axis=0), np.fft.rfft(want, n, axis=0)
    lag = int(np.argmax(np.fft.irfft((f_got * np.conj(f_want)).sum(axis=1), n)))
    turn = -2j * np.pi * np.arange(n // 2 + 1)[:, None] / n

    def at(shift: float) -> tuple[float, float, float]:
        w = np.fft.irfft(f_want * np.exp(turn * shift), n, axis=0)[:len(got)]
        gains = [float((got[:, c] @ w[:, c]) / (w[:, c] @ w[:, c])) for c in (0, 1)]
        error = ((got - w * gains) ** 2).sum()
        return *gains, 10 * float(np.log10((got ** 2).sum() / max(error, 1e-20)))

    best, step = float(lag), .5
    while step > .002:
        best = max((best - step, best, best + step), key=lambda x: at(x)[2])
        step /= 2
    return at(best)


def check(player: str, package: str, name: str, folder: Path, wps: str) -> bool:
    arguments, least = FORMATS[name]
    source, file = folder / f"{name}-in.wav", folder / f"test.{name}"
    out, reference = folder / f"{name}-out.wav", folder / f"{name}-ref.wav"
    with wave.open(str(source), "wb") as w:
        w.setnchannels(2)
        w.setsampwidth(2)
        w.setframerate(RATE)
        w.writeframes((signal() * 32767).round().astype("<i2").tobytes())
    ffmpeg = ["ffmpeg", "-v", "error", "-y", "-i"]
    subprocess.run([*ffmpeg, source, *arguments, file], check=True)
    subprocess.run([*ffmpeg, file, reference], check=True)
    stats = play(player, package, file, out, wps)
    got = read(out)
    if not len(got) or not got.any():
        print(f"FAIL {name}: silence ({stats})")
        return False
    left, right, ratio = compare(got, resampled(read(reference), rate(reference), rate(out)))
    ms = paused(out)
    good = ratio >= least and abs(left - right) < .01 and left > 0 and ms <= PAUSED_MS
    print(f"{'ok  ' if good else 'FAIL'} {name}: gain {left:.4f} {right:.4f} at {rate(out)} Hz, "
          f"difference {ratio:.1f} dB below the signal (at least {least}), paused {ms:.0f} ms "
          f"of {WHOLE_MS} (at most {PAUSED_MS})")
    return good


def main() -> int:
    if len(sys.argv) < 3:
        raise SystemExit(__doc__)
    player, package, *names = sys.argv[1:]
    wps = "".join(f"wps: /.rockbox/wps/{n[4:]}.wps\n" for n in names if n.startswith("wps="))
    names = [n for n in names if not n.startswith("wps=")] or list(FORMATS)
    with tempfile.TemporaryDirectory(dir=ROOT / "build") as d, ThreadPoolExecutor(3) as pool:
        folders = {n: Path(d, n) for n in names}
        for f in folders.values():
            f.mkdir()
        results = list(pool.map(lambda n: check(player, package, n, folders[n], wps), folders))
    return 0 if all(results) else 1


if __name__ == "__main__":
    sys.exit(main())
