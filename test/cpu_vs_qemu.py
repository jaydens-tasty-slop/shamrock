#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Runs random instructions, with random registers and flags, on QEMU's
Cortex-M4 and on our core (build/cputest), and compares the registers, flags
and memory after each one.

    test/cpu_vs_qemu.py [--seed N] [--count PER_FORM] [--gcc PREFIX]

Needs arm-none-eabi-gcc and qemu-system-arm."""

import argparse
import random
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
EDGES = [0, 1, 0xFFFFFFFF, 0x7FFFFFFF, 0x80000000, 0xFF, 0x8000, 0x7FFF, 0xFFFF0000,
         0x80008000, 0x7FFF7FFF, 0x00FF00FF, 31, 32, 33, 0x80808080]
CONDS = "eq ne cs cc mi pl vs vc hi ls ge lt gt le".split()
LOW = [f"r{i}" for i in range(8)]
REGS = [f"r{i}" for i in range(9)]          # r9 the buffer, r10 an index
MODIFIED = [0, 1, 0xAB, 0xAB00AB, 0xAB00AB00, 0xABABABAB, 0xFF000000, 0x3FC00, 0x80000000, 0x1FE]


def forms(r: random.Random) -> list[list[str]]:
    """One random instance of every form; an instance is a list of lines"""
    reg, low = lambda: r.choice(REGS), lambda: r.choice(LOW)
    pair = lambda: r.sample(REGS, 2)
    sh = lambda: r.choice([f"lsl #{r.randint(1, 31)}", f"lsr #{r.randint(1, 32)}",
                           f"asr #{r.randint(1, 32)}", f"ror #{r.randint(1, 31)}", "rrx"])
    imm = lambda: "#" + hex(r.choice(MODIFIED))
    out = []
    add = lambda *lines: out.append(list(lines))
    for op in "and bic orr orn eor add adc sbc sub rsb".split():
        for s in ("", "s"):
            add(f"{op}{s}.w {reg()}, {reg()}, {imm()}")
            add(f"{op}{s}.w {reg()}, {reg()}, {reg()}")
            add(f"{op}{s}.w {reg()}, {reg()}, {reg()}, {sh()}")
    for op in "tst teq cmp cmn".split():
        add(f"{op}.w {reg()}, {imm()}")
        add(f"{op}.w {reg()}, {reg()}")
        add(f"{op}.w {reg()}, {reg()}, {sh()}")
    for op in ("mov", "mvn", "movs", "mvns"):
        add(f"{op}.w {reg()}, {imm()}")
        add(f"{op}.w {reg()}, {reg()}")
        add(f"mvn.w {reg()}, {reg()}, {sh()}")
    for op in "lsl lsr asr ror".split():
        for s in ("", "s"):
            add(f"{op}{s}.w {reg()}, {reg()}, {reg()}")
            add(f"{op}{s}.w {reg()}, {reg()}, #{r.randint(1, 31)}")
    add(f"rrxs {reg()}, {reg()}")
    # 16-bit
    for op in "ands eors adcs sbcs orrs bics mvns lsls lsrs asrs rors tst cmp cmn".split():
        add(f"{op}.n {low()}, {low()}")
    a, b = low(), low()
    add(f"muls.n {a}, {b}, {a}")
    add(f"negs.n {low()}, {low()}")
    for op in ("lsls", "lsrs", "asrs"):
        add(f"{op}.n {low()}, {low()}, #{r.randint(1, 31)}")
    add(f"lsrs.n {low()}, {low()}, #32")
    add(f"movs.n {low()}, {low()}")
    for op in ("adds", "subs"):
        add(f"{op}.n {low()}, {low()}, {low()}")
        add(f"{op}.n {low()}, {low()}, #{r.randint(0, 7)}")
        add(f"{op}.n {low()}, #{r.randint(8, 255)}")
    add(f"movs.n {low()}, #{r.randint(0, 255)}")
    add(f"cmp.n {low()}, #{r.randint(0, 255)}")
    add(f"add.n {reg()}, r8")
    add(f"mov.n {reg()}, r8")
    add(f"cmp.n {low()}, r8")
    # wide immediates, bit fields, extends
    add(f"addw {reg()}, {reg()}, #{r.randint(0, 4095)}")
    add(f"subw {reg()}, {reg()}, #{r.randint(0, 4095)}")
    add(f"movw {reg()}, #{r.randint(0, 65535)}")
    add(f"movt {reg()}, #{r.randint(0, 65535)}")
    add(f"adr.w {reg()}, .")
    for op in ("ubfx", "sbfx", "bfi"):
        lsb = r.randint(0, 31)
        add(f"{op} {reg()}, {reg()}, #{lsb}, #{r.randint(1, 32 - lsb)}")
    lsb = r.randint(0, 31)
    add(f"bfc {reg()}, #{lsb}, #{r.randint(1, 32 - lsb)}")
    for op in "sxtb sxth uxtb uxth".split():
        add(f"{op}.n {low()}, {low()}")
    for op in "sxtb sxth uxtb uxth sxtb16 uxtb16".split():
        add(f"{op}.w {reg()}, {reg()}, ror #{r.choice([8, 16, 24])}")
        base = op.replace("xtb16", "xtab16") if "16" in op else op.replace("xt", "xta")
        add(f"{base} {reg()}, {reg()}, {reg()}, ror #{r.choice([8, 16, 24])}")
        add(f"{base} {reg()}, {reg()}, {reg()}")
    for op in "clz rbit rev.w rev16.w revsh.w".split():
        add(f"{op} {reg()}, {reg()}")
    for op in ("rev", "rev16", "revsh"):
        add(f"{op}.n {low()}, {low()}")
    # multiplies
    add(f"mul.w {reg()}, {reg()}, {reg()}")
    for op in "mla mls smlabb smlabt smlatb smlatt smlawb smlawt smlad smladx smlsd smlsdx " \
              "smmla smmlar smmls smmlsr usada8".split():
        add(f"{op} {reg()}, {reg()}, {reg()}, {reg()}")
    for op in "smulbb smulbt smultb smultt smulwb smulwt smuad smuadx smusd smusdx smmul " \
              "smmulr usad8 sdiv udiv".split():
        add(f"{op} {reg()}, {reg()}, {reg()}")
    for op in "smull umull smlal umlal umaal smlalbb smlalbt smlaltb smlaltt smlald smlaldx " \
              "smlsld smlsldx".split():
        lo, hi = pair()
        add(f"{op} {lo}, {hi}, {reg()}, {reg()}")
    # saturation and the parallel ops
    for op in "qadd qsub qdadd qdsub sel".split():
        add(f"{op} {reg()}, {reg()}, {reg()}")
    for prefix in "s q sh u uq uh".split():
        for op in "add16 asx sax sub16 add8 sub8".split():
            add(f"{prefix}{op} {reg()}, {reg()}, {reg()}")
    for op, least in (("ssat", 1), ("usat", 0)):
        top = 32 if op == "ssat" else 31
        add(f"{op} {reg()}, #{r.randint(least, top)}, {reg()}")
        add(f"{op} {reg()}, #{r.randint(least, top)}, {reg()}, lsl #{r.randint(1, 31)}")
        add(f"{op} {reg()}, #{r.randint(least, top)}, {reg()}, asr #{r.randint(1, 31)}")
        add(f"{op}16 {reg()}, #{r.randint(least, 15 + least)}, {reg()}")
    add(f"pkhbt {reg()}, {reg()}, {reg()}, lsl #{r.randint(1, 31)}")
    add(f"pkhbt {reg()}, {reg()}, {reg()}")
    add(f"pkhtb {reg()}, {reg()}, {reg()}, asr #{r.randint(1, 32)}")
    # memory: r9 points into a buffer, r10 is 0-15
    for op in "ldr ldrh ldrb ldrsh ldrsb str strh strb".split():
        add(f"{op}.w {reg()}, [r9, #{r.randint(0, 99)}]")
        add(f"{op}.w {reg()}, [r9, #-{r.randint(1, 99)}]")
        add(f"{op}.w {reg()}, [r9, r10, lsl #{r.randint(0, 3)}]")
        add(f"{op}.w {reg()}, [r9, #{r.randint(-99, 99)}]!")
        add(f"{op}.w {reg()}, [r9], #{r.randint(-99, 99)}")
        size = 4 if op in ("ldr", "str") else 2 if "h" in op else 1
        x = low()
        if "s" not in op[2:4] or op.startswith("st"):
            add(f"mov {x}, r9", f"{op}.n {low()}, [{x}, #{r.randint(0, 31) * size}]")
        y = r.choice([q for q in LOW if q != x])
        add(f"mov {x}, r9", f"mov {y}, r10", f"{op}.n {low()}, [{x}, {y}]")
    a, b = pair()
    for op in ("ldrd", "strd"):
        add(f"{op} {a}, {b}, [r9, #{r.randint(-20, 20) * 4}]")
        add(f"{op} {a}, {b}, [r9, #{r.randint(1, 20) * 4}]!")
        add(f"{op} {a}, {b}, [r9], #{r.randint(1, 20) * 4}")
    many = lambda regs: "{" + ", ".join(sorted(r.sample(regs, r.randint(2, 7)))) + "}"
    for op in "ldmia ldmdb stmia stmdb".split():
        add(f"{op}.w r9, {many(REGS)}")
        add(f"{op}.w r9!, {many(REGS)}")
    add("mov r7, r9", f"ldmia.n r7!, {many(LOW[:7])}")
    add("mov r7, r9", f"stmia.n r7!, {many(LOW[:7])}")
    regs = many(LOW)
    add(f"push {regs}", f"pop {many(LOW[:0] + LOW) if False else regs}")
    a, b, d = r.sample(REGS, 3)
    add(f"ldrex {a}, [r9, #8]", f"strex {b}, {d}, [r9, #8]")
    add(f"ldrexb {a}, [r9]", f"strexb {b}, {d}, [r9]")
    # flags and IT blocks
    add(f"mrs {reg()}, apsr")
    add(f"msr apsr_nzcvqg, {reg()}")
    add(f"msr apsr_nzcvq, {reg()}")
    for _ in range(12):
        c = r.randrange(14)
        n = r.randint(1, 4)
        block, name = [], "it"
        for i in range(n):
            other = i and r.random() < .5
            if i:
                name += "e" if other else "t"
            cc = CONDS[c ^ 1 if other else c]
            block.append(r.choice([
                f"add{cc}.n {low()}, {low()}, #{r.randint(0, 7)}",
                f"mov{cc}.w {reg()}, {imm()}",
                f"adc{cc}.n {low()}, {low()}",
                f"lsl{cc}.n {low()}, {low()}, #{r.randint(1, 31)}",
                f"cmp{cc}.n {low()}, #{r.randint(0, 255)}",
                f"ldr{cc}.w {reg()}, [r9, #{r.randint(0, 25) * 4}]",
                f"str{cc}.w {reg()}, [r9, #{r.randint(0, 25) * 4}]",
                f"rsbs{cc}.w {reg()}, {reg()}, #0"]))
        add(f"{name} {CONDS[c]}", *block)
    for c in CONDS:
        add(f"b{c}.n 1f", f"mov.w {reg()}, #1", "1:", "nop")
        add(f"b{c}.w 1f", f"mov.w {reg()}, #1", "1:", "nop")
    add(f"cbz {low()}, 1f", f"mov.w {reg()}, #1", "1:", "nop")
    add(f"cbnz {low()}, 1f", f"mov.w {reg()}, #1", "1:", "nop")
    add("and r10, r10, #3", "tbb [pc, r10]", "1: .byte 2, 3, 4, 5", "adds.n r0, #1",
        "adds.n r1, #1", "adds.n r2, #1", "nop")
    add("and r10, r10, #3", "tbh [pc, r10, lsl #1]", "1: .hword 4, 5, 6, 7", "adds.n r0, #1",
        "adds.n r1, #1", "adds.n r2, #1", "nop")
    return out


HEAD = """
.syntax unified
.cpu cortex-m4
.thumb
.section .vec, "a"
.word 0x20010000, start + 1
.text
.thumb_func
start:
  ldr r0, =buffer
  ldr r1, =0x9e3779b9
  movs r2, #0
