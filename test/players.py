# SPDX-License-Identifier: GPL-2.0-or-later
"""Several emulated players in one program, for the Bluetooth tests: they share
the air. Of a dev build the log can be read and its shell typed into."""

import hashlib
import io
import os
import struct
import subprocess
import tarfile
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
PROGRAM = os.environ.get("SHAMROCK", ROOT / "build/shamrock")
PREFIX = os.environ.get("PREFIX", "arm-none-eabi-")
# The Lark players' dev block: what a dev build is told at its start, and its log
BLOCK, LOG, LOG_BYTES = 0x01143000, 0x01143200, 0x1000 - 0x200 - 0x10 - 20
CONFIG_TEXT = 0x1FC
LARK_STUB, LARK_FLASH = 0x14000, 0x15000


def package_of(build: Path, player: str, out: Path) -> Path:
    """The package Shamrock opens, of a build folder (rockbox.elf, and card/ or
    rockbox-full.tar)"""
    if out.exists() and out.stat().st_mtime > (build / "rockbox.elf").stat().st_mtime:
        return out
    image = out.with_suffix(".bin")
    subprocess.run([f"{PREFIX}objcopy", "-O", "binary", build / "rockbox.elf", image], check=True)
    flash = image.read_bytes()[LARK_FLASH - LARK_STUB:]
    image.unlink()
    part = out.with_suffix(".part")
    with tarfile.open(part, "w", format=tarfile.GNU_FORMAT) as tar:
        def add(name: str, data: bytes) -> None:
            info = tarfile.TarInfo(name)
            info.size = len(data)
            tar.addfile(info, io.BytesIO(data))
        add("MANIFEST", f"target={player}\nversion=dev\ntitle=dev\n".encode())
        add(f"flash/{LARK_FLASH:#010x}.bin", flash)
        with tarfile.open(build / "rockbox-full.tar") as card:
            for m in card:
                name = m.name.removeprefix("./")
                if m.isfile() and "/debug/" not in name:
                    f = card.extractfile(m)
                    assert f
                    add(f"card/{name}", f.read())
                elif m.isdir() and name not in ("", "."):
                    info = tarfile.TarInfo(f"card/{name}")
                    info.type = tarfile.DIRTYPE
                    tar.addfile(info)
    part.rename(out)
    return out


class Player:
    def __init__(self, all_: "Players", number: int, name: str,
                 elf: Path | None) -> None:
        self.all, self.number, self.name, self.seen = all_, number, name, 0
        self.symbols: dict[str, int] = {}
        if elf:
            nm = subprocess.run([f"{PREFIX}nm", elf], check=True, capture_output=True, text=True)
            self.symbols = {n: int(v, 16) for v, _, n in
                            (x.split() for x in nm.stdout.splitlines() if len(x.split()) == 3)}

    def __call__(self, command: str) -> str:
        self.all.command(f"player {self.number}")
        return self.all.command(command)

    def file(self, name: str) -> Path:
        return self.all.folder / f"{self.number}-{name}"

    def boot(self, **config: str) -> None:
        """The dev build's settings for this start; before the first run()"""
        text = "".join(f"{k}={v}\n" for k, v in config.items()).encode()
        assert len(text) < CONFIG_TEXT
        f = self.file("config")
        f.write_bytes(struct.pack("<I", 0x43445354) + text.ljust(CONFIG_TEXT, b"\0"))
        self(f"poke {BLOCK:#x} {f}")
        self("key usb down")        # USB power: its shell runs, and it doesn't switch off
        for name, to in (("usb_serial_send", self.file("serial")),
                         ("usb_serial_send_space", "=4096")):
            self(f"trap {self.symbols[name] & ~1:#x} {to}")

    def shell(self, line: str, seconds: float = 30) -> str:
        """What the dev shell answers; time passes meanwhile"""
        f, serial = self.file("line"), self.file("serial")
        f.write_bytes(line.encode() + b"\n")
        old = serial.stat().st_size
        self(f"poke {self.symbols['sh_rx']:#x} {f}")
        self(f"call {self.symbols['dev_serial_rx'] | 1:#x} {self.symbols['sh_rx']:#x} "
             f"{len(line) + 1}")
        for _ in range(int(seconds * 100)):
            self.all.run(10)
            reply = serial.read_bytes()[old:].decode(errors="replace")
            whole = reply[:reply.rfind("\n") + 1].splitlines()
            if any(x in ("ok", "err") or x.startswith("err ") for x in whole):
                return reply
        raise RuntimeError(f"player {self.number}: no answer to `{line}`")

    def log(self) -> list[str]:
        """The dev log's lines since the last call"""
        f = self.file("log")
        self(f"peek {LOG:#x} {0x10 + LOG_BYTES} {f}")
        raw = f.read_bytes()
        magic, total = struct.unpack_from("<II", raw)
        if magic != 0x474C5354:
            return []
        ring = raw[0x10:]
        new = min(total - self.seen, LOG_BYTES)
        start = (total - new) % LOG_BYTES
        self.seen = total
        text = (ring[start:] + ring[:start])[:new]
        return text.decode("latin-1").splitlines()

    def tap(self, x: int, y: int, ms: int = 80) -> None:
        self(f"touch 0 {x} {y} down")
        self.all.run(ms)
        self(f"touch 0 {x} {y} up")

    def press(self, key: str, ms: int = 80) -> None:
        self(f"key {key} down")
        self.all.run(ms)
        self(f"key {key} up")

    def picture(self, out: Path) -> None:
        f = self.file("fb.ppm")
        self(f"fb {f}")
        from PIL import Image
        Image.open(f).save(out)


