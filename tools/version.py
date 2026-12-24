#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Writes web/version.js: the page's own files with their checksums, which
web/sw.js keeps for a start without a connection. Run it last, before web/ is
published; a checkout works without it. --print writes to the terminal."""

import hashlib
import json
import sys
from pathlib import Path

WEB = Path(__file__).resolve().parent.parent / "web"
NOT_THE_PAGE = {"fake", "builds", "builds.json", "sw.js", "version.js", "demo", "404.html"}


def main() -> None:
    files = {str(f.relative_to(WEB)): hashlib.sha256(f.read_bytes()).hexdigest()
             for f in sorted(WEB.rglob("*"))
             if f.is_file() and f.relative_to(WEB).parts[0] not in NOT_THE_PAGE}
    version = hashlib.sha256((WEB / "sw.js").read_bytes() + json.dumps(files).encode()).hexdigest()[:12]
    text = f"self.SHELL = {json.dumps({'version': version, 'files': files}, indent=1)};\n"
    if "--print" in sys.argv:
        print(text, end="")
    else:
        (WEB / "version.js").write_text(text)
        print(f"web/version.js: {version}, {len(files)} files")


if __name__ == "__main__":
    main()