1: str r1, [r0, r2]
  add r1, r1, r1, lsl #5
  eor r1, r1, r1, lsr #7
  adds r2, #4
  cmp r2, #512
  bne 1b
  ldr r0, =tests
  ldr r1, =hash
  movs r2, #0
  str r2, [r1]
  bx r0
.ltorg
@ r0-r12 pushed below the caller's: folds them and the buffer, prints the hash
.thumb_func
check:
  push {r0-r10}
  mrs r11, apsr
  push {r11, lr}
  ldr r0, =hash
  ldr r1, [r0]
  mov r2, sp
  movs r3, #12
1: ldr r4, [r2], #4
  eors r1, r4
  ror r1, r1, #5
  add r1, r1, r1, lsl #3
  cmp r3, #12
  it eq
  addeq r2, r2, #4
  subs r3, #1
  bne 1b
  ldr r2, =buffer
  movs r3, #128
1: ldr r4, [r2], #4
  eors r1, r4
  ror r1, r1, #5
  add r1, r1, r1, lsl #3
  subs r3, #1
  bne 1b
  str r1, [r0]
  ldr r5, =0x40004000
  movs r3, #8
1: ror r1, r1, #28
  and r4, r1, #15
  cmp r4, #10
  ite lt
  addlt r4, r4, #48
  addge r4, r4, #87
  str r4, [r5]
