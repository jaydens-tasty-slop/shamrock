#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Opens every plugin of a package and switches to every theme, each in an
emulator of its own, and keeps pictures: for a look at what a package holds
before it goes online.

    test/everything.py PLAYER PACKAGE.tar.xz OUT [--before OUT] [--only TEXT] [--jobs N]
                       [--song MP3]

It drives the package as it is, without a dev shell: Rockbox's shortcuts, put
on the card, are one press away. A player that stops, or a plugin that leaves
the list as it was, fails; a theme fails when it changes nothing or a song
chosen under it can't be heard. OUT gets the
sheets (plugins-N.png, themes-N.png) for all that only an eye can tell, and each
picture by its name in screens/. With --before, the OUT of an earlier package, it
also gets changed-N.png: whatever looks otherwise now, before and after. Viewers
are left out: they want a file. A player with keys also goes through the whole
list of themes in one run. Needs build/shamrock, ffmpeg, numpy and Pillow."""

import argparse
import subprocess
import sys
import tarfile
import tempfile
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw
from sound import ROOT, press, read, tap

BOOT = "run 9000"
HOME = {"yp3": press("up", "left"), "yp4": press("menu"), "m7": press("menu", ms=120),
        "ts17": press("power")}
WIDE = 8                        # pictures in a row of a sheet
PLAIN = ("cabbiev2", "rockbox_default_icons", "rockbox_failsafe")      # what it starts with
SAME = .005                     # the clock and the like may differ
CHANGED = .02                   # of the screen without its top tenth, the status bar
RETURN = "apps/settings_dumper", "apps/playing_time"    # done at once, and back in the list


class Player:
    def __init__(self, name: str, package: Path, out: Path) -> None:
        self.name, self.package, self.out = name, package, out
        self.touch = name not in HOME

    def item(self, n: int) -> list[str]:
        """The shortcut N chosen, from the list with the first one selected"""
        if self.touch:
            return tap(120, 82 + 53 * n)
        ms = 120 if self.name == "m7" else 80
        return press("down", ms=ms) * n + press("select", ms=ms)

    def shortcuts(self) -> list[str]:
        """From switching on to the list of shortcuts"""
        welcome = tap(120, 280) if self.touch else HOME[self.name]
        return [BOOT, *welcome, "run 1000", *self.item(0), "run 500"]

    def run(self, name: str, shortcuts: list[tuple[str, str]], commands: list[str],
            files: dict[str, Path] | None = None) -> tuple[list[Image.Image], str]:
        """The pictures that `fb` in COMMANDS made, and the player's last state"""
        with tempfile.TemporaryDirectory() as tmp:
            card, pictures, lines = Path(tmp), [], []
            for c in [*self.shortcuts(), "fb", *commands]:
                if c == "fb":
                    pictures.append(card / f"{len(pictures)}.ppm")
                    c = f"fb {pictures[-1]}"
                lines.append(c)
            (card / "s").write_text("".join(f"[shortcut]\ntype: {kind}\nname: {i}\ndata: {path}\n"
                                            for i, (kind, path) in enumerate(shortcuts)))
            (card / "c").write_text("root menu order: shortcuts,wps,files\n")
            add = {".rockbox/shortcuts.txt": card / "s", ".rockbox/config.cfg": card / "c",
                   **(files or {})}
            done = subprocess.run([ROOT / "build/shamrock", self.name, f"package={self.package}",
                                   *(f"add=/{to}={f}" for to, f in add.items())],
                                  input="\n".join([*lines, "run 1", "quit"]) + "\n",
                                  capture_output=True, text=True, check=False)
            states = [a.split()[-1] for a in done.stdout.splitlines() if a.count(" ") == 2
                      and a.split()[-1].isalpha()]
            if not all(p.exists() for p in pictures):
                raise SystemExit(f"{name}: {done.stdout[-300:]}{done.stderr[-300:]}")
            return [Image.open(p).convert("RGB") for p in pictures], states[-1]


def differ(a: Image.Image, b: Image.Image) -> float:
    return float((np.asarray(a) != np.asarray(b)).any(axis=2).mean())


