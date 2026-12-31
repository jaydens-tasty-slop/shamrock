#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""The builds the web page offers: web/builds.json and the packages under
web/builds/ (docs/interface.md).

    tools/builds.py add PACKAGE.tar.xz... [--dev --source URL] [--title T] [--note TEXT]
    tools/builds.py extras FOLDER [--start SHA256]
    tools/builds.py list

Packages of one version (their MANIFEST's) are one build. A dev build
(tools/dev_build.py) needs the address of its exact source; its branch and
commit are in its MANIFEST, and its note if it has one: what is new, in a few words.
A note given here goes before that. The page starts with a small copy of each package (tools/slim.py) and
offers the full one. extras: test music, books and videos for every player's card;
--start: the checksum of an earlier version's file that this one begins with, so that
who has it fetches only the rest. The newest DEV_KEEP dev builds stay, and
an older one with a player's last package."""

import argparse
import datetime
import hashlib
import json
import shutil
import tarfile
from itertools import accumulate
from pathlib import Path

from slim import slim

WEB = Path(__file__).resolve().parent.parent / "web"
LIST = WEB / "builds.json"
DEV_KEEP = 2
T28M = "yp3-t28m"
RELEASES = "https://github.com/jaydens-tasty-slop/rockbox/releases/tag/"


def manifest(package: Path) -> dict[str, str]:
    with tarfile.open(package) as t:
        first = t.next()
        if first is None or first.name.removeprefix("./") != "MANIFEST":
            raise SystemExit(f"{package}: not a Rockbox package (no MANIFEST first)")
        f = t.extractfile(first)
        assert f
        lines = f.read().decode().splitlines()
    return dict(line.split("=", 1) for line in lines if "=" in line)


def player(m: dict[str, str]) -> str:
    """The page's name (web/players.js) for the player of a package with
    MANIFEST M. A release for the YP3-T28M says target=yp3, the family, and
    boards=yp3-t28m; a dev build says target=yp3t28m. A touch player's vanilla
    flavour is a player of its own there, with its own card."""
    name = T28M if m.get("boards") == T28M or m["target"] == "yp3t28m" else m["target"]
    return name + "-vanilla" if m.get("flavour") == "vanilla" else name


def entry(file: Path) -> dict:
    """A file under web/ as the page's list has it"""
    return {"url": str(file.relative_to(WEB)), "size": file.stat().st_size,
            "sha256": hashlib.sha256(file.read_bytes()).hexdigest()}


def read() -> dict:
    return json.loads(LIST.read_text()) if LIST.exists() else {"builds": []}


def load() -> list[dict]:
    return read()["builds"]


def save(builds: list[dict]) -> None:
    dev, players = list[dict](), set[str]()
    for i, b in enumerate(b for b in builds if b["kind"] == "dev"):
        if i >= DEV_KEEP and players.issuperset(b["files"]):
            dev.append(b)
        players.update(b["files"])
    builds = [b for b in builds if b not in dev]
    LIST.write_text(json.dumps(read() | {"builds": builds}, indent=1) + "\n")
    for b in dev:
        shutil.rmtree(WEB / "builds" / b["id"])
        print(f"removed {b['id']}")


def add(args: argparse.Namespace) -> None:
    if args.dev and not args.source:
        raise SystemExit("a dev build needs --source, where its exact source is")
    builds = load()
    for package in args.packages:
        m = manifest(package)
        version = m["version"]
        kind = "dev" if args.dev else "release"
        folder = WEB / "builds" / version
        folder.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(package, folder / package.name)
        build = next((b for b in builds if b["id"] == version), None)
        if build is None:
            day = version.rsplit("-", 1)[-1]
            date = datetime.datetime.strptime(day, "%y%m%d").date().isoformat()
            build = {"id": version, "title": args.title or f"Rockbox {version.split('-')[0]}",
                     "date": date, "kind": kind,
                     "source": args.source or RELEASES + version, "files": {}}
            if args.dev:
                build |= {"branch": m["branch"], "commit": m["commit"]}
            builds.append(build)
        quick = folder / package.name.replace(".tar.xz", "-quick.tar.xz")
        if note := args.note or build.get("note") or m.get("note"):
            build["note"] = note
        slim(package, quick, all_fonts=args.dev)
        file = entry(quick) | {"full": entry(folder / package.name)}
        with tarfile.open(quick) as t:
            if "card/" + VIDEO_PLAYER in t.getnames():
                file["videos"] = True
        build["files"][player(m)] = file
        print(f"{kind} {version}: {player(m)}")
    builds.sort(key=lambda b: b["date"], reverse=True)
    save(builds)


# What a type of file is good for only with a plugin on the card
VIDEO_PLAYER = ".rockbox/rocks/viewers/videoplayer.rock"
NEEDS = {"book": ".rockbox/rocks/apps/reader.rock", "model": ".rockbox/rocks/apps/rockgpt.rock",
         "video": VIDEO_PLAYER, "subtitles": VIDEO_PLAYER}


# The bytes of all the files, and of an earlier version's. Not .xz inside: GitHub Pages
# packs a .bin for a browser that takes gzip, and then a part of it is a part of that.
FILES, START = "files.xz", "start.xz"


def extras(args: argparse.Namespace) -> None:
    """The files of FOLDER/manifest.json one after the other in one download"""
    listed = json.loads((args.folder / "manifest.json").read_text())["files"]
    out = WEB / "builds/extras"
    shutil.rmtree(out, ignore_errors=True)
    out.mkdir(parents=True)
    files, so_far, start = [], hashlib.sha256(), None
    with (out / FILES).open("wb") as f:
        for item in listed:
            data = (args.folder / "card" / item["path"]).read_bytes()
            if hashlib.sha256(data).hexdigest() != item["sha256"]:
                raise SystemExit(f"{item['path']}: not the file that was listed")
            f.write(data)
            so_far.update(data)
            if so_far.hexdigest() == args.start:
                start = {"size": f.tell(), "sha256": args.start}
            files.append({"path": item["path"], "size": len(data), "type": item["type"]}
                         | ({"needs": NEEDS[item["type"]]} if item["type"] in NEEDS else {}))
    if args.start and not start:
        raise SystemExit(f"these files don't begin with {args.start}")
    shutil.copyfile(args.folder / "CREDITS.md", out / "CREDITS.md")
    credits = {"credits": str((out / "CREDITS.md").relative_to(WEB))}
    listed = {"extras": entry(out / FILES) | credits | {"files": files}}
    if start:
        # A page from before testFiles would fetch all of it again: it goes on with the start.
        whole = (out / FILES).read_bytes()
        (out / START).write_bytes(whole[:start["size"]])
        ends = accumulate(f["size"] for f in files)
        listed = {"testFiles": listed["extras"] | {"start": start},
                  "extras": entry(out / START) | credits | {
                      "files": [f for f, end in zip(files, ends) if end <= start["size"]]}}
    LIST.write_text(json.dumps({k: v for k, v in read().items() if k != "testFiles"} | listed, indent=1) + "\n")
    print(f"extras: {len(files)} files")


def main() -> None:
    p = argparse.ArgumentParser(description=__doc__,
                                formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = p.add_subparsers(required=True)
    a = sub.add_parser("add")
    a.add_argument("packages", nargs="+", type=Path)
    a.add_argument("--dev", action="store_true")
    a.add_argument("--source")
    a.add_argument("--title")
    a.add_argument("--note")
    a.set_defaults(run=add)
    e = sub.add_parser("extras")
    e.add_argument("folder", type=Path)
    e.add_argument("--start")
    e.set_defaults(run=extras)
    sub.add_parser("list").set_defaults(run=lambda _: [print(b["kind"], b["id"], *b["files"])
                                                       for b in load()])
    args = p.parse_args()
    args.run(args)


if __name__ == "__main__":
    main()
