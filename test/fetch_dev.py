#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""tools/fetch-dev.sh with a stand-in for GitHub: every player's package of a
dev build gets into the page's list, its source doesn't. Needs jq."""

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
GH = r'''#!/bin/sh
# gh release {list|view TAG|download TAG} ...
do=$2; tag=$3; shift 2
while [ $# -gt 0 ]; do
    case $1 in --jq) jq=$2;; --dir) dir=$2;; --pattern) pattern=$2;; esac
    shift
done
case $do in
list) jq -r "$jq" "$RELEASES/list.json" ;;
view) jq -r "$jq" "$RELEASES/$tag.json" ;;
download) echo "$pattern" >> "$RELEASES/downloaded"
          mkdir -p "$dir"; cp "$RELEASES/$tag/"$pattern "$dir/" ;;
esac
'''


def package(out: Path, player: str, version: str) -> None:
    with tarfile.open(out, "w:xz") as t:
        text = (f"target={player}\nversion={version}\ntitle=T\nbranch=master\n"
                f"commit={version[:10]}\n").encode()
        info = tarfile.TarInfo("MANIFEST")
        info.size = len(text)
        t.addfile(info, io.BytesIO(text))


(ROOT / "build").mkdir(exist_ok=True)
with tempfile.TemporaryDirectory(dir=ROOT / "build") as d:
    site, releases, tag = Path(d) / "site", Path(d) / "releases", f"dev-{VERSION}"
    shutil.copytree(ROOT / "tools", site / "tools")
    (site / "web").mkdir()
    for version, players in ((VERSION, list(TITLES)), (LATER, ["ts17", "ts28"])):
        at = releases / f"dev-{version}"
        at.mkdir(parents=True)
        for player in players:
            package(at / f"shamrock-dev-{player}-{version}.tar.xz", player, version)
        (at / f"shamrock-dev-source-{version}.tar.xz").write_bytes(b"the source")
        (releases / f"{at.name}.json").write_text(json.dumps(
            {"assets": [{"name": f.name} for f in at.iterdir()]}))
    (releases / "list.json").write_text(json.dumps(
        [{"tagName": tag, "isPrerelease": True, "publishedAt": "2026-12-23T22:00"},
         {"tagName": f"dev-{LATER}", "isPrerelease": True, "publishedAt": "2026-12-23T23:00"},
         {"tagName": "v1", "isPrerelease": False, "publishedAt": "2026-12-24"}]))
    gh = Path(d) / "bin/gh"
    gh.parent.mkdir()
    gh.write_text(GH)
    gh.chmod(0o755)
    subprocess.run([site / "tools/fetch-dev.sh"], check=True, stdout=subprocess.DEVNULL,
                   env=os.environ | {"PATH": f"{gh.parent}:{os.environ['PATH']}",
                                     "RELEASES": str(releases)})
    builds = json.loads((site / "web/builds.json").read_text())["builds"]
    got = {name for b in builds for name in b["files"]}
    # as the page looks for the newest of each
    newest = {name: next(b["id"] for b in builds if name in b["files"]) for name in got}
    downloaded = (releases / "downloaded").read_text().split()

page = set(re.findall(r"^  '([\w-]+)': \{", (ROOT / "web/players.js").read_text(), re.MULTILINE))
want = {page_name({"target": p}) for p in TITLES}
failed = False
for what, ok in ((f"the list has {', '.join(sorted(want))}", got == want and len(builds) == 2),
                 ("the page knows them all", want <= page),
                 ("a later build of two players is the newest of those two only",
                  {n for n, v in newest.items() if v == LATER} == {"ts17", "ts28"}),
                 ("the source wasn't downloaded", not any("source" in d for d in downloaded))):
    print("ok  " if ok else "FAIL", what)
    failed |= not ok
sys.exit(failed)
