#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""A player opens the plugin that a link names, for every package given.

    test/open.py PLAYER PACKAGE.tar.xz [PLAYER PACKAGE.tar.xz]...

Needs build/shamrock."""

import subprocess
import sys
import tempfile
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
BOOT_MS = 20000
PLUGINS = "apps/clock", "games/2048", "games/sgt_puzzles/"


def shown(player: str, package: str, folder: str, plugin: str) -> bytes:
    """The screen after the start, "" without a plugin; b"" if it was refused"""
    out = Path(folder) / f"{player}-{plugin.replace('/', '-')}.ppm"
    r = subprocess.run([ROOT / "build/shamrock", player, f"package={package}", "time=1766430000",
                        *([f"open={plugin}"] if plugin else [])],
                       input=f"run {BOOT_MS}\nfb {out}\n", capture_output=True, text=True)
    if "has no plugin" in r.stdout + r.stderr:
        return b""
    if r.returncode or "error" in r.stdout:
        raise SystemExit(f"{player}: {r.stdout}{r.stderr}")
    return out.read_bytes()


def main() -> int:
    pairs = list(zip(sys.argv[1::2], sys.argv[2::2], strict=True))
    bad = 0
    with tempfile.TemporaryDirectory(dir=ROOT / "build") as folder, ThreadPoolExecutor(4) as pool:
        tries = {(player, plugin): pool.submit(shown, player, package, folder, plugin)
                 for player, package in pairs for plugin in ("", *PLUGINS, "apps/nothing")}
        for player, _ in pairs:
            first, *opened, wrong = (tries[player, p].result() for p in ("", *PLUGINS, "apps/nothing"))
            ok = len({first, *opened}) == 1 + len(PLUGINS) and all(opened) and not wrong
            bad += not ok
            print(f"open: {'ok  ' if ok else 'FAIL'} {player}: each plugin's own screen, "
                  "and a plugin that isn't there is refused")
    return bad


if __name__ == "__main__":
    sys.exit(main())
