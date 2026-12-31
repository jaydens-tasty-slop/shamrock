#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""The test files with videos: short clips of films, cut and encoded with ffmpeg
for what every player can show, added to an earlier archive of test files
(tools/fetch-extras.sh). Its files stay as they are.

    tools/test_videos.py FILMS TEST-FILES.tar OUT.tar

FILMS: the folder with the films, by the names in CLIPS."""

import hashlib
import io
import json
import subprocess
import sys
import tarfile
import tempfile
from collections import Counter
from dataclasses import dataclass
from datetime import date, datetime, timezone
from pathlib import Path

DAY = date(2026, 12, 31)

BUNNY = "bigbuckbunny/big_buck_bunny_1080p_h264.mov"
ANGELS = "Hell's Angels (1930)/hells_angels.webm"
CALIGARI = "das_cabinet/Das_Cabinet_des_Dr._Caligari.webm"

CC_BY = ("CC BY 3.0", "[CC BY 3.0](https://creativecommons.org/licenses/by/3.0/): "
         "(c) copyright 2008, Blender Foundation / [www.bigbuckbunny.org](https://www.bigbuckbunny.org)")
PD_US = ("Public domain in the United States",) * 2

# 160 wide is a small screen's length, and twice that a large one's. Every
# player with the Video Player decodes it at the film's own rate.
MJPEG = "-c:v mjpeg -q:v 3 -pix_fmt yuvj420p".split()
SOUND = "-af loudnorm=I=-18:TP=-2,aresample=44100 -c:a mp2".split()
STEREO, MONO = [*SOUND, "-ac", "2", "-b:a", "128k"], [*SOUND, "-ac", "1", "-b:a", "64k"]
# As the Rockbox manual has it for the players that decode H.264
H264 = ("-vf scale=320:-16,fps=25 -c:v libx264 -profile:v baseline -pix_fmt yuv420p -g 1 -crf 20 "
        "-qmin 10 -x264-params psy=0 -c:a aac -ac 2 -b:a 128k").split()


def size(width: int, height: int) -> list[str]:
    return ["-vf", f"scale={width}:{height}:flags=lanczos"]


@dataclass
class Clip:
    name: str               # on the card, in Videos/; an .mp4 would play as music
    film: str               # below FILMS
    start: float            # seconds
    length: float
    how: list[str]
    title: str
    by: str
    licence: tuple[str, str]        # in the manifest, in CREDITS.md
    what: str
    changes: str
    subtitles: str = ""


CLIPS = [
    Clip("Big Buck Bunny.avi", BUNNY, 61, 16, [*size(160, 90), *MJPEG, *STEREO],
         "Big Buck Bunny (2008)", "Blender Foundation", CC_BY, "AVI, MJPEG 160x90, MP2",
         "cut, scaled down from 1920x1080, sound mixed from six channels to two and made louder"),
    Clip("Hell's Angels.mkv", ANGELS, 6189.5, 12.1, [*size(160, 104), *MJPEG, *MONO],
         "Hell's Angels (1930)", "Howard Hughes, The Caddo Company", PD_US,
         "Matroska, MJPEG 160x104, MP2 mono",
         "cut, scaled down from 3328x2160, sound made louder"),
    Clip("Das Cabinet des Dr. Caligari.mov", CALIGARI, 746, 13.2, [*size(160, 120), *MJPEG, "-an"],
         "Das Cabinet des Dr. Caligari (1920)", "Robert Wiene, Decla-Film", PD_US,
         "QuickTime, MJPEG 160x120, a silent film without a sound track; English subtitles beside it",
         "cut, scaled down from 2880x2160; the subtitles are ours",
         "1\n00:00:00,200 --> 00:00:05,600\nStep right up! Here for the first time:\n"
         "Cesare, the somnambulist!\n"),
    Clip("Needs H.264 - Big Buck Bunny.m4v", BUNNY, 104, 10, H264,
         "Big Buck Bunny (2008)", "Blender Foundation", CC_BY, "MP4, H.264 320x176, AAC",
         "cut, scaled down from 1920x1080 and encoded again, sound mixed from six channels to two"),
]

HEAD = b"# Test music and books\n"
INTRO = b"The books are complete and unchanged.\n"
BEFORE = b"## RockGPT's model files\n"


def encode(clip: Clip, films: Path, out: Path) -> bytes:
    """The same films and ffmpeg give the same file."""
    subprocess.run(["nice", "-n", "19", "ffmpeg", "-nostdin", "-v", "error", "-threads", "4",
                    "-ss", str(clip.start), "-i", films / clip.film, "-t", str(clip.length),
                    "-map", "0:v:0", "-map", "0:a:0?", "-map_metadata", "-1", "-map_chapters", "-1",
                    *clip.how, "-threads", "1", "-fflags", "+bitexact", "-flags:v", "+bitexact",
                    "-flags:a", "+bitexact", out], check=True)
    return out.read_bytes()


def section() -> str:
    rows = "\n".join(
        f"| Videos/{c.name} | {c.title} | {c.by} | {c.licence[1]} | {c.what} | "
        f"{c.length:.0f} s from {int(c.start) // 60}:{int(c.start) % 60:02}: {c.changes} |" for c in CLIPS)
    return f"""## Videos

