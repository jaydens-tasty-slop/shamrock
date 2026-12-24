#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""The FM radio: Rockbox's scan finds the stations of emu/rda5807.c and no
others, and shows each with its strength, stereo and RDS; its seek stops at
stations only, both ways and round the band's ends; an empty frequency is
empty; each station plays its own notes, in stereo where it should; the radio
is silent when paused, muted or stopped; and a song plays after it, alone.

    test/radio.py PLAYER PACKAGE.tar.xz [OUT]

A radio skin of its own writes what the tuner says. Each picture is compared
with one of the same skin with the text expected typed in, so no letters have
to be read. OUT keeps the pictures. Needs build/shamrock, ffmpeg and numpy."""

import re
import subprocess
import sys
import tempfile
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

import numpy as np
from sound import ROOT, press, rate, read, tap

TOUCH = "yp3-t28m", "ts28"
HOME = {"yp3": press("up", "left"), "ts17": press("power")}     # a new card's welcome screen
CONFIG = ("root menu order: radio,shortcuts,files\nfms: /.rockbox/wps/test.fms\n"
          "backlight timeout: on\nbacklight timeout plugged: on\nvolume: 0\n")
WHOLE = "%wd\n%V(0,0,-,-,-)\n"
SHOWN = "%tf %?tm<scan|preset>\n%Ti of %Tc\n%tr %?ts<stereo|mono> %?tt<tuned|empty>\n%ty\n%tz\n"
REGIONS = "%T(0,240,80,80,prev)\n%T(160,240,80,80,next)\n%T(80,160,80,80,mute)\n"
FIRST, LAST, STEP = 87500, 108000, 100      # the band, in Rockbox's default region
NOISE = 6
SONG = ["-f", "lavfi", "-i", "sine=440:duration=20"]


class Radio:
    def __init__(self, player: str, package: str, folder: Path, song: Path) -> None:
        self.player, self.package, self.folder, self.song = player, package, folder, song
        self.touch = player in TOUCH

    def answer(self, yes: bool) -> list[str]:
        """To "No settings found. Autoscan?" """
        if self.touch:
            return tap(163 if yes else 70, 190)
        return press("select" if yes else "down")

    def step(self, forward: bool) -> list[str]:
        """The next or last preset, or frequency"""
        if self.touch:
            return tap(200 if forward else 40, 280)
        return press("right" if forward else "left")

    def pause(self) -> list[str]:
        """Or muted: a skin's area can't pause the radio"""
        return tap(120, 200) if self.touch else press("select")

    def run(self, name: str, skin: str, scan: bool, commands: list[str]) -> tuple[list[bytes], str]:
        """The pictures `fb` made, from the radio on, and what the player said"""
        folder = self.folder / name
        folder.mkdir()
        (folder / "test.fms").write_text(WHOLE + (REGIONS if self.touch else "") + skin)
        (folder / "config.cfg").write_text(CONFIG)
        (folder / "shortcuts.txt").write_text("[shortcut]\ntype: file\ndata: /song.mp3\n")
        pictures, lines = [], []
        for c in ["run 9000", *(tap(120, 280) if self.touch else HOME[self.player]), "run 1000",
                  *(tap(120, 82) if self.touch else press("select")), "run 2000",
                  *self.answer(scan), *commands]:
            if c == "fb":
                pictures.append(folder / f"{len(pictures)}.ppm")
                c = f"fb {pictures[-1]}"
            lines.append(c)
        add = {"/.rockbox/wps/test.fms": "test.fms", "/.rockbox/config.cfg": "config.cfg",
               "/.rockbox/shortcuts.txt": "shortcuts.txt"}
        r = subprocess.run([ROOT / "build/shamrock", self.player, f"package={self.package}",
                            "time=1766430000", f"add=/song.mp3={self.song}",
                            *(f"add={to}={folder / f}" for to, f in add.items())],
                           input="\n".join([*lines, "quit"]) + "\n",
                           capture_output=True, text=True, check=False)
        if r.returncode or "error" in r.stdout or not all(p.exists() for p in pictures):
            raise SystemExit(f"{self.player}: {r.stdout[-300:]}{r.stderr[-300:]}")
        return [p.read_bytes() for p in pictures], r.stdout

    def typed(self, name: str, text: str) -> bytes:
        """The skin with TEXT in it"""
        return self.run(name, text, False, ["run 3000", "fb"])[0][0]


def stations() -> list[dict]:
    """The table in the emulator's source"""
    rows = re.findall(r'\{ *(\d+), (\d+), (true|false), *\d+, \w+, "(.*?)", "(.*?)",'
                      r"[^{]*\{ (.*?) \} \}", (ROOT / "emu/rda5807.c").read_text(), re.DOTALL)
    return [{"khz": int(k), "strength": int(s), "stereo": st == "true", "name": n, "text": t,
             "notes": {int(hz) for hz in re.findall(r"\{ (\d+),", tune)} - {0}}
            for k, s, st, n, t, tune in rows]


