# Which CPU core

The goal is about 56 M instructions/s in Safari on an iPhone 12: the YP3 at
64 MHz. The order of preference was QEMU, then an existing embeddable core,
then our own only if those measurably miss the goal or don't run there.

## Measured

2026-12-22 on a Ryzen 9 5950X shared with other jobs (load about 80). Millions
of guest instructions per second of CPU time. Three loops: CRC (tight,
arithmetic), FIR (loads and 64-bit multiplies), and calls through a table of
small functions (branchy). `test/cputest.c` runs them on our core; the others
ran the same loops on their own Cortex-M4 machine.

| Core | CRC | FIR | Branchy |
| --- | --- | --- | --- |
| QEMU 11.1.4, native, its JIT | 1880 | 897 | 222 |
| QEMU 11.1.4, native, its interpreter (TCI) | 55 | 36 | 30 |
| zmu (Rust), native | 54 | 54 | 56 |
| rsemu 0.0.4 (Rust), native | 6 | | |
| Ours, native | 261 | 316 | 204 |
| Ours, wasm in node 26 | 109 | 121 | 96 |

rsemu's figure is for 60 M steps from the start of the CRC loop. No figure
here is from the phone: nothing has run on it yet.

## What rules each out

- **QEMU's official wasm build** has only the interpreter. Natively that
  already misses the goal, and wasm does not make it faster. We did not finish
  a wasm build of it, so its real figure and its download size are not known.
- **QEMU's wasm JIT** is not in a release: an experimental fork of QEMU 8.2
  (ktock/qemu-wasm) and an unmerged patch series. We built the fork with our
  YP3 as a machine in it. In Chromium it ran CRC at 219-232 and FIR at 225 M/s
  of wall time, faster than ours, and it booted a YP3 release at the player's
  pace. The third loop crashed every time, with one instruction per
  block too: a call through a table jumps to a wrong address. Native QEMU 11
  runs that same file. The download is 14.9 MB (4.1 MB gzipped), and it was
  built with 512 MB of memory; it needs threads. Not tried in Safari, and the
  crash's cause wasn't looked for.
- **Unicorn** is QEMU's translator as a library. A browser can't run its
  native JIT, so in wasm it is the interpreter above. Not measured itself.
- **zmu**: at the goal natively, on a processor faster than the phone's, before
  wasm's cost.
- **rsemu**: about a tenth of the goal natively. Its JIT is for other CPUs.

So ours stays for now: it gets the tests right, is a hundredth of the size and
needs no threads. If the phone shows that it's too slow, the fork is the next
thing to try, starting with that crash.

## Ours

`emu/cpu.c`, `emu/decode.c` and `emu/fpu.c`: about 2,650 lines for ARMv7E-M with
its single-precision FPU, which many games are built for. shamrock.wasm, with
the YP3's hardware and the package loader, is 107 KB (43 KB gzipped). It needs
no threads.

The FPU is integer arithmetic, for the ARM's rounding, NaNs and flags on every
host. The host's own add and multiply stand in only where they give the same.

QEMU is still the reference: `test/cpu_vs_qemu.py` runs random instructions
with random registers and flags on native QEMU and on ours and compares
registers, flags and memory after each. 120,000 agree, FPU ones in every
rounding mode among them. SVC and PendSV handlers, nested and in a row, check
what exceptions do with the FPU's registers, saved at once or later. Faults put
into our core on purpose are caught. It doesn't cover faults or timing.
