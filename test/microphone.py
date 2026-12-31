#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""The microphone, through Rockbox's own recording screen: what a WAV file says to
it (mic=FILE) is in the recording, sample for sample from the first to the last,
as long as the recording took; at another rate it has its pitch and its level;
the gain is heard; the player listens while that screen is open and not after it.
And with build/shamrock-window, the PC's microphone (window_events.c plays it).

    test/microphone.py PLAYER PACKAGE.tar.xz [OUT]

Of the YP4, the M7 and the D30: a build that records. OUT keeps the recordings.
Needs build/shamrock, mtools and numpy."""

import os
import subprocess
import sys
import tempfile
import wave
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

import numpy as np
from sound import ROOT, press, rate, read, tap

RATE = 44100
TOUCH = {"yp3-t28m": (120, 160), "ts28": (120, 160), "d30": (120, 143)}
WELCOME = {"yp3": press("up", "left"), "ts17": press("power"), "ts28": tap(120, 280)}
# the gain's setting: the default, a lower one (the Larks' in tenths of a dB), and by how many dB
GAINS = {"ts17": (365, 265, 10), "ts28": (365, 265, 10), "yp3": (84, 64, 10),
         "yp3-t28m": (84, 64, 10), "yp4": (72, 52, 10), "m7": (72, 52, 10), "d30": (72, 52, 10)}
SECONDS = 20


def write(path: Path, x: np.ndarray, hz: int) -> None:
    with wave.open(str(path), "wb") as w:
        w.setparams((1 if x.ndim == 1 else x.shape[1], 2, hz, 0, "NONE", ""))
        w.writeframes((x * 32767).round().astype("<i2").tobytes())


def start(player: str) -> list[str]:
    """Begins a recording. A finger's way needs Rockbox's grid of nine buttons on the
    touch panel: its centre"""
    if player in TOUCH:
        x, y = TOUCH[player]
        return [f"touch 0 {x} {y} down", "run 120", f"touch 0 {x} {y} up", "run 700"]
    return press("select", ms=120)


def back(player: str) -> list[str]:
    """Ends it; once more: leaves the screen"""
    if player in TOUCH:
        return press("back" if player == "ts28" else "power", ms=600)
    return press("left", ms=1200)


def record(player: str, package: str, gain: float, out: Path, *options: str,
           program: str = "shamrock", env: dict[str, str] | None = None) -> tuple[Path, list[str]]:
    """What the recording screen makes of it, and when the player listened"""
    image = out.with_suffix(".img")
    lines = ["run 11000", *WELCOME.get(player, []), "run 2500", "mic", *start(player),
             f"run {SECONDS * 1000 - 700}", *back(player), "run 1000", *back(player),
             "run 1500", "mic", f"fb {out.with_suffix('.ppm')}", f"card {image}"]
    r = subprocess.run([ROOT / "build" / program, player, f"package={package}", *options,
                        "time=1766430000", "set=start in screen: recording", "set=rec source: mic",
                        "set=rec format: wave", f"set=rec mic gain: {gain}",
                        "set=touchscreen mode: grid", "set=backlight timeout: on",
                        "set=backlight timeout plugged: on"], input="\n".join(lines) + "\n",
                       capture_output=True, text=True, check=False, env=env)
    if r.returncode or "error" in r.stdout:
        raise SystemExit(f"{player}: {r.stdout[-300:]}{r.stderr[-300:]}")
    names = subprocess.run(["mdir", "-b", "-i", image, "::/Recordings"], capture_output=True,
                           text=True, check=False).stdout.split()
    if len(names) != 1:
        raise SystemExit(f"{player}: {len(names)} recordings: {names}")
    subprocess.run(["mcopy", "-n", "-i", image, names[0], out], check=True)
    image.unlink()
    said = [x[3:] for x in r.stdout.splitlines() if x in ("ok on", "ok off")]
    return out, said + [x for x in r.stderr.splitlines() if "microphone" in x]


def window(player: str, package: str, gain: float, out: Path) -> tuple[Path, list[str]]:
    """In the window's program, without a screen or a sound card: window_events.c"""
    preload = out / "window_events.so"
    flags = subprocess.run(["pkg-config", "--cflags", "sdl2"], capture_output=True, text=True,
                           check=True).stdout.split()
    subprocess.run(["cc", "-shared", "-fPIC", "-O2", "-o", preload, ROOT / "test/window_events.c",
                    *flags, "-lm"], check=True)
    (out / "events").write_text("")
    return record(player, package, gain, out / "window.wav", "window=1", "step=1",
                  program="shamrock-window", env=os.environ | {
                      "WINDOW_EVENTS": str(out / "events"), "LD_PRELOAD": str(preload),
                      "WINDOW_SOUND": str(out / "window.raw"), "SDL_VIDEODRIVER": "dummy",
                      "SDL_AUDIODRIVER": "dummy"})


def db(ratio: float) -> float:
    return 20 * float(np.log10(max(ratio, 1e-9)))


