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
#endif
