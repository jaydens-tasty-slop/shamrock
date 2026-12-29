#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Two emulated players find each other by Bluetooth and talk.

    test/bluetooth.py CALLER ANSWERER [--air "loss 30"]... [--out DIR]
                      [--rockbox SOURCE --games pong chat...]

Each is a build folder (rockbox.elf, rockbox-full.tar) of a TS28 or a TS17: a dev
build with HAVE_BT_LINK. The firmware's own test first, `bt stack link`: found by
name, a call to nobody, one given up, pairing, 500 messages each way, 100 round
trips, hung up, called again. Twice, and both runs must be the same to the last
line. Then the link is lost by distance.
--games: Rockbox's own test plays them (apps/plugins/bluetooth/tests/two_players.py
in SOURCE), by the players' keys and touch panels; pictures of both in --out.
Needs build/shamrock, arm-none-eabi-nm and objcopy (PREFIX: others), Pillow."""

import argparse
import importlib.util
import sys
import tempfile
import time as this_pc
import types
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from players import Players  # noqa: E402

BOOT_MS = 7000


def start(args: argparse.Namespace, folder: Path) -> Players:
    config = folder / "config.cfg"
    config.write_text("bluetooth: on\n")
    who = []
    for build in (args.caller, args.answerer):
        info = (build / "rockbox-info.txt").read_text()
        who.append((next(n for n in ("ts28", "ts17") if f"Target: {n}" in info), build,
                    [f"add=/.rockbox/config.cfg={config}"]))
    players = Players(*who)
    for line in args.air:
        players.command(f"air {line}")
    for p in players.player:
        p.boot(usb="1", **{"return": "100000"})
    players.run(BOOT_MS)
    return players


def link_test(args: argparse.Namespace, folder: Path) -> tuple[bool, list[str]]:
    players = start(args, folder)
    lines, passed = [], 0
    caller, answerer = players.player
    for p in players.player:
        if "bt: controller up" not in "\n".join(p.log()):
            return False, [f"player {p.number}: Bluetooth is not on"]
    answerer.shell("bt stack link wait")
    caller.shell("bt stack link call")
    while players.passed < 200 and passed < 2:
        players.run(100)
        for p in players.player:
            for line in p.log():
                if "bt: " in line or "link-test: " in line:
                    lines.append(f"{players.passed:6.2f} {p.number}: {line}")
                passed += "link-test: PASS" in line
                if "link-test: FAIL" in line:
                    players.close()
                    return False, lines
    lines += [p("bluetooth") for p in players.player]
    players.close()
    return passed == 2, lines


def lost_test(args: argparse.Namespace, folder: Path) -> tuple[bool, list[str]]:
    """Out of range in the middle of a link: both sides notice, after the 5 s
    that the caller has set"""
    players = start(args, folder)
    for p, how in zip(reversed(players.player), ("wait", "call"), strict=True):
        p.shell(f"bt stack link {how}")
    ended: dict[int, float] = {}
    gone = 0.0
    while players.passed < 60 and len(ended) < 2:
        players.run(50)
        for p in players.player:
            for line in p.log():
                if "link-test: linked" in line and not gone:
                    players.command("air distance 100")
                    gone = players.passed
                if gone and "bt: disconnected: 08" in line:
                    ended[p.number] = players.passed - gone
    players.close()
    good = len(ended) == 2 and all(4 < t < 6.5 for t in ended.values())
    return good, [f"the link ended after {ended} s"]


def games(args: argparse.Namespace, folder: Path) -> bool:
    path = args.rockbox / "apps/plugins/bluetooth/tests/two_players.py"
    spec = importlib.util.spec_from_file_location("two_players", path)
    assert spec and spec.loader
    two = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(two)
    good = True
    for game in args.games:
        players = start(args, folder)
        # its clock is the players'
        two.time = types.SimpleNamespace(time=lambda p=players: p.passed,
                                         sleep=lambda s, p=players: p.run(s * 1000))

        class Emulated(two.RealPlayer):
            def __init__(self, player) -> None:  # noqa: ANN001
                two.Player.__init__(self, str(player.number), player.name == "ts28", args.out)
                self.player, self.next, self.shots = player, 1, 0

            def keys(self, script: str) -> None:
                """Its caller has keys. On a touch panel: the name that was found,
                Start in the room, and in Pong the bat"""
                if self.touch and script == "S":
                    script = "@120:78" if not self.has("mp: state 3") else "@120:297"
                elif self.touch and script[:2] in ("L ", "R "):
                    script = "@60:290>200:290"
                super().keys(script)

            def shell(self, line: str, timeout: float = 30) -> str:
                reply = self.player.shell(line, timeout)
                if line.startswith("keys"):
                    self.shots += 1
                    players.pictures(args.out / f"{game}-{self.label}-{self.shots:02}.png")
                return reply

        two_ = [Emulated(p) for p in players.player]
        problem = told = None
        began = this_pc.time()
        try:
            for p in two_:
                p.begin(game)
            told = two.GAMES[game](*two_)
            players.pictures(args.out / f"{game}-end.png")
            for p in two_:
                p.end()
        except (two.Failed, RuntimeError) as e:
            problem = str(e)
            players.pictures(args.out / f"{game}-failed.png")
        print(f"{game}: {'FAIL' if problem else 'ok'}, {players.passed:.0f} s of the players' time in "
              f"{this_pc.time() - began:.0f} s: {problem or told}", flush=True)
        good &= not problem
        players.close()
    return good


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("caller", type=Path)
    parser.add_argument("answerer", type=Path)
    parser.add_argument("--air", action="append", default=[])
    parser.add_argument("--rockbox", type=Path)
    parser.add_argument("--games", nargs="+", default=[])
    parser.add_argument("--out", type=Path)
    args = parser.parse_args()
    good = True
    with tempfile.TemporaryDirectory() as d:
        folder = Path(d)
        args.out = args.out or folder
        args.out.mkdir(parents=True, exist_ok=True)
        if not args.games:
            passed, lines = link_test(args, folder)
            print("\n".join(lines))
            print("ok" if passed else "FAIL: the link's test")
            same = link_test(args, folder) == (passed, lines)
            print("ok, the same again" if same else "FAIL: a second run differs")
            lost, told = lost_test(args, folder)
            print("ok," if lost else "FAIL:", *told)
            good = passed and same and lost
        if args.games:
            good &= games(args, folder)
    return 0 if good else 1


sys.exit(main())
