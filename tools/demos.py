#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""The demos: /demo/NAME opens one plugin on a public release, for links and
frames in other sites (docs/interface.md, Demos). Run it after tools/builds.py.

    tools/demos.py [--dev]          writes web/demo/; --dev: dev builds count, too

A name stays once it is published; what is behind it may change. Each demo runs
on the first of its players whose newest release has the plugin; without one
its page says so. test/demos.mjs opens them all."""

import argparse
import html
import json
import shutil
import tarfile
from pathlib import Path

from builds import WEB, entry, read

OUT = WEB / "demo"
THE_PAGE = ("app.js audio-worklet.js card.js drawing.js icon.svg keep.js microphone.js offline.js "
            "picker.js players.js real-size.js shelf.js speed-test.js style.css emu").split()
TOUCH = {"ts28", "yp3-t28m"}
PAD = "The pad is on the screen."
RING = "The ring is up, down, left and right, its middle OK."
# How to get out on the YP3, where most plugins listen to a long press of the middle
LEAVE = "To leave, hold the middle."
UP = {"out": "To leave, hold Up and the middle together."}
DOWN = {"out": "To leave a puzzle, hold Down and the middle together."}
HOME = {"out": "To leave, press Up and Left together."}

# name: title, plugin (or a folder of them, with a / at its end), players in order, and where it says more than "tap" and
# RING: touch and keys. file: what it opens, the first of the test music and books
# whose path starts so. since: older builds have another plugin of that name.
# out: how to leave it by keys, if not LEAVE
TS28, YP3 = ["ts28", "yp3"], ["yp3", "ts28"]
NEW = {"since": "2026-12-23"}
DEMOS = {
    "clock": ("Clock", "apps/clock", TS28, {
        "touch": "Swipe across the clock for the next look.", "keys": "Up and Down change the look."}
        | NEW),
    "reader": ("Reader", "apps/reader", TS28, {
        "touch": "Tap a side to turn the page.", "keys": "Left and Right turn the page.",
        "file": "Books/"}),
    "solitaire": ("Solitaire", "games/solitaire", TS28, NEW),
    "rockgpt": ("RockGPT", "apps/rockgpt", YP3, {}),
    "rockcraft": ("Rockcraft", "games/rockcraft", YP3, UP),
    "rocktrack": ("RockTrack", "apps/rocktrack", TS28, HOME),
    "anarch": ("Anarch", "games/anarch", YP3, {"touch": PAD} | UP),
    "celeste": ("Celeste Classic", "games/celeste", YP3, {"touch": PAD}),
    "microcity": ("MicroCity", "games/microcity", TS28, UP),
    "prizmracing": ("Prizm Racing", "games/prizmracing", YP3, {"touch": PAD} | UP),
    "rumblo": ("Rumblo", "games/rumblo", YP3, {"touch": PAD} | UP),
    "spout": ("Spout", "games/spout", TS28, {"touch": "Hold a finger where to fly."} | UP),
    "tanks": ("Tanks", "games/tanks", YP3, {"touch": PAD} | UP),
    "terrario": ("Terrario", "games/terrario", YP3, {"touch": PAD} | UP),
    "raytrace": ("Raytracer", "demos/raytrace", TS28, UP),
    "jetisland": ("Jet Island", "demos/jetisland", TS28, UP),
    "rock88": ("Rock88", "demos/rock88", TS28, UP),
    "calculator": ("Calculator", "apps/calculator", TS28, {
        "touch": "Swipe across for the next tab."} | NEW),
    "calendar": ("Calendar", "apps/calendar", TS28, {
        "touch": "Tap a day, and again to open it; swipe for the next month."} | NEW),
    "notes": ("Notes", "apps/notes", TS28, {}),
    "metronome": ("Metronome", "apps/metronome", TS28, NEW),
    "tuner": ("Tuner", "apps/tuner", TS28, {}),
    "dice": ("Dice", "games/dice", TS28, NEW),
    "dart_scorer": ("Scoreboard", "apps/dart_scorer", TS28, NEW),
    "search": ("Find Files", "apps/search", TS28, {}),
    "sudoku": ("Sudoku", "games/sudoku", TS28, NEW),
    "blackjack": ("Blackjack", "games/blackjack", TS28, NEW),
    "say_again": ("Say Again", "games/say_again", TS28, {}),
    "checkers": ("Checkers", "bluetooth/btcheckers", TS28, {}),
    "go": ("Go", "bluetooth/btgo", TS28, {}),
    "broadside": ("Broadside", "bluetooth/broadside", TS28, {}),
    "blockduel": ("Rockblox duel", "bluetooth/blockduel", TS28, {
        "touch": "Slide to move, tap to turn, flick down to drop.",
        "keys": "Left and Right move, Up turns, Down hurries, the middle drops."}),
    "ribbons": ("Ribbons", "bluetooth/ribbons", TS28, {
        "touch": "Swipe to turn.", "keys": "The ring turns."}),
    "periodic_table": ("Periodic Table", "apps/periodic_table", TS28, NEW),
    "rockpaint": ("Rockpaint", "apps/rockpaint", ["ts28"], {}),     # the page shows it by touch
    "puzzles": ("Puzzles", "games/sgt_puzzles/", TS28, DOWN),
}


def rocks(package: Path) -> set[str]:
    """Its plugins, and their folders with a / at the end"""
    with tarfile.open(package) as t:
        plugins = {n.split(".rockbox/rocks/", 1)[1].removesuffix(".rock") for n in t.getnames()
                   if ".rockbox/rocks/" in n and n.endswith(".rock")}
    return plugins | {p[:p.rindex("/") + 1] for p in plugins if "/" in p}


def card_file(name: str, start: str, extras: dict) -> dict:
    """The first of the test music and books whose path begins with START, as a
    smaller download of the same kind"""
    out, at = OUT / f"{name}.bin", 0
    for item in extras["files"]:
        if item["path"].startswith(start):
            out.write_bytes((WEB / extras["url"]).read_bytes()[at:at + item["size"]])
            return entry(out) | {"files": [item]}
        at += item["size"]
    raise SystemExit(f"{name}: nothing in the test music and books begins with {start}")


def main() -> None:
    p = argparse.ArgumentParser(description=__doc__,
                                formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--dev", action="store_true")
    kinds = {"release", "dev"} if p.parse_args().dev else {"release"}
    listed = read()
    shutil.rmtree(OUT, ignore_errors=True)
    (OUT / "page").mkdir(parents=True)
    for name in THE_PAGE:
        copy = shutil.copytree if (WEB / name).is_dir() else shutil.copyfile
        copy(WEB / name, OUT / "page" / name)
    newest = {}
    for b in listed["builds"]:                          # the newest first
        for player, file in b["files"].items():
            if b["kind"] in kinds and player not in newest:
                newest[player] = b, rocks(WEB / file["url"])
    index = (WEB / "index.html").read_text()
    demos = {}
    for name, (title, plugin, players, more) in DEMOS.items():
        demo = {"title": title, "open": {"plugin": plugin}}
        player = next((p for p in players if p in newest and plugin in newest[p][1]
                       and newest[p][0]["date"] >= more.get("since", "")), None)
        if player:
            touch = player in TOUCH
            demo |= {"player": player, "build": newest[player][0]["id"],
                     "keys": more.get("touch", "") if touch else
                     f"{more.get('keys', RING)} {more.get('out', LEAVE)}"}
            if "file" in more:
                demo["extras"] = card_file(name, more["file"], listed["extras"])
                demo["open"]["file"] = "/" + demo["extras"]["files"][0]["path"]
        demos[name] = demo
        page = index.replace('<html lang="en">', f'<html lang="en" data-root="../" data-demo="{html.escape(json.dumps(demo))}">\n', 1)
        page = page.replace("<head>\n", '<head>\n<base href="page/">\n', 1)
        page = page.replace("<title>Shamrock: Rockbox in your browser</title>",
                            f"<title>{html.escape(title)}: Shamrock</title>", 1)
        page = "".join(line + "\n" for line in page.splitlines()
                       if 'rel="manifest"' not in line and "apple-" not in line)
        (OUT / f"{name}.html").write_text(page)
        print(f"{name}: " + (f"{player} {demo['build']}" if player else f"no {'build' if len(kinds) > 1 else 'release'} has it"))
    (OUT / "demos.json").write_text(json.dumps(demos, indent=1) + "\n")


if __name__ == "__main__":
    main()
