#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""tools/fetch-dev.sh with a stand-in for GitHub: every player's package of a
dev build gets into the page's list, its source doesn't, and an old build stays
only for a player it has the last package of. Needs jq."""

import io
import json
import os
import re
import shutil
import subprocess
import sys
import tarfile
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "tools"))
from builds import player as page_name
from dev_build import TITLES

VERSION = "0123456789-261223"
LATER = "abcdef0123-261223"         # the same day, of two players only
LATEST = "bbbbbb0123-261224"
OLD = "aaaaaa0123-261222"           # all its players have a later package
GH = r'''#!/bin/sh
# gh api ADDRESS ..., gh release {view TAG|download TAG} ...
do=$2; [ "$1" = api ] && do=api; tag=$3; shift 2
while [ $# -gt 0 ]; do
    case $1 in --jq) jq=$2;; --dir) dir=$2;; --pattern) pattern=$2;; esac
    shift
done
case $do in
api) jq -r "$jq" "$RELEASES/list.json" ;;
view) jq -r "$jq" "$RELEASES/$tag.json" ;;
download) echo "$pattern" >> "$RELEASES/downloaded"
          mkdir -p "$dir"; cp "$RELEASES/$tag/"$pattern "$dir/" ;;
esac
'''


VANILLA = ["ts28-vanilla", "yp3t28m-vanilla"]     # packages beside the player's own


def package(out: Path, player: str, version: str) -> None:
    with tarfile.open(out, "w:xz") as t:
        target, _, flavour = player.partition("-")
        text = (f"target={target}\nversion={version}\ntitle=T\nbranch=master\n"
                f"commit={version[:10]}\n" + (f"flavour={flavour}\n" if flavour else "")).encode()
        info = tarfile.TarInfo("MANIFEST")
        info.size = len(text)
        t.addfile(info, io.BytesIO(text))


def assets(releases: Path, tag: str) -> list[dict[str, str]]:
    return [{"name": f.name} for f in (releases / tag).glob("*")]


(ROOT / "build").mkdir(exist_ok=True)
with tempfile.TemporaryDirectory(dir=ROOT / "build") as d:
    site, releases, tag = Path(d) / "site", Path(d) / "releases", f"dev-{VERSION}"
    shutil.copytree(ROOT / "tools", site / "tools")
    (site / "web").mkdir()
    for version, players in ((OLD, ["ts28"]), (VERSION, [*TITLES, *VANILLA]), (LATER, ["ts17", "ts28"]),
                             (LATEST, ["ts28"])):
        at = releases / f"dev-{version}"
        at.mkdir(parents=True)
        for player in players:
            package(at / f"shamrock-dev-{player}-{version}.tar.xz", player, version)
        (at / f"shamrock-dev-source-{version}.tar.xz").write_bytes(b"the source")
        (releases / f"{at.name}.json").write_text(json.dumps({"assets": assets(releases, at.name)}))
    (releases / "list.json").write_text(json.dumps(
        [{"tag_name": name, "prerelease": name != "v1", "draft": False, "published_at": when,
          "assets": assets(releases, name)}
         for name, when in ((tag, "2026-12-23T22:00"), (f"dev-{OLD}", "2026-12-22T22:00"),
                            (f"dev-{LATER}", "2026-12-23T23:00"), ("v1", "2026-12-24T23:00"),
                            (f"dev-{LATEST}", "2026-12-24T22:00"))]))
    gh = Path(d) / "bin/gh"
    gh.parent.mkdir()
    gh.write_text(GH)
    gh.chmod(0o755)
    env = os.environ | {"PATH": f"{gh.parent}:{os.environ['PATH']}", "RELEASES": str(releases)}
    old = subprocess.run([site / "tools/dev_releases.sh", "old"], check=True, env=env,
                         capture_output=True, text=True).stdout.split()
    subprocess.run([site / "tools/fetch-dev.sh"], check=True, stdout=subprocess.DEVNULL, env=env)
    builds = json.loads((site / "web/builds.json").read_text())["builds"]
    got = {name for b in builds for name in b["files"]}
    # as the page looks for the newest of each
    newest = {name: next(b["id"] for b in builds if name in b["files"]) for name in got}
    downloaded = (releases / "downloaded").read_text().split()

page = set(re.findall(r"^  '([\w-]+)': \{", (ROOT / "web/players.js").read_text(), re.MULTILINE))
page |= {f"{p}-vanilla" for p in ("ts28", "yp3-t28m")}      # made from the normal ones
want = {page_name({"target": p}) for p in TITLES} | {"ts28-vanilla", "yp3-t28m-vanilla"}
failed = False
for what, ok in ((f"the list has {', '.join(sorted(want))}", got == want and len(builds) == 3),
                 ("only the build without a last package is old", old == [f"dev-{OLD}"]),
                 ("the page knows them all", want <= page),
                 ("each player's newest is its latest build",
                  newest == dict.fromkeys(want, VERSION) | {"ts17": LATER, "ts28": LATEST}),
                 ("the source wasn't downloaded", not any("source" in d for d in downloaded))):
    print("ok  " if ok else "FAIL", what)
    failed |= not ok
sys.exit(failed)