def tone(x: np.ndarray, hz: int) -> tuple[float, float, float]:
    """The loudest tone's frequency, its level in dBFS (a full sine: 0), and how far below
    it all the rest is"""
    n = np.arange(len(x)) / hz
    spectrum = np.abs(np.fft.rfft(x * np.hanning(len(x))))
    f = spectrum.argmax() * hz / len(x)
    # its phase in the first and the last second says the rest of the frequency
    def phase(part: slice) -> float:
        return float(np.angle((x[part] * np.exp(-2j * np.pi * f * n[part])).sum()))
    turn = phase(slice(-hz, None)) - phase(slice(0, hz))
    f += ((turn + np.pi) % (2 * np.pi) - np.pi) / (2 * np.pi) / (len(x) / hz - 1)
    waves = np.stack([np.sin(2 * np.pi * f * n), np.cos(2 * np.pi * f * n)], axis=1)
    fit = np.linalg.lstsq(waves, x, rcond=None)[0]
    left = x - waves @ fit
    return f, db(float(np.hypot(*fit))), db(float(left.std() / (waves @ fit).std()))


def main() -> int:
    player, package, *keep = sys.argv[1:]
    default, lower, less = GAINS[player]
    bad = 0

    def say(ok: bool, what: str) -> None:
        nonlocal bad
        bad += not ok
        print(f"{'ok  ' if ok else 'FAIL'} {player}: {what}")

    with tempfile.TemporaryDirectory(dir=ROOT / "build") as tmp, ThreadPoolExecutor(3) as pool:
        out = Path(keep[0]) if keep else Path(tmp)
        out.mkdir(parents=True, exist_ok=True)
        # noise that is never the same twice in the recording: each sample has its place
        said = np.random.default_rng(1).normal(0, .1, RATE * 40).clip(-.9, .9)
        write(out / "noise-in.wav", said, RATE)
        t = np.arange(48000) / 48000
        sine = .25 * np.sin(2 * np.pi * 1000 * t)
        write(out / "tone-in.wav", np.stack([sine, sine], axis=1), 48000)
        runs = [pool.submit(record, player, package, gain, out / f"{to}.wav",
                            f"mic={out / name}-in.wav")
                for name, gain, to in (("noise", default, "noise"), ("tone", default, "tone"),
                                       ("tone", lower, "quiet"))]
        with_window = (ROOT / "build/shamrock-window").exists()
        if with_window:
            live = pool.submit(window, player, package, default, out)
        (noise, on), (sound, _), (quiet, _) = (r.result() for r in runs)
        got = read(noise)
        seconds = len(got) / rate(noise)
        say(on == ["on", "off"], f"it listens in the recording screen only: {on}")
        say(rate(noise) == RATE and bool((got[:, 0] == got[:, 1]).all()),
            "44.1 kHz, both sides the same")
        say(abs(seconds - SECONDS - .5) < 1, f"{seconds:.2f} s of about {SECONDS + .5}")
        # where in the file the middle comes from; then all of it from there. The SL6806's
        # driver is silent for the first 150 ms after it opens the input
        said = (said * 32767).round() / 32768
        middle, part = len(got) // 2, got[len(got) // 2:][:8192, 0]
        n = len(said) + len(part)
        match = np.fft.irfft(np.fft.rfft(said, n) * np.conj(np.fft.rfft(part, n)), n)
        begin = int(match.argmax()) - middle
        want = said[(begin + np.arange(len(got))) % len(said)]
        gain = float((got[:, 0] @ want) / (want @ want))
        off = np.abs(got[:, 0] - want * gain)
        wrong = np.flatnonzero(off > 2 / 32768)
        say(len(wrong) == 0, f"{len(got)} samples in a row, none lost, none changed"
            + (f": {len(wrong)} differ, from {wrong[0]} to {wrong[-1]}" if len(wrong) else ""))
        say(abs(db(gain)) < .6, f"as loud as it was: {db(gain):+.2f} dB")
        f, level, rest = tone(read(sound)[:, 0], RATE)
        say(abs(f - 1000) < .01 and abs(level - db(.25)) < .6 and rest < -45,
            f"a tone of 48 kHz: {f:.3f} Hz, {level:.2f} dBFS, the rest {rest:.0f} dB below")
        f, low, _ = tone(read(quiet)[:, 0], RATE)
        say(abs(level - low - less) < .3, f"a gain of {lower} is {level - low:.2f} dB less")
        if with_window:
            path, told = live.result()
            say(told == ["on", "off", "microphone opened", "microphone closed"],
                f"the PC's: {', '.join(told)}")
            x = read(path)[RATE // 2:, 0]
            f = tone(x, RATE)[0]
            parts = x[:len(x) // 441 * 441].reshape(-1, 441).std(axis=1) * 2 ** .5 / .25
            say(abs(f - 1000) < 5 and parts.min() > .9 and parts.max() < 1.1,
                f"{f:.2f} Hz, each 10 ms of it {db(parts.min()):+.2f} to {db(parts.max()):+.2f} dB")
    return bad


if __name__ == "__main__":
    sys.exit(main())
