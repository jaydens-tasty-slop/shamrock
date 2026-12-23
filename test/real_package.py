#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Makes build/real.tar.xz for test/real.mjs: the newest YP3 release in
web/builds.json, made small, with a ten-minute 440 Hz tone on the card."""

import array
import io
import json
import lzma
import math
import sys
import tarfile
import wave
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "tools"))
from slim import slim  # noqa: E402

RATE = 44100


def tone(seconds: int) -> bytes:
    period = array.array("h")
    for i in range(RATE):           # one second holds whole periods
        value = round(8000 * math.sin(2 * math.pi * 440 * i / RATE))
        period.extend((value, value))
    out = io.BytesIO()
    with wave.open(out, "wb") as w:
        w.setparams((2, 2, RATE, 0, "NONE", ""))
        w.writeframes(period.tobytes() * seconds)
    return out.getvalue()


def main() -> None:
    builds = json.loads((ROOT / "web/builds.json").read_text())["builds"]
    build = next(b for b in builds if b["kind"] == "release" and "yp3" in b["files"])
    out = ROOT / "build/real.tar.xz"
    stamp = out.with_suffix(".id")
    if out.exists() and stamp.exists() and stamp.read_text() == build["id"]:
        return
    slim(ROOT / "web" / build["files"]["yp3"]["url"], out)
    tar = io.BytesIO(lzma.decompress(out.read_bytes()))
    with tarfile.open(fileobj=tar, mode="a") as t:
        sound = tone(600)
        info = tarfile.TarInfo("card/tone.wav")
        info.size = len(sound)
        t.addfile(info, io.BytesIO(sound))
    out.write_bytes(lzma.compress(tar.getvalue(), check=lzma.CHECK_CRC32))
    stamp.write_text(build["id"])


if __name__ == "__main__":
    main()
