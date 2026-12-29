#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Builds one Rockbox commit for the page's list of dev builds.

    tools/dev_build.py --rockbox REPO --branch BRANCH [--commit COMMIT]
        --player yp3|yp3t28m|yp4|m7|d30|ts17|ts28 --cc PREFIX [--flavour vanilla]
        [--card DIR] [--note TEXT] [--jobs N]

Makes build/dev/VERSION/: the package Shamrock opens and the archive of the
source it was built from. The build runs in what that archive unpacks to, so
nothing uncommitted can get in, and the archive is the exact source. DIR's
files go on the card too (a theme that isn't in the source tree). PREFIX is
the cross compiler's, .../bin/arm-none-eabi-. The vanilla flavour of a touch
player, as a release's, has Rockbox's own touch, keys and themes, without our
additions; its name is ts28-vanilla. TEXT is what is new, in a few words, for the page's
list: "Covers in every theme".

These builds are for the emulator only: the package has none of what a
flasher checks, and its name isn't a release's. tools/publish_dev.sh puts them
online."""

import argparse
import datetime
import fcntl
import hashlib
import io
import os
import re
import shutil
import subprocess
import sys
import tarfile
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
FLASH = 2 * 1024 * 1024
# A build names where its codecs go in the flash (a CPU address); an older one doesn't
XIP, AREA_MARK = 0xC00000, "__xip_codec_area"
# The SL6801's players: the firmware, the codecs' place in such an older build, and their size
FIRM, CODECS, AREA = 0xE000, 0xE0000, 0x70000
# The SL6806's players: the firmware, by board, and the codecs, 1 MiB
SL6806_FIRM, SL6806_AREA = {"yp4": 0x10000, "m7": 0xC000, "d30": 0x10000}, 0x100000
SL6806_CODECS = 0x100000    # before 2026-12-23
# The Lark chip's players: a rescue stub, which no package has, then Rockbox
LARK_STUB, LARK_FIRM, LARK_END = 0x14000, 0x15000, 0x1BB000
RAM_MB = {"yp3": 1, "yp3t28m": 1, "yp4": 1, "m7": 1, "d30": 1, "ts17": 4, "ts28": 4}
TITLES = {"yp3": "YP3", "yp3t28m": "YP3-T28M", "yp4": "YP4", "m7": "M7", "d30": "D30",
          "ts17": "TS17", "ts28": "TS28"}
SWITCHES = {"yp3": "YP3", "yp3t28m": "YP3", "yp4": "YP3", "m7": "YP3", "d30": "YP3",
            "ts17": "TS17", "ts28": "TS28"}     # of their config
FLAVOURED = ("ts28", "yp3t28m")     # touch players: enhanced, or vanilla (tools/yp3/release.sh)


NOTE_MAX = 80        # two lines of the list on a phone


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
        self.player, self.jobs, self.cc = args.player, args.jobs, args.cc
        # card data of some games, from their public repositories, as in a release
        self.games = ROOT / "build/pokitto"
        self.lark = args.player in ("ts17", "ts28")
        self.source, self.folder = source, folder
        self.log = folder / "build.log"
        self.env = os.environ | {"VERSION": version, "SOURCE_DATE_EPOCH": str(epoch),
                                 "TC": args.cc}
        # without this switch the SL6806's power-off only waits for the watchdog
        off = "-DYP4_REAL_POWEROFF " if args.player in SL6806_FIRM else ""
        vanilla = "-DTOUCH_VANILLA " if args.flavour == "vanilla" else ""
        # this PC's folders stay out of what assert() and the like name
        self.defines = (f"EXTRA_DEFINES=-D{SWITCHES[args.player]}_RECOVERY_WATCHDOG {off}{vanilla}"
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
        self.run(["make", f"-j{self.jobs}", self.defines, f"POKITTO_UPSTREAM={self.games}",
                  *args], check)

    def everything(self) -> tuple[Path, Path | None, Path]:
        """The ELF, the codecs in flash if they go there, and the card's folder"""
        b = self.folder
        elf = b / "rockbox.elf"
        codecs = None if self.lark else b / "lib/rbcodec/codecs/xip/codecs.flash"
        self.run(["sh", self.source / "apps/plugins/pokitto/tools/fetch_upstream.sh", self.games])
        self.make(str(b / "lang_enum.h"), check=False)  # before what includes it
        self.make(*(str(f) for f in (elf, codecs) if f))
        self.make("-k", check=self.lark)    # a few plugins are too big for the YP3s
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

    def codec_area(self, elf: Path, older: int) -> int:
        """Where the codecs go in the flash; OLDER: in a build that doesn't say"""
        symbols = subprocess.run([f"{self.cc}nm", elf], check=True, text=True,
                                 stdout=subprocess.PIPE).stdout
        mark = re.search(rf"^(\w+) \w {AREA_MARK}$", symbols, re.MULTILINE)
        return int(mark[1], 16) - XIP if mark else older

    def flash(self, elf: Path, codecs: Path | None) -> tuple[int, bytes]:
        """Where the firmware goes in the flash, and what"""
        if codecs is None:
            out = self.folder / "flash.bin"
            self.run([f"{self.cc}objcopy", "-O", "binary", elf, out])
            image = out.read_bytes()
            if image[8:12] != b"RBRS" or LARK_STUB + len(image) > LARK_END:
                raise SystemExit("no rescue stub before the firmware, or it doesn't fit")
            return LARK_FIRM, image[LARK_FIRM - LARK_STUB:]
        if self.player in SL6806_FIRM:
            out, firm = self.folder / "flash.bin", SL6806_FIRM[self.player]
            self.run([sys.executable, self.source / "tools/yp3/package.py",
                      "--board", self.player, elf, out])
            image, data = out.read_bytes(), codecs.read_bytes()
            at = self.codec_area(elf, SL6806_CODECS)
            if firm + len(image) > at or len(data) > SL6806_AREA:
                raise SystemExit("the firmware or the codecs don't fit")
            return firm, image.ljust(at - firm, b"\xff") + data
        erased, out = self.folder / "erased.bin", self.folder / "flash.bin"
        erased.write_bytes(b"\xff" * FLASH)
        self.run([sys.executable, self.source / "tools/yp3/package.py", elf, erased, out])
        image, data = bytearray(out.read_bytes()), codecs.read_bytes()
        at = self.codec_area(elf, CODECS)
        if len(data) > AREA:
            raise SystemExit("the codecs don't fit")
        image[at:at + AREA] = data.ljust(AREA, b"\xff")
        return FIRM, bytes(image[FIRM:at + AREA])


def check_theme(player: str, source: Path, card: Path) -> None:
    """A touch player's first start loads its config's theme."""
    if player in ("yp3", *SL6806_FIRM):
        return      # the YP3's config names the YP3-T28M's
    config = source / f"firmware/export/config/{SWITCHES[player].lower()}.h"
    theme = re.search(r'^#define DEFAULT_THEME +"(.+)"', config.read_text(), re.MULTILINE)
    if theme and not (card / f".rockbox/themes/{theme[1]}.cfg").exists():
        raise SystemExit(f"no {theme[1]} theme on the card: give its files with --card")


def check_private(package: Path) -> None:
    """Nothing in the package, its zips' files included, names this PC's
    folders or its user."""
    home = Path.home()
    private = re.compile(rb"%b|(?<![a-z0-9])%b(?![a-z0-9])" % (
        re.escape(str(home).encode()), re.escape(home.name.encode())), re.IGNORECASE)
    named = []
    with tarfile.open(package) as t:
        for m in t:
            data = [m.name.encode(), t.extractfile(m).read() if m.isfile() else b""]
            if zipfile.is_zipfile(io.BytesIO(data[1])):
                with zipfile.ZipFile(io.BytesIO(data[1])) as z:
                    data += [z.read(n) for n in z.namelist()]
            if any(map(private.search, data)):
                named.append(m.name)
    if named:
        raise SystemExit(f"{home} or its user's name is in {', '.join(named)}")


def write_package(out: Path, manifest: str, at: int, flash: bytes, card: Path, epoch: int) -> None:
    with tarfile.open(out, "w:xz", format=tarfile.GNU_FORMAT) as t:
        def add(name: str, data: bytes) -> None:
            info = tarfile.TarInfo(name)
            info.size, info.mtime = len(data), epoch
            t.addfile(info, io.BytesIO(data))
        add("MANIFEST", manifest.encode())
        add(f"flash/{at:#010x}.bin", flash)
        for f in sorted(card.rglob("*")):
            name = f"card/{f.relative_to(card)}"
            if f.is_file():
                add(name, f.read_bytes())
            elif f.is_dir():        # an empty one counts too (eqs)
                info = tarfile.TarInfo(name)
                info.type, info.mode, info.mtime = tarfile.DIRTYPE, 0o755, epoch
                t.addfile(info)


def main() -> None:
    p = argparse.ArgumentParser(description=__doc__,
                                formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--rockbox", type=Path, required=True)
    p.add_argument("--branch", required=True)
    p.add_argument("--commit", help="on BRANCH (default: its newest)")
    p.add_argument("--player", choices=RAM_MB, required=True)
    p.add_argument("--cc", required=True)
    p.add_argument("--flavour", choices=("enhanced", "vanilla"), default="enhanced")
    p.add_argument("--card", type=Path)
    p.add_argument("--note", default="", help="what is new, for the page's list")
    p.add_argument("--jobs", type=int, default=4)
    args = p.parse_args()
    if len(args.note) > NOTE_MAX or not args.note.isprintable():
        p.error(f"--note is one line, up to {NOTE_MAX} characters")
    vanilla = args.flavour == "vanilla"
    if vanilla and args.player not in FLAVOURED:
        p.error(f"only {' and '.join(FLAVOURED)} have a vanilla flavour")
    if vanilla and args.card and any((args.card / ".rockbox" / d).exists() for d in ("themes", "wps")):
        p.error("a vanilla card has only Rockbox's own themes, not --card's")
    name = args.player + "-vanilla" * vanilla       # its files' and folders'

    commit = git(args.rockbox, "rev-parse", "--verify", f"{args.commit or args.branch}^{{commit}}")
    if subprocess.run(["git", "-C", args.rockbox, "merge-base", "--is-ancestor", commit,
                       args.branch], check=False).returncode:
        raise SystemExit(f"{commit[:10]} isn't on {args.branch}")
    epoch = int(git(args.rockbox, "log", "-1", "--format=%ct", commit))
    day = datetime.datetime.fromtimestamp(epoch, datetime.UTC).strftime("%y%m%d")
    version = f"{commit[:10]}-{day}"
    out = ROOT / "build/dev" / version
    out.mkdir(parents=True, exist_ok=True)
    package = out / f"shamrock-dev-{name}-{version}.tar.xz"
    if package.exists():
        raise SystemExit(f"{package} is there already, and may have been checked: move it away, "
                         "or build in a worktree of your own")
    lock = (out / f".{name}.lock").open("w")     # until this process ends
    try:
        fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
    except BlockingIOError:
        raise SystemExit(f"another build of {name} {version} runs in {ROOT}") from None

    archive = f"shamrock-dev-source-{version}"
    source = out / f"{archive}.tar.xz"
    work = ROOT / "build/dev-work"
    tree = work / version
    with (out / ".source.lock").open("w") as one:       # for the builds of all players
        fcntl.flock(one, fcntl.LOCK_EX)
        make_source(args.rockbox, commit, archive, source)
        if not tree.exists():
            fresh = work / f"{version}.new"
            if fresh.exists():
                shutil.rmtree(fresh)
            fresh.mkdir(parents=True)
            subprocess.run(["tar", "-xf", source, "-C", fresh, "--strip-components=1"], check=True)
            fresh.rename(tree)

    build = Build(args, version, epoch, tree, work / f"{version}-{name}")
    elf, codecs, card = build.everything()
    if args.card:
        shutil.copytree(args.card, card, dirs_exist_ok=True)
    if not vanilla:     # that one starts with Rockbox's own
        check_theme(args.player, tree, card)
    manifest = (f"target={args.player}\nversion={version}\n"
                f"title=Rockbox dev build for the {TITLES[args.player]}{', vanilla touch' * vanilla}: "
                "emulator only, don't flash\n"
                f"branch={args.branch}\ncommit={commit}\n" + "flavour=vanilla\n" * vanilla
                + (f"note={args.note}\n" if args.note else ""))
    write_package(package, manifest, *build.flash(elf, codecs), card, epoch)
    check_private(package)
    rocks = sum(1 for _ in (card / ".rockbox/rocks").rglob("*.rock"))
    print(f"{rocks} plugins; built from {args.branch} {commit[:10]}")
    for f in (package, source):
        print(hashlib.sha256(f.read_bytes()).hexdigest(), f.stat().st_size, f)


if __name__ == "__main__":
    main()
