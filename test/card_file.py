#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""The `card` command writes the same image into a new file, over the player's
own older one and over something else, and into the older one little.

    test/card_file.py PLAYER PACKAGE.tar.xz

Needs build/shamrock."""

import filecmp
import os
import resource
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
LITTLE = 20_000_000     # bytes


def main() -> int:
    player, package = sys.argv[1:]
    with tempfile.TemporaryDirectory(dir=ROOT / "build") as tmp:
        first, new, own, other = (Path(tmp) / n for n in ("first", "new", "own", "other"))

        def run(lines: list[str], *options: str) -> int:
            """Runs the player; the bytes it wrote"""
            before = resource.getrusage(resource.RUSAGE_CHILDREN).ru_oublock
            r = subprocess.run([ROOT / "build/shamrock", player, f"package={package}",
                                "time=1766430000", *options], input="\n".join(lines) + "\n",
                               capture_output=True, text=True, check=True)
            if "error" in r.stdout:
                raise SystemExit(r.stdout)
            return (resource.getrusage(resource.RUSAGE_CHILDREN).ru_oublock - before) * 512

        run([f"card {first}"])
        subprocess.run(["cp", "--reflink=auto", first, own], check=True)
        other.write_bytes(os.urandom(100_000_000))
        little = run(["run 20000", f"card {own}"], f"card={first}")     # the same run three times
        run(["run 20000", f"card {new}"], f"card={first}")
        run(["run 20000", f"card {other}"], f"card={first}")
        checks = {
            "a run changed the card": not filecmp.cmp(first, new, shallow=False),
            "over the older image": filecmp.cmp(new, own, shallow=False),
            "over something else": filecmp.cmp(new, other, shallow=False),
            f"{little / 1e6:.1f} MB written for the changes": little < LITTLE,
        }
    for what, ok in checks.items():
        print(f"card file: {'ok  ' if ok else 'FAIL'} {what}")
    return not all(checks.values())


if __name__ == "__main__":
    sys.exit(main())
