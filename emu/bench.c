/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stdlib.h>
#include <string.h>
#include "bench.h"
#include "bench_code.h"
#include "cpu.h"

static uint32_t io_read(struct machine *m, uint32_t a, unsigned size)
{
    (void)m; (void)a; (void)size;
    return 0;
}
static void io_write(struct machine *m, uint32_t a, uint32_t v, unsigned size)
{
    (void)m; (void)a; (void)v; (void)size;
}
static void run_events(struct machine *m) { m->next_event = NEVER; }

uint64_t bench_run(unsigned which, unsigned millions)
{
    static struct machine m;
    static struct cpu *cpu;
    static unsigned loaded = ~0u;

    if (which != loaded) {
        /* a MOVS r0 before the code says which loop */
        const uint16_t choose[2] = { (uint16_t)(0x2000 | which), 0xbf00 };
        if (cpu) {
            cpu_free(cpu);
            free(m.flash);
            free(m.ram);
        }
        memset(&m, 0, sizeof m);
        m.flash = calloc(1, m.flash_size = 0x10000);
        memcpy(m.flash, choose, sizeof choose);
        memcpy(m.flash + sizeof choose, bench_code, sizeof bench_code);
        m.ram = calloc(1, m.ram_size = 0x10000);
        m.ram_base = 0x20000000;
        m.sp = m.ram_base + m.ram_size;
        m.systick_ref_hz = 1000000;
        m.cpu_hz = 192000000;
        m.next_event = NEVER;
        m.io_read = io_read;
        m.io_write = io_write;
        m.run_events = run_events;
        cpu = cpu_new(&m);
        loaded = which;
    }
    uint64_t end = cpu_instructions(cpu) + (uint64_t)millions * 1000000;
    while (cpu_instructions(cpu) < end && !m.stop)
        cpu_run(cpu, m.now + 1000000);
    return cpu_instructions(cpu);
}
