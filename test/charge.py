#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""When an SL6806 player's Rockbox charges: by the battery's voltage at a start and at a
plug-in, up to the power chip's "full", never for hours on end.
usage: test/charge.py yp4|m7|d30 PACKAGE [nolimit]    nolimit: without the hours"""
import sys

import usb

ON, FULL = 4, 2     # PMU[0x17], PMU[0x30]
LIMIT_S = {"yp4": 2 * 300 * 3600 // 150, "m7": 2 * 260 * 3600 // 300, "d30": 2 * 500 * 3600 // 100}


class Player:
    def __init__(self, name, package, mv, cable=True):
        self.p = usb.Player(name, f"package={package}", "time=1766430000")
        self.volts(mv)
        self.seen = set()
        if cable:
            self.p("key usb down")

    def pmu(self, reg, value=None):
        return int(self.p(f"pmu {reg}" + ("" if value is None else f" {value}")))

    def volts(self, mv):
        self.pmu(0x2E, round((mv - 2800) / 14.173))

    def on(self):
        return bool(self.pmu(0x17) & ON)

    def watch(self, seconds, step=0.25):
        """The charger's states in that time, in order"""
        states = [self.on()]
        for _ in range(round(seconds / step)):
            self.p(f"run {step * 1000}")
            if self.on() != states[-1]:
                states.append(not states[-1])
        return states

    def cable(self, there):
        self.p(f"key usb {'down' if there else 'up'}")


def main():
    name, package = sys.argv[1:3]
    failed = []

    def check(what, got, want):
        print("ok  " if got == want else "FAIL", what, got if got == want else f"{got}, not {want}",
              flush=True)
        if got != want:
            failed.append(what)

    for mv, charges in (3900, True), (4100, True), (4146, True), (4160, False), (4203, False):
        want = [False, True] if charges else [False]
        q = Player(name, package, mv)
        check(f"start at {mv}", q.watch(40), want)
        for i in range(3):
            q.cable(False)
            check(f"  cable out {i + 1}", q.watch(5)[-1], False)
            q.cable(True)
            q.p("run 1000")
            check(f"  cable in {i + 1}", q.watch(20), want)

        q = Player(name, package, mv, cable=False)
        check(f"start at {mv}, no cable", q.watch(30), [False])
        q.cable(True)
        q.p("run 1000")
        check("  then the cable", q.watch(20), want)

    q = Player(name, package, 4203)
    q.pmu(0x17, q.pmu(0x17) | ON)
    q.p("run 8000")
    check("on at the start, a full cell", q.watch(30), [False])

    q = Player(name, package, 4100)
    q.watch(40)
    for mv in 4203, 4245:
        q.volts(mv)
        check(f"a charge goes on at {mv}", q.watch(60), [True])
    q.pmu(0x30, q.pmu(0x30) | FULL)
    check("  the chip's full ends it", q.watch(5), [True, False])
    q.volts(4100)
    check("  and it stays off with the cable in, though it falls", q.watch(300, 1), [False])
    q.cable(False)
    q.watch(5)
    q.cable(True)
    check("  out and in: charged again", q.watch(20), [False, True])

    q = Player(name, package, 4000)
    q.watch(40)
    q.volts(4259)
    check("4250 ends it", q.watch(90), [True, False])

    if "nolimit" not in sys.argv:
        q = Player(name, package, 4000)
        q.watch(40)
        q.p(f"run {(LIMIT_S[name] - 120) * 1000}")
        check(f"still on 2 min before {LIMIT_S[name]} s", q.on(), True)
        q.p("run 240000")
        check("  off 2 min after", q.on(), False)
        check("  and stays", q.watch(600, 5), [False])
    print("failed:", ", ".join(failed) if failed else "nothing")
    return bool(failed)


sys.exit(main())
