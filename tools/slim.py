#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Repacks a release package for a quick start in the browser: the same
firmware and card without the largest extras.

    tools/slim.py [--fonts] PACKAGE.tar.xz OUT.tar.xz

Left out: debug files, recorded game music and long sound effects (the games
stay), and large fonts that no theme uses, but not the font Rockbox itself falls
back on. With --fonts every font stays, for who tries a dev build. The result is for Shamrock only:
don't flash a player with it."""

import io
import lzma
import re
import sys
import tarfile
from pathlib import Path

FONT_LIMIT = 150_000
SOUND_LIMIT = 60_000
THEME_FILES = re.compile(r"card/\.rockbox/(themes/|wps/.*\.(\w?wps|\w?sbs|\w?fms)$)")
FALLBACK = "fallback.fnt"
FONT_NAME = re.compile(rb"([^/ ,(\r\n]+\.fnt)")


def is_extra(member: tarfile.TarInfo, theme_fonts: set[str], all_fonts: bool) -> bool:
    path = Path(member.name)
    if "/.rockbox/debug/" in f"/{member.name}/" or path.name == "SHA256SUMS":
        return True
    if path.suffix == ".fnt":
        return not all_fonts and member.size > FONT_LIMIT and path.name not in theme_fonts
    return path.suffix in (".raw", ".wav") and member.size > SOUND_LIMIT


def slim(package: Path, out: Path, all_fonts: bool = False) -> int:
    """Writes the small package and returns its size."""
    with tarfile.open(package) as full:
        members = full.getmembers()
        theme_fonts = {FALLBACK}
        for m in members:
            if m.isfile() and THEME_FILES.search(m.name):
                names = FONT_NAME.findall(full.extractfile(m).read())
                theme_fonts.update(n.decode("utf-8", "replace") for n in names)
        plain = io.BytesIO()
        with tarfile.open(fileobj=plain, mode="w", format=full.format) as small:
            for m in members:
                if not is_extra(m, theme_fonts, all_fonts):
                    small.addfile(m, full.extractfile(m) if m.isfile() else None)
    out.write_bytes(lzma.compress(plain.getvalue(), check=lzma.CHECK_CRC32,
                                  preset=9 | lzma.PRESET_EXTREME))
    return out.stat().st_size


if __name__ == "__main__":
    args = [a for a in sys.argv[1:] if a != "--fonts"]
    if len(args) != 2:
        raise SystemExit(__doc__)
    size = slim(Path(args[0]), Path(args[1]), "--fonts" in sys.argv)
    print(f"{args[1]}: {size / 1e6:.1f} MB")