Short excerpts of films, changed as the last column says (`tools/test_videos.py` in Shamrock's repository). They are on the card of a player whose build has the Video Player. The H.264 clip plays only where the build decodes H.264; elsewhere the Video Player says that it can't.

| File | Film | By | Licence | Format | Excerpt and changes |
|---|---|---|---|---|---|
{rows}

The makers of the films have no part in this project and don't endorse it.

"""


def once(data: bytes, old: bytes, new: bytes) -> bytes:
    if data.count(old) != 1:
        raise SystemExit(f"CREDITS.md has {data.count(old)} of {old!r}, not one")
    return data.replace(old, new)


def main() -> None:
    if len(sys.argv) != 4:
        raise SystemExit(__doc__)
    films, old, out = map(Path, sys.argv[1:])
    new = list[tuple[Clip, str, str, bytes]]()      # the clip, path, type, data
    with tempfile.TemporaryDirectory() as folder:
        for c in CLIPS:
            new.append((c, f"Videos/{c.name}", "video", encode(c, films, Path(folder) / c.name)))
            if c.subtitles:
                name = str(Path(c.name).with_suffix(".srt"))
                new.append((c, f"Videos/{name}", "subtitles", c.subtitles.encode()))

    stamp = int(datetime(DAY.year, DAY.month, DAY.day, tzinfo=timezone.utc).timestamp())
    with tarfile.open(old) as was, tarfile.open(out, "w", format=was.format) as tar:
        def put(name: str, data: bytes | None) -> None:
            info = tarfile.TarInfo(name)
            info.mtime = stamp
            if data is None:
                info.type, info.mode = tarfile.DIRTYPE, 0o755
            else:
                info.size = len(data)
            tar.addfile(info, data and io.BytesIO(data))

        for m in was:
            data = was.extractfile(m).read() if m.isfile() else None
            if m.name == "CREDITS.md":
                data = once(data, HEAD, b"# Test music, books and videos\n")
                data = once(data, INTRO, INTRO.rstrip() + b" The videos are short excerpts.\n")
                put(m.name, once(data, BEFORE, section().encode() + BEFORE))
            elif m.name == "manifest.json":
                listed = json.loads(data)
                listed["files"] += [
                    {"path": path, "type": kind, "title": c.title, "artist": c.by,
                     "licence": c.licence[0], "excerpt_s": c.length, "bytes": len(data),
                     "sha256": hashlib.sha256(data).hexdigest()} for c, path, kind, data in new]
                by_type = Counter[str]()
                for f in listed["files"]:
                    by_type[f["type"]] += f["bytes"]
                listed |= {"bytes": by_type.total(), "bytes_by_type": dict(by_type)}
                put(m.name, json.dumps(listed, indent=1, ensure_ascii=False).encode() + b"\n")
            else:
                tar.addfile(m, data and io.BytesIO(data))
        put("card/Videos", None)
        for _, path, _, data in new:
            put(f"card/{path}", data)
    for _, path, _, data in new:
        print(f"{len(data):9} {path}")
    print(f"{out}: {out.stat().st_size} bytes, sha256 {hashlib.sha256(out.read_bytes()).hexdigest()}")


if __name__ == "__main__":
    main()
