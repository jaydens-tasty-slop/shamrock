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


def package(out: Path, player: str) -> None:
    with tarfile.open(out, "w:xz") as t:
        text = (f"target={player}\nversion={VERSION}\ntitle=T\nbranch=master\n"
                f"commit=0123456789\n").encode()
        info = tarfile.TarInfo("MANIFEST")
        info.size = len(text)
        t.addfile(info, io.BytesIO(text))


(ROOT / "build").mkdir(exist_ok=True)
with tempfile.TemporaryDirectory(dir=ROOT / "build") as d:
    site, releases, tag = Path(d) / "site", Path(d) / "releases", f"dev-{VERSION}"
    shutil.copytree(ROOT / "tools", site / "tools")
    (site / "web").mkdir()
    (releases / tag).mkdir(parents=True)
    for player in TITLES:
        package(releases / tag / f"shamrock-dev-{player}-{VERSION}.tar.xz", player)
    source = releases / tag / f"shamrock-dev-source-{VERSION}.tar.xz"
    source.write_bytes(b"the source")
    (releases / f"{tag}.json").write_text(json.dumps(
        {"assets": [{"name": f.name} for f in (releases / tag).iterdir()]}))
    (releases / "list.json").write_text(json.dumps(
        [{"tagName": tag, "isPrerelease": True, "publishedAt": "2026-12-23"},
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
    downloaded = (releases / "downloaded").read_text().split()

page = set(re.findall(r"^  '([\w-]+)': \{", (ROOT / "web/players.js").read_text(), re.MULTILINE))
want = {page_name({"target": p}) for p in TITLES}
failed = False
for what, ok in ((f"the list has {', '.join(sorted(want))}", got == want and len(builds) == 1),
                 ("the page knows them all", want <= page),
                 ("the source wasn't downloaded", source.name not in downloaded)):
    print("ok  " if ok else "FAIL", what)
    failed |= not ok
sys.exit(failed)
