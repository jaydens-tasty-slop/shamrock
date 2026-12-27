#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""A player as this PC's USB device, over USB/IP and without the kernel: it is
asked what it is, its disk is read, written and ejected, and pulled out in the
middle of a write. At the end a build that knows the request to restart in
download mode gets it.
usage: test/usb.py PLAYER PACKAGE [key=value ...]   (for the program; usb=full:
a port without high speed)"""
import os
import random
import socket
import struct
import subprocess
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
STALL = -32


class Player:
    def __init__(self, *args):
        with socket.socket() as s:
            s.bind(("127.0.0.1", 0))
            self.port = s.getsockname()[1]
        self.p = subprocess.Popen([f"{ROOT}/build/shamrock", *args, f"usbip={self.port}"],
                                  stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True)
        self.answer()

    def answer(self):
        line = self.p.stdout.readline().strip()
        assert line.startswith("ok"), line or "it died"
        return line[3:]

    def __call__(self, line):
        print(line, file=self.p.stdin, flush=True)
        return self.answer()

    def usb(self, state, ms=20000):
        """Lets time pass until the PC's end of the cable is at STATE"""
        for _ in range(0, ms, 50):
            if self("usb") == state:
                return
            self("run 50")
        raise AssertionError(f"USB: {self('usb')}, not {state}")


class Gone(Exception):
    """The connection ended: the player was unplugged"""


class Device:
    """The attached player"""

    def __init__(self, player):
        self.player, self.id, self.tag = player, 0, 0
        self.s = socket.create_connection(("127.0.0.1", player.port))
        self.s.sendall(struct.pack(">HHI32s", 0x111, 0x8003, 0, b"1-1"))
        head = self.read(8)
        assert head == struct.pack(">HHI", 0x111, 3, 0), head
        self.high = struct.unpack_from(">I", self.read(312), 296)[0] == 3

    def read(self, n):
        data = b""
        self.s.setblocking(False)
        for _ in range(100000):
            try:
                more = self.s.recv(n - len(data))
            except BlockingIOError:
                self.player("run 20 usb")
                continue
            except ConnectionResetError:
                more = b""
            if not more:
                raise Gone
            data += more
            if len(data) == n:
                return data
        raise AssertionError("no answer from the player")

    def submit(self, ep, data, setup=bytes(8)):
        """DATA: bytes to send, or how many to get."""
        self.id += 1
        inward = isinstance(data, int)
        self.s.setblocking(True)
        self.s.sendall(struct.pack(">10I8s", 1, self.id, 0x10001, inward, ep, 0,
                                   data if inward else len(data), 0, 0, 0, setup)
                       + (b"" if inward else data))
        return self.id

    def transfer(self, ep, data, setup=bytes(8)):
        wanted = self.submit(ep, data, setup)
        head = self.read(48)
        command, got, _, _, _, status, length = struct.unpack(">4I3i", head[:28])
        assert (command, got) == (3, wanted), head
        return status, self.read(length) if isinstance(data, int) and length else b""

    def control(self, kind, request, value, index, data=0):
        n = data if isinstance(data, int) else len(data)
        inward = data if kind & 0x80 else (b"" if data == 0 else data)
        return self.transfer(0, inward, struct.pack("<BBHHH", kind, request, value, index, n))

    def scsi(self, command, data=0):
        """STATUS and what came, by the bulk-only transport"""
        self.tag += 1
        inward = isinstance(data, int)
        n = data if inward else len(data)
        status, _ = self.transfer(1, struct.pack("<4sIIBBB16s", b"USBC", self.tag, n, 0x80 * inward,
                                                 0, len(command), command))
        assert status == 0, status
        got = b""
        if n:
            status, got = self.transfer(1, data)
            if status == STALL:
                assert self.control(2, 1, 0, 0x81 if inward else 1)[0] == 0
        status, csw = self.transfer(1, 13)
        if status == STALL:
            assert self.control(2, 1, 0, 0x81)[0] == 0
            status, csw = self.transfer(1, 13)
        sign, tag, _, result = struct.unpack("<4sIIB", csw)
        assert (sign, tag) == (b"USBS", self.tag), csw
        return result, got

    def sectors(self, lba, data):
        """DATA: bytes for them, or how many to read"""
        inward = isinstance(data, int)
        n = data if inward else len(data) // 512
        command = struct.pack(">BBIBHB", 0x28 if inward else 0x2a, 0, lba, 0, n, 0)
        result, got = self.scsi(command, n * 512 if inward else data)
        assert result == 0, f"sector {lba}: {result}"
        return got


def text(d, index):
    status, s = d.control(0x80, 6, 0x300 | index, 0x409, 255)
    assert status == 0, (index, status)
    return s[2:].decode("utf-16le")


