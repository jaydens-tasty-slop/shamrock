#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Which player a package is for, by its MANIFEST: the emulator and the build
list (tools/builds.py) agree, also on the YP3-T28M's releases, whose target is
the family's. No packages needed."""
import io
import subprocess
import sys
import tarfile
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
import builds  # noqa: E402

FAMILY = "boards=yp3,yp3-s,yp3-a,yp3-v\n"
CASES = [("target=yp3\n" + FAMILY, "yp3"), ("target=yp3\n", "yp3"),
         ("target=yp3\nboards=yp3-t28m\n", "yp3-t28m"), ("target=yp3t28m\n", "yp3-t28m"),
         ("target=ts28\n", "ts28")]
# apart in the page's list, one player for the emulator
VANILLA = [("target=ts28\nflavour=vanilla\n", "ts28-vanilla"),
           ("target=yp3t28m\nflavour=vanilla\n", "yp3-t28m-vanilla")]
REFUSED = "This package is for another player"

bad = 0
with tempfile.TemporaryDirectory() as folder:
    package = Path(folder) / "package.tar.xz"
    for text, want in CASES + VANILLA:
        with tarfile.open(package, "w:xz") as t:
            for name, data in (("MANIFEST", (text + "version=v\n").encode()),
                               ("flash/0x0.bin", bytes(64))):
                info = tarfile.TarInfo(name)
                info.size = len(data)
                t.addfile(info, io.BytesIO(data))
        takes = [p for p in ("yp3", "yp3-t28m", "ts28") if REFUSED not in subprocess.run(
            [ROOT / "build/shamrock", p, f"package={package}"], input="quit\n", text=True,
            capture_output=True, timeout=60).stdout]
        listed = builds.player(builds.manifest(package))
        ok = takes == [want.removesuffix("-vanilla")] and listed == want
        bad += not ok
        print("ok  " if ok else "FAIL", " ".join(text.split()), "->", takes, listed)
sys.exit(bad > 0)