class Players:
    """who: for each its name ("ts28"), its package or build folder, and more
    arguments for the program"""

    def __init__(self, *who: tuple[str, Path, list[str]], errors: Path | None = None) -> None:
        self.tmp = tempfile.TemporaryDirectory()
        self.folder = Path(self.tmp.name)
        args: list[str] = []
        self.player = []
        for i, (name, source, more) in enumerate(who):
            elf = None
            if source.is_dir():
                folder = source.resolve()
                kept = hashlib.sha256(str(folder).encode()).hexdigest()[:12]
                (ROOT / "build/players").mkdir(parents=True, exist_ok=True)
                elf = folder / "rockbox.elf"
                source = package_of(folder, name, ROOT / f"build/players/{kept}.tar")
            args += (["and"] if i else []) + [name, f"package={source}", *more]
            self.player.append(Player(self, i + 1, name, elf))
        self.passed = 0.0           # seconds, by the players' clocks
        self.errors = errors.open("w") if errors else None
        self.proc = subprocess.Popen([PROGRAM, *args], stdin=subprocess.PIPE,
                                     stdout=subprocess.PIPE, stderr=self.errors, text=True)
        self._answer("start")

    def _answer(self, what: str) -> str:
        assert self.proc.stdout
        line = self.proc.stdout.readline().strip()
        if not line.startswith("ok"):
            raise RuntimeError(f"{what}: {line or 'it died'}")
        return line[3:]

    def command(self, line: str) -> str:
        assert self.proc.stdin
        print(line, file=self.proc.stdin, flush=True)
        return self._answer(line)

    def run(self, ms: float) -> str:
        self.passed += ms / 1000
        return self.command(f"run {ms}")

    def pictures(self, out: Path) -> None:
        """All of them side by side"""
        from PIL import Image
        shots = []
        for p in self.player:
            f = self.folder / "side.png"
            p.picture(f)
            shots.append(Image.open(f).convert("RGB").copy())
        gap = 12
        sheet = Image.new("RGB", (sum(s.width for s in shots) + gap * (len(shots) + 1),
                                  max(s.height for s in shots) + 2 * gap), "#888")
        x = gap
        for s in shots:
            sheet.paste(s, (x, gap))
            x += s.width + gap
        sheet.save(out)

    def close(self) -> None:
        self.proc.kill()
        self.proc.wait()
        self.tmp.cleanup()