def packet_sizes(d, device, config):
    """The bus's speed, and that the descriptors are those of it"""
    sizes, at = {}, 0
    while at < len(config):
        if config[at + 1] == 5:
            kind, sizes[config[at + 2]] = struct.unpack_from("<BH", config, at + 3)
            if kind & 3 == 2:
                assert sizes[config[at + 2]] == (512 if d.high else 64), sizes
        at += config[at]
    if d.high:                          # what it would be at full speed
        assert device[7] == 64, device
        status, other = d.control(0x80, 6, 0x600, 0, 10)
        assert status == 0 and len(other) == 10, (status, other)
        status, other = d.control(0x80, 6, 0x700, 0, 255)
        assert status == 0 and other[1] == 7, (status, other)
    print("high" if d.high else "full", "speed, packets of",
          ", ".join(f"{size} (endpoint {ep:02x})" for ep, size in sizes.items()))


def main():
    player, package, *more = sys.argv[1:]
    with tempfile.TemporaryDirectory() as tmp:
        p = Player(player, f"package={package}", *more)
        p("run 6000")
        assert p("usb") == "not connected"
        p("key usb down")
        p.usb("ready")
        with socket.create_connection(("127.0.0.1", p.port)) as s:
            s.sendall(struct.pack(">HHI", 0x111, 0x8005, 0))
            p("run 1")
            found = s.recv(4096)
        vendor, product = struct.unpack(">HH", found[12 + 300:12 + 304])
        print(f"{vendor:04x}:{product:04x}, {found[12 + 311]} interfaces")

        d = Device(p)
        status, device = d.control(0x80, 6, 0x100, 0, 18)
        assert status == 0 and len(device) == 18, (status, device)
        print("strings:", *(repr(text(d, device[i])) for i in (14, 15, 16)))
        assert text(d, device[16]) == f"SHAMROCK-{player}"
        assert d.control(0x80, 6, 0x3f0, 0x409, 255)[0] == STALL, "a string that isn't there"
        config = d.control(0x80, 6, 0x200, 0, 255)[1]
        assert len(config) == struct.unpack_from("<H", config, 2)[0], config
        packet_sizes(d, device, config)
        assert d.control(0, 9, config[5], 0)[0] == 0
        for _ in range(400):            # the player goes to its USB screen first
            if d.scsi(bytes(6))[0] == 0:
                break
            d.scsi(bytes([3, 0, 0, 0, 18, 0]), 18)
            p("run 50")
        print("inquiry:", d.scsi(bytes([0x12, 0, 0, 0, 36, 0]), 36)[1][8:])
        last, size = struct.unpack(">II", d.scsi(bytes([0x25]) + bytes(9), 8)[1])
        print(f"{last + 1} sectors of {size}")

        p(f"card {tmp}/before.img")
        with open(f"{tmp}/before.img", "rb") as f:
            card = f.read()
        assert len(card) == (last + 1) * size
        for lba, n in (0, 1), (2, 7), (32, 64), (last - 127, 128):
            assert d.sectors(lba, n) == card[lba * 512:(lba + n) * 512], (lba, n)
        at = float(p("run 0").split()[0])
        for lba in range(0, 2048, 128):
            assert d.sectors(lba, 128) == card[lba * 512:(lba + 128) * 512], lba
        now = float(p("run 0").split()[0])
        print(f"reading: {1024 * 1000 / (now - at):.0f} KB/s")
        data = random.Random(1).randbytes(128 * 512)
        at = now
        much = 32768 if d.high else 2048    # high speed: enough to meet a wrong receive count (emu/musb.c)
        for lba in range(last + 1 - much, last, 128):
            d.sectors(lba, data)
        now = float(p("run 0").split()[0])
        print(f"writing: {much / 2 * 1000 / (now - at):.0f} KB/s")
        p(f"card {tmp}/after.img")
        with open(f"{tmp}/after.img", "rb") as f:
            assert f.read() == card[:-much * 512] + data * (much // 128)

        # pulled out in the middle of a write, and in again
        d.submit(1, struct.pack("<4sIIBBB16s", b"USBC", 99, 65536, 0, 0, 10,
                                struct.pack(">BBIBHB", 0x2a, 0, last - 127, 0, 128, 0)))
        d.submit(1, data[::-1])
        p("run 20")
        p("key usb up")
        try:
            while True:
                d.read(1)
        except Gone:
            print("unplugged in a write")
        assert p("usb") == "not connected"
        assert p("run 5000").endswith("running")
        p("key usb down")
        p.usb("ready")
        d = Device(p)
        assert d.control(0, 9, 1, 0)[0] == 0
        for _ in range(400):
            if d.scsi(bytes(6))[0] == 0:
                break
            d.scsi(bytes([3, 0, 0, 0, 18, 0]), 18)
            p("run 50")
        assert d.sectors(0, 1) == card[:512]
        assert d.scsi(bytes([0x1b, 0, 0, 0, 2, 0]))[0] == 0, "eject"
        p("run 3000")
        p(f"fb {tmp}/fb.ppm")
        print("after the eject:", p("usb"), "-", p("run 1"))
        if d.control(0x40, 0x52, 0x5242, 0x5243)[0] == 0:
            assert p("run 3000").endswith("download mode"), "asked for download mode"
            print("asked for download mode: there")
        p.p.stdin.close()
        assert p.p.wait() == 0
    print("ok")


if __name__ == "__main__":
    main()
