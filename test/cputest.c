/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The CPU core alone, in the memory map of QEMU's mps2-an386 as far as the
 * tests use it: code at 0, RAM at 0x20000000, a serial port at 0x40004000.
 * Runs a binary until it writes 4 (end of transmission), and prints what it
 * sent on stdout, times and speed on stderr. */
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "cpu.h"

static struct machine m;
static struct cpu *cpu;

static double host(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec + t.tv_nsec / 1e9;
}

static uint32_t io_read(struct machine *mm, uint32_t a, unsigned size)
{
    (void)mm; (void)a; (void)size;
    return 0;
}

static void io_write(struct machine *mm, uint32_t a, uint32_t v, unsigned size)
{
    static double last;
    static uint64_t counted;
    (void)size;
    if (a != 0x40004000)
        return;
    if (v == 4) {
        mm->stop = STOP_POWER_OFF;
        return;
    }
    putchar((int)v);
    if (v == '\n') {
        double t = host();
        if (last && cpu_instructions(cpu) - counted > 1000000)
            fprintf(stderr, "%.3f s\n", t - last);
        last = t;
        counted = cpu_instructions(cpu);
    }
}

static void run_events(struct machine *mm) { mm->next_event = NEVER; }

void machine_log(struct machine *mm, const char *fmt, ...)
{
    va_list v;
    (void)mm;
    va_start(v, fmt);
    vfprintf(stderr, fmt, v);
    va_end(v);
    fputc('\n', stderr);
}

int main(int argc, char **argv)
{
    FILE *f = argc > 1 ? fopen(argv[1], "rb") : NULL;
    if (!f)
        return 2;
    m.flash = calloc(1, m.flash_size = 1u << 22);
    m.ram = calloc(1, m.ram_size = 1u << 20);
    m.ram_base = 0x20000000;
    if (!fread(m.flash, 1, m.flash_size, f))
        return 2;
    memcpy(&m.sp, m.flash, 4);
    memcpy(&m.entry, m.flash + 4, 4);
    m.irqs = 32;
    m.cpuid = 0x410fc241;
    m.systick_ref_hz = 1000000;
    m.cpu_hz = 100000000;
    m.io_base = 0x40000000;
    m.io_size = 0x10000;
    m.next_event = NEVER;
    m.io_read = io_read;
    m.io_write = io_write;
    m.run_events = run_events;
    cpu = cpu_new(&m);
    double begin = host();
    while (!m.stop && m.now < 60000000000ull)
        cpu_run(cpu, m.now + 10000000);
    double t = host() - begin;
    fprintf(stderr, "%.1f M instructions in %.3f s: %.0f M/s\n",
            cpu_instructions(cpu) / 1e6, t, cpu_instructions(cpu) / 1e6 / t);
    return m.stop != STOP_POWER_OFF;
}