def tones(sound: np.ndarray, hz: int) -> list[float]:
    """The loudest frequency of every tenth of a second that isn't quiet"""
    n, found = hz // 10, []
    for at in range(0, len(sound) - n, n // 2):
        part = sound[at:at + n]
        if np.sqrt((part ** 2).mean()) > .015:
            found.append(int(np.abs(np.fft.rfft(part * np.hanning(n), hz)).argmax()))
    return found


def share(found: list[float], notes: set[int]) -> float:
    """How many of them are one of these notes"""
    return sum(any(abs(f / n - 1) < .025 for n in notes) for f in found) / max(len(found), 1)


def expected(khz: int, preset: int | None, count: int) -> str:
    """What the skin says there"""
    at = {s["khz"]: s for s in stations()}.get(khz)
    s = at or {"strength": NOISE, "stereo": False, "name": "", "text": ""}
    return "\n".join([f"{khz / 1000:.1f} {'preset' if count else 'scan'}",
                      f"{'' if preset is None else preset + 1} of {count}",
                      (f"{s['strength']} {'stereo' if s['stereo'] else 'mono'} "
                       f"{'tuned' if at else 'empty'}"), s["name"], s["text"], ""])


def main() -> int:
    player, package, *out = sys.argv[1:]
    keep = Path(out[0]) if out else None
    band = [s["khz"] for s in stations()]
    n = len(band)
    look = ["run 5000", "fb"]           # the name and the whole text have come by
    with tempfile.TemporaryDirectory(dir=ROOT / "build") as d, ThreadPoolExecutor(4) as pool:
        folder = keep or Path(d)
        folder.mkdir(parents=True, exist_ok=True)
        song = Path(d) / "song.mp3"
        subprocess.run(["ffmpeg", "-v", "error", *SONG, song], check=True)
        radio = Radio(player, package, folder, song)

        # the scan's presets: each, round to the first, and back to the last
        presets = [*range(n), 0, n - 1]
        walk = ["run 40000", *look]
        for _ in range(n):
            walk += [*radio.step(True), *look]
        walk += [*radio.step(False), *look]
        want = [expected(band[i], i, n) for i in presets]

        # what each of them plays; then paused, on again, and stopped (by a key)
        listen, recorded = ["run 40000"], []

        def record(what: str, ms: int) -> None:
            recorded.append(what)
            listen.extend(["run 1000", f"wav {folder / what}.wav", f"run {ms}", "wav -"])
        for i in range(n):
            record(f"station-{i}", 9000)
            listen += radio.step(True)
        listen += radio.pause()
        record("muted" if radio.touch else "paused", 2000)
        listen += radio.pause()
        record("on", 6000)
        if not radio.touch:
            listen += ["key up down", "run 1500", "key up up", "run 1000",
                       *radio.answer(False)]     # "Save changes?"
            record("stopped", 2000)

        # no scan: single steps, round the band's lower end too
        steps, khz = [*look, f"wav {folder / 'empty.wav'}", "run 2000", "wav -"], [FIRST]
        for forward in (True, False, False, True):
            steps += [*radio.step(forward), *look]
            at = khz[-1] + (STEP if forward else -STEP)
            khz.append(LAST if at < FIRST else FIRST if at > LAST else at)
        if not radio.touch:             # which have nothing that seeks
            order = [(True, b) for b in [*band, band[0]]] + [(False, b) for b in band[:0:-1]]
            for forward, b in order:
                key = "right" if forward else "left"
                steps += [f"key {key} down", "run 600", f"key {key} up", "run 25000", "fb"]
                khz.append(b)
        want += [expected(k, None, 0) for k in khz]
        wav = folder / "song.wav"
        home = (["touch 0 120 317 down", "run 40",
                 *(c for y in range(300, 100, -20) for c in ("run 10", f"touch 0 120 {y} down")),
                 "touch 0 120 100 up", "run 2000"] if radio.touch else HOME[player])
        rows = ([*tap(120, 135), "run 500", *tap(120, 82)] if radio.touch else
                [*press("down"), *press("select"), "run 500", *press("select")])
        steps += [*home, "run 1000", "fb", *rows, "run 3000", f"wav {wav}", "run 3000", "wav -",
                  "fb"]

        runs = [pool.submit(radio.run, name, SHOWN, scan, commands) for name, scan, commands in
                (("presets", True, walk), ("again", True, walk), ("band", False, steps),
                 ("listen", True, listen))]
        texts = {t: pool.submit(radio.typed, f"typed-{i}", t)
                 for i, t in enumerate(dict.fromkeys(want))}
        first, again, by_hand, _ = (r.result()[0] for r in runs)
        bad = 0

        def say(ok: bool, what: str) -> None:
            nonlocal bad
            bad += not ok
            print(f"{'ok  ' if ok else 'FAIL'} {player}: {what}")

        shown = [*first, *by_hand[:-2]]
        wrong = [t.split("\n")[:3] for t, picture in zip(want, shown, strict=True)
                 if texts[t].result() != picture]
        say(len({f.result() for f in texts.values()}) == len(texts),
            "each text has its own picture")
        say(not wrong, f"{len(want)} looks at the radio say what they should {wrong or ''}")
        say(first == again, "a second run gives the same pictures")
        for i, s in enumerate(stations()):
            file = folder / f"station-{i}.wav"
            both = read(file)
            found = tones(both.mean(axis=1), rate(file))
            shares = [share(found, other["notes"]) for other in stations()]
            played = [m for m in s["notes"] if share(found, {m}) > .03]
            apart = bool((both[:, 0] != both[:, 1]).any())
            say(shares[i] > .85 and max(shares) == shares[i] and shares.count(shares[i]) == 1
                and len(played) > 1 and .05 < np.abs(both).max() < .5 and apart == s["stereo"],
                f"{s['khz'] / 1000} plays its notes: {sorted(played)} Hz, {shares[i]:.0%} of "
                f"them, peak {np.abs(both).max():.2f}")
        quiet = {what: read(folder / f"{what}.wav") for what in recorded
                 if what in ("paused", "muted", "stopped")}
        say(all(np.abs(x).max(initial=0) < 1e-3 for x in quiet.values()), f"silent when {' and '.join(quiet)}")
        say(bool(tones(read(folder / "on.wav").mean(axis=1), rate(folder / "on.wav"))),
            "plays again after a pause")
        hiss = float(np.sqrt((read(folder / "empty.wav") ** 2).mean()))
        say(.0005 < hiss < .02, f"a soft noise where no station is: {hiss:.4f}")
        heard = read(wav)[:, 0]
        spectrum = np.abs(np.fft.rfft(heard * np.hanning(len(heard)))) ** 2
        tone = int(spectrum.argmax())
        say(abs(tone * rate(wav) / len(heard) - 440) < 1 and
            spectrum[tone - 5:tone + 6].sum() > .999 * spectrum.sum() > 0,
            "a song plays after the radio")
    return bad


if __name__ == "__main__":
    sys.exit(main())