def sheets(out: Path, what: str, named: list[tuple[str, list[Image.Image]]]) -> None:
    cells = [(f"{name} {i + 1}" if len(ims) > 1 else name, im)
             for name, ims in named for i, im in enumerate(ims)]
    if not cells:
        return
    w, h = cells[0][1].size
    for start in range(0, len(cells), WIDE * 5):
        part = cells[start:start + WIDE * 5]
        sheet = Image.new("RGB", (WIDE * (w + 6), (len(part) + WIDE - 1) // WIDE * (h + 16)), "#444")
        for i, (name, im) in enumerate(part):
            x, y = i % WIDE * (w + 6), i // WIDE * (h + 16)
            sheet.paste(im, (x, y + 13))
            ImageDraw.Draw(sheet).text((x + 1, y), name, fill="white")
        sheet.save(out / f"{what}-{start // (WIDE * 5) + 1}.png")


def keep(folder: Path, named: list[tuple[str, list[Image.Image]]]) -> None:
    for name, ims in named:
        for i, im in enumerate(ims):
            to = folder / f"{name}-{i + 1}.png"
            to.parent.mkdir(parents=True, exist_ok=True)
            im.save(to)


def changed(before: Path, out: Path, named: list[tuple[str, list[Image.Image]]]) -> None:
    """Sheets of what the package BEFORE had otherwise or not at all, two on a row"""
    if not (before / "screens").is_dir():
        raise SystemExit(f"{before}: no screens/ of an earlier run")
    pairs = list[tuple[str, list[Image.Image]]]()
    for name, now in named:
        files = [before / "screens" / f"{name}-{i + 1}.png" for i in range(len(now))]
        new = not all(f.exists() for f in files)
        was = [Image.new("RGB", im.size) if new else Image.open(f).convert("RGB")
               for f, im in zip(files, now, strict=True)]
        top = now[0].height // 10
        if new or any(a.size != b.size or differ(*(im.crop((0, top, *im.size)) for im in (a, b))) > CHANGED
                      for a, b in zip(was, now, strict=True)):
            pairs += [(f"{name}, " + ("not there" if new else "before"), was), (name, now)]
    print(f"{len(pairs) // 2} look otherwise than before")
    sheets(out, "changed", pairs)


def main() -> None:
    p = argparse.ArgumentParser(description=__doc__,
                                formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("player")
    p.add_argument("package", type=Path)
    p.add_argument("out", type=Path)
    p.add_argument("--before", type=Path, help="the OUT of an earlier package's run")
    p.add_argument("--only", default="", help="plugins and themes with this in their path")
    p.add_argument("--song", type=Path, help="for Now Playing; a tone if not given")
    p.add_argument("--jobs", type=int, default=4)
    a = p.parse_args()
    a.out.mkdir(parents=True, exist_ok=True)
    plain = a.out / "package.tar"               # unpacked once, not at every start
    with plain.open("wb") as f:
        subprocess.run(["xz", "-dc", a.package], stdout=f, check=True)
    with tarfile.open(plain) as t:
        names = sorted(m.name.removeprefix("card/") for m in t if m.isfile() and a.only in m.name)
    rocks = [n for n in names if n.startswith(".rockbox/rocks/") and n.endswith(".rock")
             and "/viewers/" not in n]
    themes = sorted((n for n in names if n.startswith(".rockbox/themes/") and n.endswith(".cfg")),
                    key=str.lower)      # as Rockbox lists them
    song = a.song or a.out / "song.mp3"
    if not a.song:
        subprocess.run(["ffmpeg", "-v", "error", "-y", "-f", "lavfi", "-i", "sine=440:duration=120",
                        "-metadata", "title=A song", "-metadata", "artist=Somebody", song],
                       check=True)
    player = Player(a.player, plain, a.out)
    failed = []

    def plugin(rock: str) -> tuple[str, list[Image.Image]]:
        name = rock.split("/", 2)[2].removesuffix(".rock")
        go = tap(120, 160) if player.touch else player.item(0)
        (before, *after), state = player.run(name, [("file", "/" + rock)], [
            *player.item(0), "run 4000", "fb", *go, "run 3000", "fb"])
        if state != "running":
            failed.append(f"{name}: the player is {state}")
        elif name not in RETURN and differ(before, after[0]) < SAME:
            failed.append(f"{name}: the list as before")
        return name, after

    def theme(cfg: str) -> tuple[str, list[Image.Image]]:
        """Chosen from the list, then a song from that list: its Now Playing"""
        name = Path(cfg).stem
        sound = a.out / f"{name}.wav"
        song_too = player.item(0) if player.touch else [*press("up", ms=120), *player.item(0)]
        (before, *after), state = player.run(
            name, [("file", "/song.mp3"), ("file", "/" + cfg)],
            [*player.item(1), "run 12000", "fb", *song_too, "run 6000", f"wav {sound}", "run 2000",
             "wav -", "fb"], {"song.mp3": song})
        heard = read(sound)
        sound.unlink()
        if state != "running":
            failed.append(f"{name}: the player is {state}")
        elif name not in PLAIN and differ(before, after[0]) < SAME:
            failed.append(f"{name}: nothing changed")
        elif len(heard) < 1.5 * 44100 or abs(heard).max() < .005:
            failed.append(f"{name}: no song")
        return name, after

    with ThreadPoolExecutor(a.jobs) as pool:
        plugins, themed = list(pool.map(plugin, rocks)), list(pool.map(theme, themes))
    sheets(a.out, "plugins", plugins)
    sheets(a.out, "themes", themed)
    seen = [*plugins, *((f"themes/{name}", ims) for name, ims in themed)]
    keep(a.out / "screens", seen)
    if a.before:
        changed(a.before, a.out, seen)
    if themes and not player.touch:             # one after the other, from Rockbox's own list
        step = [*player.item(0), "run 12000", "fb", *press("down", ms=120)]
        (_, *after), state = player.run("list", [("browse", "/.rockbox/themes/")],
                                        [*player.item(0), "run 1000", *step * len(themes)])
        sheets(a.out, "list", [(Path(t).stem, [im]) for t, im in zip(themes, after, strict=True)])
        if state != "running":
            failed.append(f"the list of themes: the player is {state}")
    plain.unlink()
    print(f"{a.player}: {len(rocks)} plugins, {len(themes)} themes, {len(failed)} failed")
    print("\n".join(f"FAIL {f}" for f in sorted(failed)))
    sys.exit(bool(failed))


if __name__ == "__main__":
    main()
