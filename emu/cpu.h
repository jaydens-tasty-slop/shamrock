/* SPDX-License-Identifier: GPL-2.0-or-later */
/* A CPU core running a struct machine. */
#ifndef SHAMROCK_CPU_H
#define SHAMROCK_CPU_H
#include "machine.h"

struct cpu;
struct cpu *cpu_new(struct machine *m);
void cpu_free(struct cpu *c);
/* Starts over from the machine's entry state. */
void cpu_reset(struct cpu *c);
/* Runs until guest time `until` (ns), or until the machine stops. */
void cpu_run(struct cpu *c, uint64_t until);
/* Calls the guest's `function` as an interrupt would, as soon as nothing
 * masks interrupts. */
void cpu_interrupt(struct cpu *c, uint32_t function, uint32_t r0, uint32_t r1);
/* Totals since the start: instructions, and time asleep in WFI (ns). */
uint64_t cpu_instructions(const struct cpu *c);
uint64_t cpu_idle(const struct cpu *c);
/* Registers r0-r15 and xPSR, for a crash report. */
void cpu_registers(const struct cpu *c, uint32_t r[17]);

/* ---- for a debugger (gdb.c) ---- */
/* Why cpu_run() came back early. Nothing halts without cpu_debug(c, true). */
enum cpu_halt { HALT_NONE, HALT_BREAK, HALT_WATCH, HALT_STEP, HALT_FAULT };
struct cpu_watch { uint32_t addr, size; bool read, write; };
/* Off: breakpoints and watchpoints go. */
void cpu_debug(struct cpu *c, bool on);
/* The halt cpu_run() came back with, before an instruction that hits a
 * breakpoint, touches what is watched or faulted; hit (NULL: not wanted): the
 * watchpoint, its addr the one touched. */
enum cpu_halt cpu_halted(const struct cpu *c, struct cpu_watch *hit);
/* The next cpu_run() does one instruction; interrupts wait. */
void cpu_step(struct cpu *c);
/* false: no room, or no memory there. A breakpoint changes no memory. */
bool cpu_break(struct cpu *c, uint32_t addr, bool on);
bool cpu_watch(struct cpu *c, struct cpu_watch w, bool on);
enum cpu_register { REG_SP = 13, REG_LR, REG_PC, REG_XPSR, REG_MSP, REG_PSP,
                    REG_PRIMASK, REG_BASEPRI, REG_FAULTMASK, REG_CONTROL,
                    REG_S0, REG_FPSCR = REG_S0 + 32, CPU_REGISTERS };
uint32_t cpu_get(struct cpu *c, enum cpu_register n);
void cpu_set(struct cpu *c, enum cpu_register n, uint32_t v);
/* n bytes of anything the guest could read or write, device registers too
 * (with what that does to them). false: nothing is there. */
bool cpu_read(struct cpu *c, uint32_t addr, uint8_t *to, uint32_t n);
bool cpu_write(struct cpu *c, uint32_t addr, const uint8_t *from, uint32_t n);
#endif
