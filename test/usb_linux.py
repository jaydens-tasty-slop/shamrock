#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""A player as a USB device of Linux, attached by its own USB/IP driver and used
with its own disk driver and file system. Linux is this PC's kernel image and
modules in a virtual machine: no root, and nothing is loaded on the PC itself.
Needs qemu-system-x86_64, cpio, a static libc and read access to the kernel.
usage: test/usb_linux.py PLAYER PACKAGE [key=value ...]   (for the program)"""
import os
import select
import shutil
import subprocess
import sys
import tempfile
import time

from usb import ROOT, Player

MODULES = ["virtio_net", "usb-storage", "cdc-acm", "vhci-hcd", "vfat", "nls_iso8859-1"]
LIMIT_S = 90


def guest(folder, port):
    """The kernel and the machine's memory disk"""
    release = os.uname().release
    kernel = f"/usr/lib/modules/{release}/vmlinuz"
    root = f"{folder}/root"
    os.makedirs(f"{root}/modules")
    order = []
    for name in MODULES:
        lines = subprocess.run(["modprobe", "--show-depends", "-S", release, name],
                               check=True, capture_output=True, text=True).stdout
        for path in [x.split()[1] for x in lines.splitlines() if x.startswith("insmod")]:
            inside = f"/modules/{os.path.basename(path)}"
            if inside not in order:
                order.append(inside)
                shutil.copy(path, root + inside)
    with open(f"{root}/modules/order", "w") as f:
        f.write("\n".join(order) + "\n")
    with open(f"{root}/port", "w") as f:
        f.write(str(port))
    subprocess.run(["cc", "-O1", "-Wall", "-static", "-o", f"{root}/init",
                    f"{ROOT}/test/usb_linux.c"], check=True)
    names = subprocess.run(["find", "."], cwd=root, check=True, capture_output=True).stdout
    with open(f"{folder}/initrd", "wb") as f:
        subprocess.run(["cpio", "-o", "-H", "newc", "--quiet"], cwd=root, input=names,
                       stdout=f, check=True)
    return subprocess.Popen(
        ["qemu-system-x86_64", "-accel", "kvm", "-accel", "tcg", "-m", "512", "-nodefaults",
         "-no-user-config", "-display", "none", "-serial", "stdio", "-no-reboot",
         "-kernel", kernel, "-initrd", f"{folder}/initrd",
         "-append", "console=ttyS0 loglevel=6 net.ifnames=0 panic=-1",
         "-netdev", "user,id=n", "-device", "virtio-net-pci,netdev=n"],
        stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)


def main():
    player = Player(*sys.argv[1:2], f"package={sys.argv[2]}", *sys.argv[3:])
    player("run 6000")
    player("key usb down")
    player.usb("ready")
    with tempfile.TemporaryDirectory() as folder:
        vm = guest(folder, player.port)
        said, start = b"", time.monotonic()
        began = float(player("run 0").split()[0])
        try:
            while vm.poll() is None and time.monotonic() - start < LIMIT_S:
                if select.select([vm.stdout], [], [], 0)[0]:
                    said += os.read(vm.stdout.fileno(), 65536)
                passed = float(player("run 5 usb").split()[0]) - began
                # at the player's own pace: Linux's clock is a real one
                time.sleep(max(0, passed / 1000 - (time.monotonic() - start)))
        finally:
            vm.kill()
            said += vm.stdout.read()
        text = said.decode(errors="replace")
        lines = [x[x.index("GUEST ") + 6:].strip() for x in text.splitlines() if "GUEST " in x]
        print("\n".join(lines))
        if not lines or lines[-1] != "done":
            sys.exit(text[-3000:])
        player("key usb up")
        player("run 3000")
        player(f"card {folder}/card.img")
        written = subprocess.run(["mtype", "-i", f"{folder}/card.img", "::/linux.txt"],
                                 env=os.environ | {"MTOOLS_SKIP_CHECK": "1"}, check=True,
                                 capture_output=True, text=True).stdout
        assert written == "written by Linux\n", written
        check = subprocess.run(["fsck.fat", "-n", f"{folder}/card.img"],
                               capture_output=True, text=True)
        assert check.returncode == 0, check.stdout
    print("ok")


main()