2: ldr r4, [r5, #4]
  lsls r4, #31
  bmi 2b
  subs r3, #1
  bne 1b
  movs r4, #10
  str r4, [r5]
2: ldr r4, [r5, #4]
  lsls r4, #31
  bmi 2b
  pop {r11, lr}
  add sp, #44
  bx lr
.ltorg
.bss
.balign 8
hash: .space 8
buffer: .space 512
.text
.balign 4
.thumb_func
tests:
  ldr r0, =0x40004008
  movs r1, #1
  str r1, [r0]
  b.w 9f
.ltorg
9:
"""


def program(seed: int, count: int) -> tuple[str, list[str]]:
    r = random.Random(seed)
    text, names = [HEAD], []
    value = lambda: r.choice(EDGES) if r.random() < .4 else r.getrandbits(32)
    for _ in range(count):
        for lines in forms(r):
            regs = [value() for _ in range(9)]
            flags = r.getrandbits(5) << 27 | r.getrandbits(4) << 16
            data = ", ".join(map(hex, [*regs, 0, r.randrange(16), flags]))
            text.append("  ldr r12, =1f\n  b.w 2f\n.balign 4\n1: .word " + data.replace(", 0x0, ", ", ", 0) +
                        "\n.ltorg\n2:  ldr r11, [r12, #44]\n  msr apsr_nzcvqg, r11\n"
                        "  ldmia r12, {r0-r10}\n  ldr r9, =buffer + 256\n  mov r11, #0\n"
                        "  b.w 3f\n.ltorg\n.balign 4\n3:")
            text.extend("  " + line for line in lines)
            text.append("  bl check")
            names.append("; ".join(lines) + "   " + " ".join(f"{v:08x}" for v in regs) +
                         f" flags {flags:08x}")
    text.append("  ldr r0, =0x40004000\n  movs r1, #4\n  str r1, [r0]\n  b .\n.ltorg\n")
    return "\n".join(text), names


def main() -> int:
    p = argparse.ArgumentParser(description=__doc__,
                                formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--seed", type=int, default=1)
    p.add_argument("--count", type=int, default=20)
    p.add_argument("--gcc", default="arm-none-eabi-")
    p.add_argument("--qemu", default="qemu-system-arm")
    args = p.parse_args()
    source, names = program(args.seed, args.count)
    with tempfile.TemporaryDirectory() as d:
        s, elf, binary = Path(d, "t.s"), Path(d, "t.elf"), Path(d, "t.bin")
        ld = Path(d, "t.ld")
        s.write_text(source)
        ld.write_text("SECTIONS { . = 0; .text : { *(.vec) *(.text) } "
                      ". = 0x20000000; .bss (NOLOAD) : { *(.bss) } }")
        subprocess.run([args.gcc + "gcc", "-nostdlib", "-mcpu=cortex-m4", "-mthumb", "-T", ld,
                        s, "-o", elf], check=True)
        subprocess.run([args.gcc + "objcopy", "-O", "binary", elf, binary], check=True)
        ours = subprocess.run([ROOT / "build/cputest", binary], capture_output=True, text=True)
        q = subprocess.Popen([args.qemu, "-M", "mps2-an386", "-kernel", elf, "-nographic",
                              "-monitor", "none", "-serial", "stdio"], stdin=subprocess.DEVNULL,
                             stdout=subprocess.PIPE)
        assert q.stdout
        theirs = b""
        while b"\4" not in theirs:
            piece = q.stdout.read1(65536)
            if not piece:
                break
            theirs += piece
        q.kill()
        q.wait()
    a, b = ours.stdout.split(), theirs.decode().rstrip("\4").split()
    if len(b) != len(names):
        print(f"QEMU stopped after {len(b)} of {len(names)}: {names[len(b)]}")
        return 1
    # the hash carries over, so only the first difference means anything
    for i, name in enumerate(names):
        if i >= len(a) or a[i] != b[i]:
            print(f"differs at {i} of {len(names)}: {name}\n{ours.stderr}")
            return 1
    print(f"{len(names)} instructions, all as in QEMU")
    return 0


if __name__ == "__main__":
    sys.exit(main())
