#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Types into the shell of a Rockbox dev build, without USB: the firmware's
serial output is trapped, and a line reaches it by a call of the function that
its USB driver would call.

    test/shell.py PLAYER ELF PACKAGE.tar.xz [LINE...]

ELF is the one PACKAGE was made from, with a run config that has usb=1 (not the
Lark players: theirs is put in RAM). Needs
build/shamrock and arm-none-eabi-nm (PREFIX: another one's)."""

import os
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
BOOT_MS, REPLY_MS = 15000, 1500


def main() -> int:
    player, elf, package, *lines = sys.argv[1:]
    nm = subprocess.run([os.environ.get("PREFIX", "arm-none-eabi-") + "nm", elf], check=True,
                        capture_output=True, text=True).stdout
    at = {name: int(value, 16) for value, _, name in
          (x.split() for x in nm.splitlines() if len(x.split()) == 3)}
    with tempfile.TemporaryDirectory() as d:
        out, typed = Path(d) / "out", Path(d) / "line"
        commands = [f"trap {at['usb_serial_send'] & ~1:#x} {out}",
                    f"trap {at['usb_serial_send_space'] & ~1:#x} =4096", f"run {BOOT_MS}"]
        for n, line in enumerate(lines or ["uptime", "health", "no-such-command"]):
            file = typed.with_suffix(f".{n}")
            file.write_text(line + "\n")
            commands += [f"poke {at['sh_rx']:#x} {file}",
                         f"call {at['dev_serial_rx'] | 1:#x} {at['sh_rx']:#x} {len(line) + 1}",
                         f"run {REPLY_MS}"]
        subprocess.run([ROOT / "build/shamrock", player, f"package={package}"], check=True,
                       input="\n".join(commands) + "\n", capture_output=True, text=True)
        text = out.read_text(errors="replace") if out.exists() else ""
    print(text)
    if lines:
        return 0
    good = "health up" in text and text.count("\nok") >= 2 and "\nerr" in text
    print("ok" if good else "FAIL: not the three answers")
    return 0 if good else 1


sys.exit(main())
