#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Builds one Rockbox commit for the page's list of dev builds.

    tools/dev_build.py --rockbox REPO --branch BRANCH [--commit COMMIT]
        --player yp3t28m --cc PREFIX [--card DIR] [--jobs N]

Makes build/dev/VERSION/: the package Shamrock opens and the archive of the
source it was built from. The build runs in what that archive unpacks to, so
nothing uncommitted can get in, and the archive is the exact source. DIR's
files go on the card too (a theme that isn't in the source tree). PREFIX is
the cross compiler's, .../bin/arm-none-eabi-.

These builds are for the emulator only: the package has none of what a
flasher checks, and its name isn't a release's. tools/publish_dev.sh puts them
online."""

import argparse
import datetime
import hashlib
import io
import os
import shutil
import subprocess
import sys
import tarfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
FLASH = 2 * 1024 * 1024
FIRM, CODECS, END = 0xE000, 0xE0000, 0x150000   # as the source's tools/yp3/package.py
RAM_MB = {"yp3": 1, "yp3t28m": 1}
TITLES = {"yp3": "YP3", "yp3t28m": "YP3-T28M"}


def git(repo: Path, *args: str) -> str:
    return subprocess.run(["git", "-C", repo, *args], check=True, text=True,
                          stdout=subprocess.PIPE).stdout.strip()


def make_source(repo: Path, commit: str, name: str, out: Path) -> None:
    """The commit's tree as NAME.tar.xz; the same commit gives the same bytes."""
    if out.exists():
        return
    part = out.with_suffix(".part")
    with part.open("wb") as f:
        tar = subprocess.Popen(["git", "-C", repo, "archive", "--format=tar",
                                f"--prefix={name}/", commit], stdout=subprocess.PIPE)
        subprocess.run(["xz", "-6", "-T4"], stdin=tar.stdout, stdout=f, check=True)
        if tar.wait():
            raise SystemExit("git archive failed")
    part.rename(out)


class Build:
    def __init__(self, args: argparse.Namespace, version: str, epoch: int,
                 source: Path, folder: Path) -> None:
        self.player, self.jobs = args.player, args.jobs
        self.source, self.folder = source, folder
        self.log = folder / "build.log"
        self.env = os.environ | {"VERSION": version, "SOURCE_DATE_EPOCH": str(epoch),
                                 "TC": args.cc}
        # this PC's folders stay out of what assert() and the like name
        self.defines = (f"EXTRA_DEFINES=-DYP3_RECOVERY_WATCHDOG "
                        f"-ffile-prefix-map={source}=. -ffile-prefix-map={folder}=build")
        folder.mkdir(parents=True, exist_ok=True)
        if not (folder / "Makefile").exists():
            self.run([source / "tools/configure", "--no-ccache",
                      f"--compiler-prefix={args.cc}", f"--target={args.player}",
                      f"--ram={RAM_MB[args.player]}", "--rbdir=/.rockbox", "--type=N"])

    def run(self, command: list, check: bool = True) -> None:
        with self.log.open("a") as log:
            done = subprocess.run(["nice", "-n", "19", *command], check=False, cwd=self.folder,
                                  env=self.env, stdin=subprocess.DEVNULL, stdout=log, stderr=log)
        if check and done.returncode:
            print("\n".join(self.log.read_text(errors="replace").splitlines()[-30:]))
            raise SystemExit(f"{command[0]} failed: {self.log}")

    def make(self, *args: str, check: bool = True) -> None:
        self.run(["make", f"-j{self.jobs}", self.defines, *args], check)

    def everything(self) -> tuple[Path, Path, Path]:
        """The ELF, the codecs in flash and the card's folder"""
        b = self.folder
        elf, codecs = b / "rockbox.elf", b / "lib/rbcodec/codecs/xip/codecs.flash"
        self.make(str(b / "lang_enum.h"), check=False)  # before what includes it
        self.make(str(elf), str(codecs))
        self.make("-k", check=False)    # a few plugins are too big for the player
        self.make("NODEPS=1", "fulltar")
        card = b / "card"
        if card.exists():
            shutil.rmtree(card)
        card.mkdir()
        self.run(["tar", "-xf", "rockbox-full.tar", "-C", card])
        self.run(["sh", self.source / "tools/yp3/rocks.sh", b, card])
        # rocks.sh starts .rockbox/rocks again: the other plugin data, once more
        self.run(["tar", "-xf", "rockbox-full.tar", "-C", card, "--skip-old-files",
                  "--exclude=*.rock", "--exclude=*.ovl", ".rockbox/rocks"])
        (card / ".rockbox" / f"rockbox.{self.player}").unlink(missing_ok=True)
        shutil.rmtree(card / ".rockbox/debug", ignore_errors=True)     # the link map
        return elf, codecs, card

    def flash(self, elf: Path, codecs: Path) -> bytes:
        erased, out = self.folder / "erased.bin", self.folder / "flash.bin"
        erased.write_bytes(b"\xff" * FLASH)
        self.run([sys.executable, self.source / "tools/yp3/package.py", elf, erased, out])
        image, data = bytearray(out.read_bytes()), codecs.read_bytes()
        if CODECS + len(data) > END:
            raise SystemExit("the codecs don't fit")
        image[CODECS:CODECS + len(data)] = data
        return bytes(image[FIRM:END])


def check_private(package: Path) -> None:
    """Nothing in the package names this PC's folders."""
    home = str(Path.home()).encode()
    with tarfile.open(package) as t:
        named = [m.name for m in t if m.isfile() and home in t.extractfile(m).read()]
    if named:
        raise SystemExit(f"{home.decode()} is in {', '.join(named)}")


def write_package(out: Path, manifest: str, flash: bytes, card: Path, epoch: int) -> None:
    with tarfile.open(out, "w:xz", format=tarfile.GNU_FORMAT) as t:
        def add(name: str, data: bytes) -> None:
            info = tarfile.TarInfo(name)
            info.size, info.mtime = len(data), epoch
            t.addfile(info, io.BytesIO(data))
        add("MANIFEST", manifest.encode())
        add(f"flash/{FIRM:#010x}.bin", flash)
        for f in sorted(card.rglob("*")):
            if f.is_file():
                add(f"card/{f.relative_to(card)}", f.read_bytes())


def main() -> None:
    p = argparse.ArgumentParser(description=__doc__,
                                formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--rockbox", type=Path, required=True)
    p.add_argument("--branch", required=True)
    p.add_argument("--commit", help="on BRANCH (default: its newest)")
    p.add_argument("--player", choices=RAM_MB, required=True)
    p.add_argument("--cc", required=True)
    p.add_argument("--card", type=Path)
    p.add_argument("--jobs", type=int, default=4)
    args = p.parse_args()

    commit = git(args.rockbox, "rev-parse", "--verify", f"{args.commit or args.branch}^{{commit}}")
    if subprocess.run(["git", "-C", args.rockbox, "merge-base", "--is-ancestor", commit,
                       args.branch], check=False).returncode:
        raise SystemExit(f"{commit[:10]} isn't on {args.branch}")
    epoch = int(git(args.rockbox, "log", "-1", "--format=%ct", commit))
    day = datetime.datetime.fromtimestamp(epoch, datetime.UTC).strftime("%y%m%d")
    version = f"{commit[:10]}-{day}"
    out = ROOT / "build/dev" / version
    out.mkdir(parents=True, exist_ok=True)

    name = f"shamrock-dev-source-{version}"
    source = out / f"{name}.tar.xz"
    make_source(args.rockbox, commit, name, source)
    work = ROOT / "build/dev-work"
    tree = work / version
    if not tree.exists():
        fresh = work / f"{version}.new"
        if fresh.exists():
            shutil.rmtree(fresh)
        fresh.mkdir(parents=True)
        subprocess.run(["tar", "-xf", source, "-C", fresh, "--strip-components=1"], check=True)
        fresh.rename(tree)

    build = Build(args, version, epoch, tree, work / f"{version}-{args.player}")
    elf, codecs, card = build.everything()
    if args.card:
        shutil.copytree(args.card, card, dirs_exist_ok=True)
    manifest = (f"target={args.player}\nversion={version}\n"
                f"title=Rockbox dev build for the {TITLES[args.player]}: "
                "emulator only, don't flash\n"
                f"branch={args.branch}\ncommit={commit}\n")
    package = out / f"shamrock-dev-{args.player}-{version}.tar.xz"
    write_package(package, manifest, build.flash(elf, codecs), card, epoch)
    check_private(package)
    rocks = sum(1 for _ in (card / ".rockbox/rocks").rglob("*.rock"))
    print(f"{rocks} plugins; built from {args.branch} {commit[:10]}")
    for f in (package, source):
        print(hashlib.sha256(f.read_bytes()).hexdigest(), f.stat().st_size, f)


if __name__ == "__main__":
    main()
