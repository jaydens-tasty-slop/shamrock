/* SPDX-License-Identifier: GPL-2.0-or-later */
/* An ARMv7E-M interpreter: every halfword of RAM and flash has a decoded op
 * beside it, made the first time it runs and dropped when it is written to.
 * The clock and interrupts are looked at after taken branches and after
 * anything that can change them. Costs are the Cortex-M4's to within a cycle
 * or so, plus the flash's fetch time.
 * Written after reading parts of QEMU and rsemu: see THIRD-PARTY.md. */
#include <stdlib.h>
#include <string.h>
#include "cpu.h"
#include "decode.h"
#include "fpu.h"

#define PAGE_SHIFT 8
#define NS_SHIFT   12               /* guest time counts in 1/4096 ns */
#define FREE       256              /* priority of code that isn't a handler */

enum { NMI = 2, HARDFAULT, MEMFAULT, BUSFAULT, USAGEFAULT, SVCALL = 11, DEBUGMON,
       PENDSV = 14, SYSTICK, IRQ0 };
#define ARRAY(a)   (sizeof (a) / sizeof *(a))
#define EXCEPTIONS 256              /* with 240 interrupts, the architecture's most */

enum { CFSR_IACC = 1u << 0, CFSR_IBUS = 1u << 8, CFSR_PRECISE = 1u << 9,
       CFSR_BFARVALID = 1u << 15, CFSR_UNDEF = 1u << 16, CFSR_INVSTATE = 1u << 17,
       CFSR_INVPC = 1u << 18, CFSR_NOCP = 1u << 19, CFSR_UNALIGNED = 1u << 24, CFSR_DIVZERO = 1u << 25 };
#define EXC_RETURN 0xffffffe1u      /* | 8 to thread mode, | 4 on PSP, | 16 no FPU state */
enum { NPRIV = 1, SPSEL = 2, FPCA = 4 };                    /* CONTROL */
enum { LSPACT = 1u << 0, LSPEN = 1u << 30, ASPEN = 1u << 31 };  /* FPCCR */

struct region {
    uint8_t *mem;
    uint32_t base, size;
    struct op *ops;                 /* one per halfword, and one before */
    uint8_t *has_ops;               /* per 1 << PAGE_SHIFT bytes */
};

#define DEBUGGER   EXCEPTIONS       /* a "fault" that halts for the debugger */
struct debug {
    struct { uint32_t addr; struct op op; } breaks[128];    /* addr 0: none */
    struct cpu_watch watches[16];                           /* size 0: none */
    unsigned watching;
    enum cpu_halt halt;
    struct cpu_watch hit;
    bool step;
};

struct cpu {
    struct machine *m;
    struct debug *debug;            /* NULL without a debugger */
    uint32_t r[REGS];               /* r15 is unused: pc */
    uint32_t pc;
    uint32_t n, z, c, v;            /* n, v in bit 31; z: 0 means Z; c 0 or 1 */
    uint32_t q, ge;
    uint32_t other_sp;              /* the stack pointer not in use */
    uint32_t control, primask, faultmask, basepri;
    unsigned exception;             /* IPSR */
    struct region ram, ram2, flash;

    int64_t left;                   /* cycles until the slice ends */
    bool leave;                     /* end the slice after this instruction */
    uint64_t time;                  /* at the slice's end, 1/4096 ns */
    uint64_t cycle;                 /* cycles at the slice's end */
    uint64_t per_cycle;             /* 1/4096 ns */
    uint64_t per_tick;              /* what it is at the player's own speed: SysTick's */
    uint32_t fetch;                 /* cycles per flash halfword */
    uint64_t instructions, idle;

    bool recheck;                   /* pending, masks or priorities changed */
    bool asleep, exclusive;
    unsigned fault;                 /* exception the instruction raised */
    uint32_t exc_return;            /* taken when not 0 */
    bool called;                    /* cpu_interrupt()'s call waits: */
    uint32_t call[3];               /* the function, r0, r1 */
    uint32_t pending[EXCEPTIONS / 32], enabled[EXCEPTIONS / 32],
             active[EXCEPTIONS / 32], level[EXCEPTIONS / 32];
    uint8_t priority[EXCEPTIONS];
    uint32_t vtor, aircr, scr, ccr, shcsr, cfsr, hfsr, bfar, mmfar, cpacr, demcr,
             dwt_ctrl, cyccnt_offset;
    struct fpu fpu;
    bool fpu_ready;                 /* its next instruction needs no fpu_enter() */
    uint32_t fpccr, fpcar, fpdscr;
    uint32_t systick_ctrl, systick_load;
    uint64_t systick_at;            /* when it reaches 0, 1/4096 ns */
};

/* ---- time ---- */
static uint64_t now(const struct cpu *c)
{
    return c->time - (uint64_t)(c->left > 0 ? c->left : 0) * c->per_cycle +
           (uint64_t)(c->left < 0 ? -c->left : 0) * c->per_cycle;
}

static uint64_t cycles_now(const struct cpu *c) { return c->cycle - c->left; }

static uint64_t systick_period(const struct cpu *c, uint32_t ticks)
{
    return c->systick_ctrl & 4 ? ticks * c->per_tick
                               : ((uint64_t)ticks << NS_SHIFT) * 1000 /
                                 (c->m->systick_ref_hz / 1000000u);
}

static void set_clock(struct cpu *c)
{
    uint32_t hz = c->m->cpu_hz ? c->m->cpu_hz : 1000000;
    c->per_tick = ((1000000000ull << NS_SHIFT) + hz / 2) / hz;
    c->per_cycle = c->per_tick * 100 / (c->m->cpu_percent ? c->m->cpu_percent : 100);
    c->fetch = (uint32_t)(((uint64_t)c->m->flash_fetch_ns << NS_SHIFT) / c->per_tick) / 2;
}

/* ---- memory ---- */
static void drop_ops(struct region *g, uint32_t off, uint32_t n)
{
    /* the op before may be a 32-bit one that reaches in here */
    uint32_t first = off >> 1, last = (off + n - 1) >> 1;
    for (uint32_t i = first - 1; i != last + 1; i++)
        g->ops[(int32_t)i].fn = OP_DECODE;
}

static void drop_code(struct region *g, uint32_t off, uint32_t n)
{
    for (uint32_t p = off >> PAGE_SHIFT; p <= (off + n - 1) >> PAGE_SHIFT; p++) {
        if (!g->has_ops[p])
            continue;
        uint32_t from = p << PAGE_SHIFT, to = from + (1u << PAGE_SHIFT);
        if (from < off)
            from = off;
        if (to > off + n)
            to = off + n;
        drop_ops(g, from, to - from);
    }
}

/* The hardware wrote guest memory. */
static void written(void *core, uint32_t addr, uint32_t n)
{
    struct cpu *c = core;
    if (!n)
        return;
    addr = unalias(c->m, addr);
    if (addr - c->ram.base < c->ram.size)
        drop_code(&c->ram, addr - c->ram.base, n);
    else if (addr - c->ram2.base < c->ram2.size)
        drop_code(&c->ram2, addr - c->ram2.base, n);
    else if (addr - c->flash.base < c->flash.size)
        drop_code(&c->flash, addr - c->flash.base, n);
}

static uint32_t get(const uint8_t *p, unsigned size)
{
    uint32_t v = 0;
    memcpy(&v, p, size);
    return v;
}

static uint32_t scs_read(struct cpu *c, uint32_t a);
static void scs_write(struct cpu *c, uint32_t a, uint32_t v, unsigned size);

static void raise_fault(struct cpu *c, unsigned exception, uint32_t cfsr)
{
    c->fault = exception;
    c->cfsr |= cfsr;
}

static bool is_io(const struct machine *m, uint32_t a)
{
    return a - m->io_base < m->io_size || a - m->io2_base < m->io2_size;
}

/* After the hardware ran: did it change something the slice relies on? */
static void look_around(struct cpu *c)
{
    struct machine *m = c->m;
    uint64_t end = c->time >> NS_SHIFT;
    if (m->irq_changed || m->stop || m->next_event < end || m->clock_changed)
        c->leave = true;
}

/* n bytes of RAM at a, or NULL; *g: which. */
static uint8_t *ram_at(struct cpu *c, uint32_t a, uint32_t n, struct region **g)
{
    a = unalias(c->m, a);
    *g = a - c->ram.base < c->ram.size ? &c->ram : &c->ram2;
    return a - (*g)->base < (*g)->size && n <= (*g)->size - (a - (*g)->base)
           ? (*g)->mem + (a - (*g)->base) : NULL;
}

static uint32_t slow_read(struct cpu *c, uint32_t a, unsigned size)
{
    struct machine *m = c->m;
    struct region *g;
    const uint8_t *p = ram_at(c, a, size, &g);
    if (p)
        return get(p, size);
    if (a - c->flash.base <= c->flash.size - size) {
        c->left -= (int64_t)c->fetch * 2;
        return get(c->flash.mem + (a - c->flash.base), size);
    }
    if (a >> 20 == 0xe00)
        return scs_read(c, a & ~3u) >> (a & 3) * 8;
    if (is_io(m, a)) {
        m->now = now(c) >> NS_SHIFT;
        uint32_t v = m->io_read(m, a, size);
        look_around(c);
        return v;
    }
    if (a < m->rom_size)
        return 0;
    raise_fault(c, BUSFAULT, CFSR_PRECISE | CFSR_BFARVALID);
    c->bfar = a;
    return 0;
}

static void slow_write(struct cpu *c, uint32_t a, uint32_t v, unsigned size)
{
    struct machine *m = c->m;
    struct region *g;
    uint8_t *p = ram_at(c, a, size, &g);
    if (p) {
        memcpy(p, &v, size);
        drop_code(g, p - g->mem, size);
    } else if (a >> 20 == 0xe00) {
        scs_write(c, a, v, size);
    } else if (is_io(m, a)) {
        m->now = now(c) >> NS_SHIFT;
        m->io_write(m, a, v, size);
        look_around(c);
    } else {
        raise_fault(c, BUSFAULT, CFSR_PRECISE | CFSR_BFARVALID);
        c->bfar = a;
    }
}

/* What the program itself does goes through these, once something is watched. */
static bool watched(struct cpu *c, uint32_t a, unsigned size, bool write)
{
    struct debug *d = c->debug;
    if (!d || !d->watching)
        return false;
    a = unalias(c->m, a);
    for (struct cpu_watch *w = d->watches; w < d->watches + ARRAY(d->watches); w++)
        if ((write ? w->write : w->read) && a < w->addr + w->size && w->addr < a + size) {
            d->halt = HALT_WATCH;
            d->hit = *w;
            d->hit.addr = a > w->addr ? a : w->addr;
            c->fault = DEBUGGER;
            return true;
        }
    return false;
}

static uint32_t program_read(struct cpu *c, uint32_t a, unsigned size)
{
    return watched(c, a, size, false) ? 0 : slow_read(c, a, size);
}

static void program_write(struct cpu *c, uint32_t a, uint32_t v, unsigned size)
{
    if (!watched(c, a, size, true))
        slow_write(c, a, v, size);
}

/* ---- the FPU's state ---- */
static bool fpu_allowed(const struct cpu *c)
{
    unsigned access = c->cpacr >> 20 & 3;
    return access == 3 || (access == 1 && (c->exception || !(c->control & NPRIV)));
}

static void fpu_check(struct cpu *c)
{
    c->fpu_ready = fpu_allowed(c) && !(c->fpccr & LSPACT) &&
                   (c->control & FPCA || !(c->fpccr & ASPEN));
}

/* Before an FPU instruction: saves what an exception left for later, and
 * starts a new state where there was none. */
static void fpu_enter(struct cpu *c)
{
    if (!fpu_allowed(c)) {
        raise_fault(c, USAGEFAULT, CFSR_NOCP);
        return;
    }
    if (c->fpccr & LSPACT) {
        for (unsigned i = 0; i < 16; i++)
            slow_write(c, c->fpcar + i * 4, c->fpu.s[i], 4);
        slow_write(c, c->fpcar + 64, c->fpu.scr, 4);
        c->left -= 17;
        c->fpccr &= ~LSPACT;
    }
    if (c->fpccr & ASPEN && !(c->control & FPCA)) {
        c->fpu.scr = c->fpdscr;
        c->control |= FPCA;
    }
    fpu_check(c);
}

/* ---- exceptions ---- */
static bool bit(const uint32_t *set, unsigned n) { return set[n >> 5] >> (n & 31) & 1; }
static void set_bit(uint32_t *set, unsigned n, bool on)
{
    set[n >> 5] = (set[n >> 5] & ~(1u << (n & 31))) | (uint32_t)on << (n & 31);
}

static int group_priority(const struct cpu *c, int priority)
{
    return priority < 0 ? priority : priority & (int)(0xfffffffeu << (c->aircr >> 8 & 7));
}

static int priority_of(const struct cpu *c, unsigned e)
{
    return e == NMI ? -2 : e == HARDFAULT ? -1 : c->priority[e];
}

/* What runs now can only be interrupted by something below this. */
static int current_priority(const struct cpu *c)
{
    int best = FREE;
    for (unsigned w = 0; w < EXCEPTIONS / 32; w++)
        for (uint32_t b = c->active[w]; b; b &= b - 1) {
            int p = group_priority(c, priority_of(c, w * 32 + __builtin_ctz(b)));
            if (p < best)
                best = p;
        }
    if (c->basepri && group_priority(c, c->basepri) < best)
        best = group_priority(c, c->basepri);
    if (c->primask && best > 0)
        best = 0;
    if (c->faultmask && best > -1)
        best = -1;
    return best;
}

/* The pending exception to take next, or 0. */
static unsigned most_urgent(const struct cpu *c)
{
    unsigned found = 0;
    int best = FREE;
    for (unsigned w = 0; w < EXCEPTIONS / 32; w++)
        for (uint32_t b = c->pending[w] & c->enabled[w]; b; b &= b - 1) {
            unsigned e = w * 32 + __builtin_ctz(b);
            if (priority_of(c, e) < best) {
                best = priority_of(c, e);
                found = e;
            }
        }
    return found;
}

static uint32_t psr(const struct cpu *c)
{
    return (c->n & 1u << 31) | (uint32_t)!c->z << 30 | c->c << 29 |
           (c->v >> 31) << 28 | c->q << 27 | c->ge << 16 | 1u << 24 | c->exception;
}

static void set_flags(struct cpu *c, uint32_t v)
{
    c->n = v;
    c->z = ~v & 1u << 30;
    c->c = v >> 29 & 1;
    c->v = v << 3;
    c->q = v >> 27 & 1;
}

static void lock_up(struct cpu *c, const char *why)
{
    machine_log(c->m, "%s at %08x: cfsr %08x bfar %08x lr %08x", why, c->pc, c->cfsr,
                c->bfar, c->r[14]);
    c->m->stop = STOP_FAULT;
}

static void take(struct cpu *c, unsigned e)
{
    bool on_psp = c->control & 2, thread = !c->exception;
    bool fp = c->control & FPCA;
    uint32_t size = fp ? 104 : 32;
    uint32_t sp = c->r[13], align = sp >> 2 & 1, at = (sp - size) & ~7u;
    uint32_t frame[8] = { c->r[0], c->r[1], c->r[2], c->r[3], c->r[12], c->r[14],
                          c->pc, psr(c) | align << 9 };
    struct region *g;
    uint8_t *stack = ram_at(c, at, size, &g);

    if (!stack) {
        lock_up(c, "no stack for an exception");
        return;
    }
    if (fp) {
        c->fpcar = at + 32;
        c->fpccr |= LSPACT;
        if (!(c->fpccr & LSPEN))
            fpu_enter(c);
        c->control &= ~FPCA;
    }
    memcpy(stack, frame, 32);
    drop_code(g, stack - g->mem, 32);
    c->r[14] = EXC_RETURN | (fp ? 0 : 0x10) | (thread ? 8 : 0) | (on_psp ? 4 : 0);
    if (on_psp) {
        c->r[13] = c->other_sp;
        c->other_sp = at;
        c->control &= ~2u;
    } else {
        c->r[13] = at;
    }
    set_bit(c->pending, e, false);
    set_bit(c->active, e, true);
    c->exception = e;
    c->exclusive = false;
    c->recheck = true;
    fpu_check(c);
    c->left -= 12;
    uint32_t vector = slow_read(c, c->vtor + e * 4, 4);
    c->pc = vector & ~1u;
    if (c->fault || !(vector & 1)) {
        c->fault = 0;
        lock_up(c, "bad vector");
    }
}

/* cpu_interrupt()'s call, once an interrupt of any priority could come. */
static void take_call(struct cpu *c)
{
    c->asleep = false;
    if (current_priority(c) != FREE)
        return;
    c->called = false;
    take(c, DEBUGMON);                      /* no player uses it */
    c->pc = c->call[0] & ~1u;
    c->r[0] = c->call[1];
    c->r[1] = c->call[2];
}

static void return_from_exception(struct cpu *c, uint32_t how)
{
    unsigned e = c->exception;
    bool to_psp = how & 4, fp = !(how & 0x10);
    uint32_t size = fp ? 104 : 32;
    uint32_t frame[8];

    if (e != NMI)
        c->faultmask = 0;
    set_bit(c->active, e, false);
    if (e >= IRQ0 && bit(c->level, e))
        set_bit(c->pending, e, true);       /* still asking */
    if (to_psp) {
        uint32_t msp = c->r[13];
        c->r[13] = c->other_sp;
        c->other_sp = msp;
        c->control |= 2;
    }
    uint32_t at = c->r[13];
    struct region *g;
    const uint8_t *stack = ram_at(c, at, size, &g);
    if (!stack) {
        lock_up(c, "no frame to return to");
        return;
    }
    if (fp && !(c->fpccr & LSPACT)) {
        memcpy(c->fpu.s, stack + 32, 64);
        c->fpu.scr = get(stack + 96, 4) & FPSCR_BITS;
        c->left -= 17;
    }
    if (fp)
        c->fpccr &= ~LSPACT;
    c->control = (c->control & ~FPCA) | (fp ? FPCA : 0);
    memcpy(frame, stack, 32);
    memcpy(c->r, frame, 16);
    c->r[12] = frame[4];
    c->r[14] = frame[5];
    c->pc = frame[6] & ~1u;
    set_flags(c, frame[7]);
    c->ge = frame[7] >> 16 & 15;
    c->exception = frame[7] & 511;
    c->r[13] = (at + size) | (frame[7] >> 9 & 1) << 2;
    c->exclusive = false;
    c->recheck = true;
    fpu_check(c);
    c->left -= 10;
}

/* The instruction at pc raised c->fault. */
static void take_fault(struct cpu *c)
{
    unsigned e = c->fault;
    int current = current_priority(c);

    c->fault = 0;
    if (e != HARDFAULT && (!bit(c->enabled, e) ||
                           group_priority(c, c->priority[e]) >= current)) {
        e = HARDFAULT;
        c->hfsr |= 1u << 30;
    }
    if (e == HARDFAULT && current <= -1) {
        lock_up(c, "crash inside a crash handler");
        return;
    }
    take(c, e);
}

static void set_level(struct cpu *c)
{
    struct machine *m = c->m;
    m->irq_changed = false;
    for (unsigned n = 0; n < m->irqs; n++) {
        bool on = m->irq_level[n >> 5] >> (n & 31) & 1;
        if (on != bit(c->level, IRQ0 + n)) {
            set_bit(c->level, IRQ0 + n, on);
            if (on)
                set_bit(c->pending, IRQ0 + n, true);
        }
    }
    c->recheck = true;
}

/* ---- the system control space, SysTick, NVIC and the cycle counter ---- */
static uint32_t systick_value(const struct cpu *c)
{
    if (!(c->systick_ctrl & 1) || !c->systick_load)
        return 0;
    uint64_t t = now(c), one = systick_period(c, 1);
    uint32_t v = c->systick_at > t ? (uint32_t)((c->systick_at - t) / (one ? one : 1)) : 0;
    return v > c->systick_load ? c->systick_load : v;
}

static uint32_t irq_word(const uint32_t *set, unsigned i)
{
    return set[i] >> IRQ0 | (i + 1 < EXCEPTIONS / 32 ? set[i + 1] << (32 - IRQ0) : 0);
}

static void irq_word_change(uint32_t *set, unsigned i, uint32_t bits, bool on)
{
    for (; bits; bits &= bits - 1) {
        unsigned e = IRQ0 + i * 32 + __builtin_ctz(bits);
        if (e < EXCEPTIONS)
            set_bit(set, e, on);
    }
}

static uint32_t scs_read(struct cpu *c, uint32_t a)
{
    uint32_t v = 0;
    if (a >= 0xe000e100 && a < 0xe000e3c0) {
        unsigned i = (a & 0x7f) >> 2;
        if (i >= 8)
            return 0;
        switch ((a - 0xe000e100) >> 7) {
        case 0: case 1: return irq_word(c->enabled, i);
        case 2: case 3: return irq_word(c->pending, i);
        case 4: return irq_word(c->active, i);
        }
        return 0;
    }
    if (a - 0xe000e400 < 240)
        return get(c->priority + IRQ0 + (a - 0xe000e400), 4);
    if (a - 0xe000ed18 < 12)
        return get(c->priority + 4 + (a - 0xe000ed18), 4);
    switch (a) {
    case 0xe0001000: return c->dwt_ctrl | 0x40000000;
    case 0xe0001004: return (uint32_t)cycles_now(c) + c->cyccnt_offset;
    case 0xe000e004: return c->m->irqs ? (c->m->irqs - 1) / 32 : 0;
    case 0xe000e010:
        v = c->systick_ctrl;
        c->systick_ctrl &= ~0x10000u;
        return v;
    case 0xe000e014: return c->systick_load;
    case 0xe000e018: return systick_value(c);
    case 0xe000e01c: return c->m->systick_ref_hz / 100 - 1;
    case 0xe000ed00: return c->m->cpuid;
    case 0xe000ed04: {
        unsigned next = most_urgent(c);
        for (unsigned w = 0; w < EXCEPTIONS / 32; w++)
            if (c->pending[w] & (w ? ~0u : 0xffff0000u))
                v |= 1u << 22;
        return v | next << 12 | c->exception | (uint32_t)bit(c->pending, PENDSV) << 28 |
               (uint32_t)bit(c->pending, SYSTICK) << 26;
    }
    case 0xe000ed08: return c->vtor;
    case 0xe000ed0c: return 0xfa050000 | (c->aircr & 0x700);
    case 0xe000ed10: return c->scr;
    case 0xe000ed14: return c->ccr;
    case 0xe000ed24:
        return (uint32_t)bit(c->enabled, MEMFAULT) << 16 |
               (uint32_t)bit(c->enabled, BUSFAULT) << 17 |
               (uint32_t)bit(c->enabled, USAGEFAULT) << 18 |
               (uint32_t)bit(c->active, MEMFAULT) | (uint32_t)bit(c->active, BUSFAULT) << 1 |
               (uint32_t)bit(c->active, USAGEFAULT) << 3 |
               (uint32_t)bit(c->active, SVCALL) << 7 |
               (uint32_t)bit(c->active, PENDSV) << 10 |
               (uint32_t)bit(c->active, SYSTICK) << 11;
    case 0xe000ed28: return c->cfsr;
    case 0xe000ed2c: return c->hfsr;
    case 0xe000ed34: return c->mmfar;
    case 0xe000ed38: return c->bfar;
    case 0xe000ed88: return c->cpacr;
    case 0xe000edfc: return c->demcr;
    case 0xe000ef34: return c->fpccr;
    case 0xe000ef38: return c->fpcar;
    case 0xe000ef3c: return c->fpdscr;
    case 0xe000ef40: return 0x10110021;     /* what the FPU can do */
    case 0xe000ef44: return 0x11000011;
    }
    return 0;
}

static void scs_write(struct cpu *c, uint32_t a, uint32_t v, unsigned size)
{
    uint8_t *priorities = NULL;
    c->leave = c->recheck = true;
    if (a - 0xe000e400 < 240)
        priorities = c->priority + IRQ0 + (a - 0xe000e400);
    else if (a - 0xe000ed18 < 12)
        priorities = c->priority + 4 + (a - 0xe000ed18);
    if (priorities) {
        for (unsigned i = 0; i < size; i++)
            priorities[i] = (v >> i * 8) & 0xf0;
        return;
    }
    if (a == 0xe000ed28 || a == 0xe000ed29 || a == 0xe000ed2a) {
        c->cfsr &= ~(v << (a & 3) * 8);
        return;
    }
    if (size != 4)
        return;
    if (a >= 0xe000e100 && a < 0xe000e300) {
        unsigned i = (a & 0x7f) >> 2, what = (a - 0xe000e100) >> 7;
        if (i < 8)
            irq_word_change(what < 2 ? c->enabled : c->pending, i, v, !(what & 1));
        for (unsigned w = 0; what == 3 && w < EXCEPTIONS / 32; w++)
            c->pending[w] |= c->level[w] & ~c->active[w];   /* still asking */
        return;
    }
    switch (a) {
    case 0xe0001000: c->dwt_ctrl = v & 0x0fffffff; break;
    case 0xe0001004: c->cyccnt_offset = v - (uint32_t)cycles_now(c); break;
    case 0xe000e010: {
        bool was = c->systick_ctrl & 1;
        c->systick_ctrl = v & 7;
        if (v & 1 && !was)
            c->systick_at = now(c) + systick_period(c, c->systick_load + 1);
        break;
    }
    case 0xe000e014: c->systick_load = v & 0xffffff; break;
    case 0xe000e018:
        c->systick_ctrl &= ~0x10000u;
        c->systick_at = now(c) + systick_period(c, c->systick_load + 1);
        break;
    case 0xe000ed04:
        if (v & 1u << 28)
            set_bit(c->pending, PENDSV, true);
        if (v & 1u << 27)
            set_bit(c->pending, PENDSV, false);
        if (v & 1u << 26)
            set_bit(c->pending, SYSTICK, true);
        if (v & 1u << 25)
            set_bit(c->pending, SYSTICK, false);
        if (v & 1u << 31)
            set_bit(c->pending, NMI, true);
        break;
    case 0xe000ed08: c->vtor = v & ~0x7fu; break;
    case 0xe000ed0c:
        if (v >> 16 == 0x5fa) {
            c->aircr = v & 0x700;
            if (v & 4)
                c->m->stop = STOP_REBOOT;
        }
        break;
    case 0xe000ed10: c->scr = v; break;
    case 0xe000ed14: c->ccr = v | 0x200; break;
    case 0xe000ed24:
        set_bit(c->enabled, MEMFAULT, v >> 16 & 1);
        set_bit(c->enabled, BUSFAULT, v >> 17 & 1);
        set_bit(c->enabled, USAGEFAULT, v >> 18 & 1);
        break;
    case 0xe000ed2c: c->hfsr &= ~v; break;
    case 0xe000ed88: c->cpacr = v & 0xf00000; fpu_check(c); break;
    case 0xe000edfc: c->demcr = v; break;
    case 0xe000ef34: c->fpccr = v & (ASPEN | LSPEN | LSPACT); fpu_check(c); break;
    case 0xe000ef38: c->fpcar = v & ~7u; break;
    case 0xe000ef3c: c->fpdscr = v & 0x07c00000; break;
    case 0xe000ef00: set_bit(c->pending, IRQ0 + (v & 255), true); break;
    }
}

/* ---- special registers ---- */
static uint32_t mrs(struct cpu *c, unsigned which)
{
    switch (which) {
    case 0: case 1: case 2: case 3:
        return (psr(c) & 0xf80f0000u) | (which & 1 ? c->exception : 0);
    case 5: return c->exception;
    case 6: case 7: return which & 1 ? c->exception : 0;
    case 8: return c->control & 2 ? c->other_sp : c->r[13];
    case 9: return c->control & 2 ? c->r[13] : c->other_sp;
    case 16: return c->primask;
    case 17: case 18: return c->basepri;
    case 19: return c->faultmask;
    case 20: return c->control;
    }
    return 0;
}

static void msr(struct cpu *c, unsigned which, uint32_t v, unsigned mask)
{
    if (which < 4) {
        if (mask & 2)
            set_flags(c, v);
        if (mask & 1)
            c->ge = v >> 16 & 15;
        return;
    }
    switch (which) {
    case 8: *(c->control & 2 ? &c->other_sp : &c->r[13]) = v & ~3u; break;
    case 9: *(c->control & 2 ? &c->r[13] : &c->other_sp) = v & ~3u; break;
    case 16: c->primask = v & 1; break;
    case 17: c->basepri = v & 0xf0; break;
    case 18:
        if ((v & 0xf0) && (!c->basepri || (v & 0xf0) < c->basepri))
            c->basepri = v & 0xf0;
        break;
    case 19: c->faultmask = v & 1; break;
    case 20:
        if (!c->exception && ((v ^ c->control) & 2)) {
            uint32_t sp = c->r[13];
            c->r[13] = c->other_sp;
            c->other_sp = sp;
        }
        c->control = c->exception ? (c->control & SPSEL) | (v & (NPRIV | FPCA)) : v & 7;
        fpu_check(c);
        break;
    }
    c->leave = c->recheck = true;
}

/* ---- arithmetic the ops share ---- */
static inline uint32_t shift(uint32_t v, unsigned type, unsigned by, uint32_t *carry)
{
    if (type == 4) {                        /* RRX */
        uint32_t in = *carry;
        *carry = v & 1;
        return v >> 1 | in << 31;
    }
    if (!by)
        return v;
    switch (type) {
    case 0:
        *carry = by <= 32 ? v >> (32 - by) & 1 : 0;
        if (by == 32)
            *carry = v & 1;
        return by < 32 ? v << by : 0;
    case 1:
        *carry = by <= 32 ? v >> (by - 1) & 1 : 0;
        return by < 32 ? v >> by : 0;
    case 2:
        if (by > 31) {
            *carry = v >> 31;
            return (int32_t)v >> 31;
        }
        *carry = v >> (by - 1) & 1;
        return (int32_t)v >> by;
    default:
        by &= 31;
        if (by)
            v = v >> by | v << (32 - by);
        *carry = v >> 31;
        return v;
    }
}

static inline uint32_t rotate(uint32_t v, unsigned by)
{
    return by ? v >> by | v << (32 - by) : v;
}

static int32_t saturate(int64_t v, unsigned bits, uint32_t *q)
{
    int64_t top = (1ll << (bits - 1)) - 1;
    if (v > top || v < -top - 1) {
        *q = 1;
        return (int32_t)(v > top ? top : -top - 1);
    }
    return (int32_t)v;
}

static uint32_t unsigned_saturate(int64_t v, unsigned bits, uint32_t *q)
{
    int64_t top = (1ll << bits) - 1;
    if (v > top || v < 0) {
        *q = 1;
        return v < 0 ? 0 : (uint32_t)top;
    }
    return (uint32_t)v;
}

/* The parallel adds and subtracts. */
static uint32_t parallel(struct cpu *c, unsigned what, unsigned how, uint32_t a, uint32_t b)
{
    bool bytes = !(what & 3), is_unsigned = how & 4, exchange = what == 2 || what == 6;
    unsigned width = bytes ? 8 : 16, lanes = 32 / width;
    uint32_t result = 0, ge = 0, mask = bytes ? 0xff : 0xffff, ignored = 0;

    for (unsigned i = 0; i < lanes; i++) {
        uint32_t x = a >> i * width & mask;
        uint32_t y = b >> (exchange ? 1 - i : i) * width & mask;
        /* ASX: low subtracts, high adds; SAX the other way */
        bool subtract = what == 2 ? !i : what == 6 ? i : what & 4;
        int32_t sx = is_unsigned ? (int32_t)x : bytes ? (int8_t)x : (int16_t)x;
        int32_t sy = is_unsigned ? (int32_t)y : bytes ? (int8_t)y : (int16_t)y;
        int32_t v = subtract ? sx - sy : sx + sy;
        switch (how & 3) {
        case 0: {
            bool set = is_unsigned && !subtract ? v > (int32_t)mask : v >= 0;
            if (set)
                ge |= (bytes ? 1u : 3u) << i * (bytes ? 1 : 2);
            break;
        }
        case 1:
            v = is_unsigned ? (int32_t)unsigned_saturate(v, width, &ignored)
                            : saturate(v, width, &ignored);
            break;
        case 2: v >>= 1; break;
        }
        result |= ((uint32_t)v & mask) << i * width;
    }
    if (!(how & 3))
        c->ge = ge;
    return result;
}

static inline bool holds(unsigned cond, uint32_t n, uint32_t z, uint32_t cy, uint32_t v)
{
    switch (cond) {
    case 0: return !z;
    case 1: return z;
    case 2: return cy;
    case 3: return !cy;
    case 4: return n >> 31;
    case 5: return !(n >> 31);
    case 6: return v >> 31;
    case 7: return !(v >> 31);
    case 8: return cy && z;
    case 9: return !cy || !z;
    case 10: return !((n ^ v) >> 31);
    case 11: return (n ^ v) >> 31;
    case 12: return z && !((n ^ v) >> 31);
    case 13: return !z || (n ^ v) >> 31;
    }
    return true;
}

/* ---- decoding ---- */
static uint16_t fetch16(const struct region *g, uint32_t off)
{
    return off <= g->size - 2 ? (uint16_t)get(g->mem + off, 2) : 0;
}

/* Puts the debugger's breakpoint in place of the op at off, if it has one. */
static void plant(struct debug *d, struct region *g, uint32_t off)
{
    struct op *o = &g->ops[off >> 1];
    if (!d || o->fn == OP_DECODE || o->fn == OP_BREAK)
        return;
    for (unsigned i = 0; i < ARRAY(d->breaks); i++)
        if (d->breaks[i].addr == g->base + off) {
            d->breaks[i].op = *o;
            o->fn = OP_BREAK;
        }
}

/* Branches become distances in ops when they stay in this memory. */
static void decode_at(struct debug *d, struct region *g, uint32_t off, bool in_it,
                      unsigned cond)
{
    struct op *o = &g->ops[off >> 1];
    uint32_t pc = g->base + off;
    uint16_t h = fetch16(g, off);

    decode_op(o, pc, h, is_wide(h) ? fetch16(g, off + 2) : 0, in_it);
    if (o->fn >= OP_B && o->fn <= OP_CBNZ) {
        if (o->imm - g->base < g->size)
            o->imm = (uint32_t)((int32_t)(o->imm - pc) >> 1);
        else if (o->fn == OP_B)
            o->fn = OP_B_FAR;
        else if (o->fn == OP_BL)
            o->fn = OP_BL_FAR;
        else
            o->fn = OP_UNDEFINED;
    }
    if (in_it && cond != 14) {
        o->real = o->fn;
        o->cond = cond;
        o->fn = OP_COND;
    }
    g->has_ops[off >> PAGE_SHIFT] = 1;
    if (off + 2 < g->size)
        g->has_ops[(off + 2) >> PAGE_SHIFT] = 1;
    plant(d, g, off);
}

/* IT decodes to a NOP; its conditions go into the ops it covers. */
static void decode(struct debug *d, struct region *g, uint32_t off)
{
    uint16_t h = fetch16(g, off);
    decode_at(d, g, off, false, 14);
    if ((h & 0xff00) != 0xbf00 || !(h & 15))
        return;
    unsigned first = h >> 4 & 15, mask = h & 15, count = 4 - __builtin_ctz(mask);
    for (unsigned i = 0, at = off + 2; i < count && at < g->size; i++) {
        unsigned low = i ? mask >> (4 - i) & 1 : first & 1;
        decode_at(d, g, at, true, first == 14 ? 14 : (first & 14) | low);
        at += g->ops[at >> 1].len * 2;
    }
}

/* ---- running ---- */
#define RAM_FAST(a, n) ((a) - ram_base <= ram_size - (n))

/* A call into the boot ROM: done at once, back at the caller's. */
static bool rom_routine(struct cpu *c, uint32_t addr)
{
    struct machine *m = c->m;
    uint32_t ns;
    if (addr >= m->rom_size || !m->rom_call)
        return false;
    m->now = now(c) >> NS_SHIFT;
    ns = m->rom_call(m, addr, c->r);
    if (ns == ROM_UNKNOWN)
        return false;
    c->left -= (int64_t)(((uint64_t)ns << NS_SHIFT) / c->per_cycle);
    c->pc = c->r[14] & ~1u;
    return true;
}

static void run_slice(struct cpu *c)
{
    uint32_t *const r = c->r;
    uint8_t *const ram = c->ram.mem;
    const uint8_t *const ram_has_ops = c->ram.has_ops;
    /* while something is watched nothing is in reach of the fast accesses:
     * a base no address is at, and room for the longest LDM */
    const bool watching = c->debug && c->debug->watching;
    const uint32_t ram_base = watching ? 0xffffff80u : c->ram.base;
    const uint32_t ram_size = watching ? 64 : c->ram.size;
    uint8_t *const ram2 = c->ram2.mem;
    const uint8_t *const ram2_has_ops = c->ram2.has_ops;
    /* where a word can begin in it; 0 without one */
    const uint32_t ram2_base = c->ram2.base;
    const uint32_t ram2_size = c->ram2.size && !watching ? c->ram2.size - 3 : 0;
    uint32_t n = c->n, z = c->z, cy = c->c, v = c->v;
    int64_t left = c->left;
    uint64_t count = 0;
    struct region *g;
    struct op *op, *next;
    uint32_t fetch, busy, target, a, b, x;     /* busy: ~0 where cycles count */
    unsigned fn;

    target = c->pc;
    goto enter;

#define PC_OF(o)    (g->base + (uint32_t)((o) - g->ops) * 2)
#define SAVE()      (c->n = n, c->z = z, c->c = cy, c->v = v, c->left = left)
#define LOAD()      (n = c->n, z = c->z, cy = c->c, v = c->v, left = c->left)
#define NEXT        goto step
/* A taken branch refills the pipeline. In flash that is the rest of the word
 * the branch ends in, the word fetched after it for nothing, and the target's
 * whole word: an op's place is odd in a word's second half. */
#define TAKEN(from, to) (fetch ? (int64_t)fetch * (2 + (((from) - g->ops) & 1) + \
                                                   (((to) - g->ops) & 1)) : 2)
#define JUMP(o)     do { struct op *to_ = (o); left -= TAKEN(next, to_); next = to_; \
                         if (left <= 0) goto out; \
                         NEXT; } while (0)
/* From flash the CPU's own cycles pass while the next word is fetched. */
#define COST(o)     (((o)->cost & busy) + (o)->len * fetch)
/* After a slow access: a fault undoes nothing, so it comes before the results. */
#define AFTER_SLOW() do { left = c->left; if (c->fault) goto fault; \
                          if (c->leave) left_now = true; } while (0)
#define READ(to, addr, size, type) do { \
        a = (addr); \
        if (RAM_FAST(a, size)) { \
            type t_; memcpy(&t_, ram + (a - ram_base), size); to = (uint32_t)(int32_t)t_; \
        } else if (a - ram2_base < ram2_size) { \
            type t_; memcpy(&t_, ram2 + (a - ram2_base), size); to = (uint32_t)(int32_t)t_; \
        } else { \
            c->left = left; to = (uint32_t)(int32_t)(type)program_read(c, a, size); \
            AFTER_SLOW(); \
        } } while (0)
#define WRITE(addr, value, size) do { \
        a = (addr); x = (value); \
        if (RAM_FAST(a, size) && \
            !(ram_has_ops[(a - ram_base) >> PAGE_SHIFT] | \
              ram_has_ops[(a - ram_base + size - 1) >> PAGE_SHIFT])) { \
            memcpy(ram + (a - ram_base), &x, size); \
        } else if (a - ram2_base < ram2_size && \
                   !(ram2_has_ops[(a - ram2_base) >> PAGE_SHIFT] | \
                     ram2_has_ops[(a - ram2_base + size - 1) >> PAGE_SHIFT])) { \
            memcpy(ram2 + (a - ram2_base), &x, size); \
        } else { \
            c->left = left; program_write(c, a, x, size); \
            AFTER_SLOW(); \
        } } while (0)
#define DONE        do { if (left_now) goto out; NEXT; } while (0)
#define NZ(res)     (n = z = (res))

    for (;;) {
    step:
        op = next;
        next = op + op->len;
        left -= COST(op);
        count++;
        fn = op->fn;
        bool left_now = false;
    again:
        switch (fn) {
        case OP_DECODE:
            left += COST(op);
            count--;
            if ((uint32_t)(op - g->ops) * 2 >= g->size) {
                c->pc = PC_OF(op);
                raise_fault(c, BUSFAULT, CFSR_IBUS);
                goto fault;
            }
            decode(c->debug, g, (uint32_t)(op - g->ops) * 2);
            next = op;
            NEXT;
        case OP_COND:
            if (!holds(op->cond, n, z, cy, v))
                NEXT;
            fn = op->real;
            goto again;

#define B_I op->imm
#define B_R r[op->m]
#define CARRY_I if (op->a) cy = op->a - 1
#define CARRY_R
#define LOGIC(o, expr) \
        case OP_##o##_I: a = r[op->n]; b = B_I; r[op->d] = expr; NEXT; \
        case OP_##o##_R: a = r[op->n]; b = B_R; r[op->d] = expr; NEXT; \
        case OP_##o##_T: x = cy; a = r[op->n]; b = shift(B_R, op->a, op->imm, &x); \
            r[op->d] = expr; NEXT; \
        case OP_##o##S_I: a = r[op->n]; b = B_I; CARRY_I; r[op->d] = NZ(expr); NEXT; \
        case OP_##o##S_R: a = r[op->n]; b = B_R; r[op->d] = NZ(expr); NEXT; \
        case OP_##o##S_T: a = r[op->n]; b = shift(B_R, op->a, op->imm, &cy); \
            r[op->d] = NZ(expr); NEXT;
        LOGIC(AND, a & b)
        LOGIC(BIC, a & ~b)
        LOGIC(ORR, a | b)
        LOGIC(ORN, a | ~b)
        LOGIC(EOR, a ^ b)

        /* `with` sets x to the result, cy and v to the flags */
#define ARITH(o, expr, with) \
        case OP_##o##_I: a = r[op->n]; b = B_I; r[op->d] = expr; NEXT; \
        case OP_##o##_R: a = r[op->n]; b = B_R; r[op->d] = expr; NEXT; \
        case OP_##o##_T: x = cy; a = r[op->n]; b = shift(B_R, op->a, op->imm, &x); \
            r[op->d] = expr; NEXT; \
        case OP_##o##S_I: a = r[op->n]; b = B_I; with; r[op->d] = NZ(x); NEXT; \
        case OP_##o##S_R: a = r[op->n]; b = B_R; with; r[op->d] = NZ(x); NEXT; \
        case OP_##o##S_T: x = cy; a = r[op->n]; b = shift(B_R, op->a, op->imm, &x); \
            with; r[op->d] = NZ(x); NEXT;
#define ADD_FLAGS   (x = a + b, cy = x < a, v = (a ^ x) & (b ^ x))
#define SUB_FLAGS(p, q) (x = (p) - (q), cy = (p) >= (q), v = ((p) ^ (q)) & ((p) ^ x))
#define ADC_FLAGS(p, q) do { uint64_t w_ = (uint64_t)(p) + (q) + cy; \
        x = (uint32_t)w_; cy = (uint32_t)(w_ >> 32); v = ((p) ^ x) & ((q) ^ x); } while (0)
        ARITH(ADD, a + b, ADD_FLAGS)
        ARITH(ADC, a + b + cy, ADC_FLAGS(a, b))
        ARITH(SBC, a + ~b + cy, ADC_FLAGS(a, ~b))
        ARITH(SUB, a - b, SUB_FLAGS(a, b))
        ARITH(RSB, b - a, SUB_FLAGS(b, a))

        case OP_MOV_I: r[op->d] = op->imm; NEXT;
        case OP_MOV_R: r[op->d] = r[op->m]; NEXT;
        case OP_MOVS_I: r[op->d] = NZ(op->imm); CARRY_I; NEXT;
        case OP_MOVS_R: r[op->d] = NZ(r[op->m]); NEXT;
        case OP_LSLS_I:
            a = r[op->n]; cy = a >> (32 - op->imm) & 1; r[op->d] = NZ(a << op->imm); NEXT;
        case OP_LSRS_I:
            a = r[op->n]; cy = a >> (op->imm - 1) & 1;
            r[op->d] = NZ(op->imm < 32 ? a >> op->imm : 0); NEXT;
        case OP_ASRS_I:
            a = r[op->n]; cy = (uint32_t)((int32_t)a >> (op->imm - 1)) & 1;
            r[op->d] = NZ((uint32_t)((int32_t)a >> (op->imm < 32 ? op->imm : 31))); NEXT;
        case OP_SHIFT: x = cy; r[op->d] = shift(r[op->n], op->a, r[op->m] & 255, &x); NEXT;
        case OP_SHIFTS: r[op->d] = NZ(shift(r[op->n], op->a, r[op->m] & 255, &cy)); NEXT;
        case OP_MOVT: r[op->d] = (r[op->d] & 0xffff) | op->imm << 16; NEXT;
        case OP_ADD_PC: target = (op->imm + r[op->m]) | 1; goto indirect;

#define LOADS(o, size, type) \
        case OP_##o##_I: READ(b, r[op->n] + op->imm, size, type); r[op->d] = b; DONE; \
        case OP_##o##_R: READ(b, r[op->n] + (r[op->m] << op->imm), size, type); \
            r[op->d] = b; DONE; \
        case OP_##o##_W: READ(b, op->a ? r[op->n] + op->imm : r[op->n], size, type); \
            r[op->n] += op->imm; r[op->d] = b; DONE;
#define STORES(o, size) \
        case OP_##o##_I: WRITE(r[op->n] + op->imm, r[op->d], size); DONE; \
        case OP_##o##_R: WRITE(r[op->n] + (r[op->m] << op->imm), r[op->d], size); DONE; \
        case OP_##o##_W: WRITE(op->a ? r[op->n] + op->imm : r[op->n], r[op->d], size); \
            r[op->n] += op->imm; DONE;
        LOADS(L32, 4, uint32_t)
        LOADS(L16, 2, uint16_t)
        LOADS(L8, 1, uint8_t)
        LOADS(LS16, 2, int16_t)
        LOADS(LS8, 1, int8_t)
        STORES(S32, 4)
        STORES(S16, 2)
        STORES(S8, 1)
        case OP_L32_A: READ(b, op->imm, 4, uint32_t); r[op->d] = b; DONE;
        case OP_LPC_I: READ(target, r[op->n] + op->imm, 4, uint32_t); goto indirect;
        case OP_LPC_R:
            READ(target, r[op->n] + (r[op->m] << op->imm), 4, uint32_t); goto indirect;
        case OP_LPC_W:
            READ(target, op->a ? r[op->n] + op->imm : r[op->n], 4, uint32_t);
            r[op->n] += op->imm; goto indirect;
        case OP_LDRD: {
            uint32_t at = op->a & 1 ? r[op->n] + op->imm : r[op->n], lo, hi;
            READ(lo, at, 4, uint32_t);
            READ(hi, at + 4, 4, uint32_t);
            left -= 2;
            if (op->a & 2)
                r[op->n] += op->imm;
            r[op->d] = lo;
            r[op->m] = hi;
            DONE;
        }
        case OP_STRD: {
            uint32_t at = op->a & 1 ? r[op->n] + op->imm : r[op->n];
            WRITE(at, r[op->d], 4);
            WRITE(at + 4, r[op->m], 4);
            left -= 2;
            if (op->a & 2)
                r[op->n] += op->imm;
            DONE;
        }
        case OP_LDM: {
            unsigned words = __builtin_popcount(op->imm);
            uint32_t base = r[op->n], at = op->a & 2 ? base - words * 4 : base, got[16];
            uint32_t end = op->a & 2 ? at : base + words * 4;
            unsigned i = 0;
            left -= words;
            if (RAM_FAST(at, words * 4)) {
                memcpy(got, ram + (at - ram_base), words * 4);
            } else {
                for (; i < words; i++)
                    READ(got[i], at + i * 4, 4, uint32_t);
            }
            i = 0;
            if (op->a & 1)
                r[op->n] = end;
            for (uint32_t list = op->imm & 0x7fff; list; list &= list - 1)
                r[__builtin_ctz(list)] = got[i++];
            if (op->imm >> 15) {
                target = got[i];
                goto indirect;
            }
            DONE;
        }
        case OP_STM: {
            unsigned words = __builtin_popcount(op->imm), i = 0;
            uint32_t base = r[op->n], at = op->a & 2 ? base - words * 4 : base;
            left -= words;
            for (uint32_t list = op->imm; list; list &= list - 1, i++)
                WRITE(at + i * 4, r[__builtin_ctz(list)], 4);
            if (op->a & 1)
                r[op->n] = op->a & 2 ? at : base + words * 4;
            DONE;
        }
        case OP_LDREX:
            if (op->a == 4)
                READ(b, r[op->n] + op->imm, 4, uint32_t);
            else if (op->a == 2)
                READ(b, r[op->n], 2, uint16_t);
            else
                READ(b, r[op->n], 1, uint8_t);
            r[op->d] = b;
            c->exclusive = true;
            DONE;
        case OP_STREX:
            if (!c->exclusive) {
                r[op->d] = 1;
                NEXT;
            }
            c->exclusive = false;
            if (op->a == 4)
                WRITE(r[op->n] + op->imm, r[op->m], 4);
            else if (op->a == 2)
                WRITE(r[op->n], r[op->m], 2);
            else
                WRITE(r[op->n], r[op->m], 1);
            r[op->d] = 0;
            DONE;
        case OP_CLREX: c->exclusive = false; NEXT;

        case OP_B: JUMP(op + (int32_t)op->imm);
        case OP_BL: r[14] = PC_OF(next) | 1; JUMP(op + (int32_t)op->imm);
        case OP_BL_FAR: r[14] = PC_OF(next) | 1; /* fall through */
        case OP_B_FAR: target = op->imm | 1; goto indirect;
#define X(o, k) case OP_B##o: if (holds(k, n, z, cy, v)) JUMP(op + (int32_t)op->imm); NEXT;
        CONDS(X)
#undef X
        case OP_CBZ: if (!r[op->n]) JUMP(op + (int32_t)op->imm); NEXT;
        case OP_CBNZ: if (r[op->n]) JUMP(op + (int32_t)op->imm); NEXT;
        case OP_BX: target = r[op->m]; goto indirect;
        case OP_BLX: target = r[op->m]; r[14] = PC_OF(next) | 1; goto indirect;
        case OP_TBB:
            READ(b, (op->n == 15 ? op->imm : r[op->n]) + r[op->m], 1, uint8_t);
            target = (op->imm + b * 2) | 1;
            goto indirect;
        case OP_TBH:
            READ(b, (op->n == 15 ? op->imm : r[op->n]) + r[op->m] * 2, 2, uint16_t);
            target = (op->imm + b * 2) | 1;
            goto indirect;

        case OP_MLA: r[op->d] = r[op->n] * r[op->m] + r[op->a]; NEXT;
        case OP_MLS: r[op->d] = r[op->a] - r[op->n] * r[op->m]; NEXT;
        case OP_MULS: r[op->d] = NZ(r[op->n] * r[op->m]); NEXT;
#define PUT64(w) do { uint64_t w_ = (w); r[op->d] = (uint32_t)w_; \
                      r[op->a] = (uint32_t)(w_ >> 32); } while (0)
#define ACC64 ((uint64_t)r[op->a] << 32 | r[op->d])
#define SMUL64 ((uint64_t)((int64_t)(int32_t)r[op->n] * (int32_t)r[op->m]))
#define UMUL64 ((uint64_t)r[op->n] * r[op->m])
        case OP_SMULL: PUT64(SMUL64); NEXT;
        case OP_UMULL: PUT64(UMUL64); NEXT;
        case OP_SMLAL: PUT64(ACC64 + SMUL64); NEXT;
        case OP_UMLAL: PUT64(ACC64 + UMUL64); NEXT;
        case OP_UMAAL: PUT64(UMUL64 + r[op->a] + r[op->d]); NEXT;
        case OP_SDIV: case OP_UDIV:
            a = r[op->n]; b = r[op->m];
            if (!b) {
                if (c->ccr & 16) {
                    raise_fault(c, USAGEFAULT, CFSR_DIVZERO);
                    goto fault;
                }
                r[op->d] = 0;
            } else if (fn == OP_UDIV) {
                r[op->d] = a / b;
            } else {
                r[op->d] = b == ~0u ? 0u - a : (uint32_t)((int32_t)a / (int32_t)b);
            }
            NEXT;
#define HALF(w, top) ((int32_t)(int16_t)((top) ? (w) >> 16 : (w)))
#define ACCUMULATE(p) do { int64_t s_ = (int64_t)(p) + (int32_t)r[op->a]; \
        c->q |= s_ != (int32_t)s_; r[op->d] = (uint32_t)s_; } while (0)
        case OP_SMLAXY:
            ACCUMULATE(HALF(r[op->n], op->b & 2) * HALF(r[op->m], op->b & 1)); NEXT;
        case OP_SMLAW:
            ACCUMULATE((int64_t)(int32_t)r[op->n] * HALF(r[op->m], op->b & 1) >> 16); NEXT;
        case OP_SMLALXY:
            PUT64(ACC64 + (uint64_t)(int64_t)(HALF(r[op->n], op->b & 2) *
                                              HALF(r[op->m], op->b & 1)));
            NEXT;
#define DUAL ((int64_t)(HALF(r[op->n], 0) * HALF(r[op->m], op->b & 1)) + \
              (op->b & 2 ? -1 : 1) * \
              (int64_t)(HALF(r[op->n], 1) * HALF(r[op->m], !(op->b & 1))))
        case OP_SMLAD: ACCUMULATE(DUAL); NEXT;
        case OP_SMLALD: PUT64(ACC64 + (uint64_t)DUAL); NEXT;
        case OP_SMMLA: {
            uint64_t acc = (uint64_t)r[op->a] << 32, p = SMUL64;
            acc = (op->b & 2 ? acc - p : acc + p) + (op->b & 1 ? 0x80000000u : 0);
            r[op->d] = (uint32_t)(acc >> 32);
            NEXT;
        }
        case OP_USADA8: {
            uint32_t sum = r[op->a];
            for (unsigned i = 0; i < 32; i += 8)
                sum += (uint32_t)abs((int)(r[op->n] >> i & 255) - (int)(r[op->m] >> i & 255));
            r[op->d] = sum;
            NEXT;
        }

        case OP_UBFX: r[op->d] = r[op->n] << (32 - op->b - op->imm) >> (32 - op->b); NEXT;
        case OP_SBFX:
            r[op->d] = (uint32_t)((int32_t)(r[op->n] << (32 - op->b - op->imm)) >>
                                  (32 - op->b));
            NEXT;
        case OP_BFI:
            x = (op->b == 32 ? ~0u : (1u << op->b) - 1) << op->imm;
            r[op->d] = (r[op->d] & ~x) | (r[op->n] << op->imm & x);
            NEXT;
        case OP_SXTAB: r[op->d] = r[op->n] + (int8_t)rotate(r[op->m], op->imm); NEXT;
        case OP_SXTAH: r[op->d] = r[op->n] + (int16_t)rotate(r[op->m], op->imm); NEXT;
        case OP_UXTAB: r[op->d] = r[op->n] + (uint8_t)rotate(r[op->m], op->imm); NEXT;
        case OP_UXTAH: r[op->d] = r[op->n] + (uint16_t)rotate(r[op->m], op->imm); NEXT;
        case OP_SXTAB16: case OP_UXTAB16:
            a = r[op->n];
            b = rotate(r[op->m], op->imm);
            if (fn == OP_SXTAB16)
                b = ((uint32_t)(int8_t)b & 0xffff) | (uint32_t)(int8_t)(b >> 16) << 16;
            else
                b &= 0xff00ff;
            r[op->d] = ((a + b) & 0xffff) | ((a >> 16) + (b >> 16)) << 16;
            NEXT;
        case OP_CLZ: r[op->d] = r[op->m] ? (uint32_t)__builtin_clz(r[op->m]) : 32; NEXT;
        case OP_RBIT:
            x = __builtin_bswap32(r[op->m]);
            x = (x & 0x0f0f0f0f) << 4 | (x >> 4 & 0x0f0f0f0f);
            x = (x & 0x33333333) << 2 | (x >> 2 & 0x33333333);
            r[op->d] = (x & 0x55555555) << 1 | (x >> 1 & 0x55555555);
            NEXT;
        case OP_REV: r[op->d] = __builtin_bswap32(r[op->m]); NEXT;
        case OP_REV16: x = r[op->m]; r[op->d] = (x & 0xff00ff) << 8 | (x >> 8 & 0xff00ff); NEXT;
        case OP_REVSH: r[op->d] = (uint32_t)(int16_t)__builtin_bswap16((uint16_t)r[op->m]); NEXT;
#define S64(w) ((int64_t)(int32_t)(w))
        case OP_QADD: r[op->d] = saturate(S64(r[op->m]) + S64(r[op->n]), 32, &c->q); NEXT;
        case OP_QSUB: r[op->d] = saturate(S64(r[op->m]) - S64(r[op->n]), 32, &c->q); NEXT;
        case OP_QDADD: case OP_QDSUB: {
            int64_t twice = saturate(S64(r[op->n]) * 2, 32, &c->q);
            r[op->d] = saturate(S64(r[op->m]) + (fn == OP_QDADD ? twice : -twice), 32, &c->q);
            NEXT;
        }
        case OP_SEL:
            x = (c->ge & 1 ? 0xff : 0) | (c->ge & 2 ? 0xff00 : 0) |
                (c->ge & 4 ? 0xff0000 : 0) | (c->ge & 8 ? 0xff000000 : 0);
            r[op->d] = (r[op->n] & x) | (r[op->m] & ~x);
            NEXT;
        case OP_PARALLEL: r[op->d] = parallel(c, op->a, op->b, r[op->n], r[op->m]); NEXT;
        case OP_SSAT:
            x = 0;
            r[op->d] = saturate((int32_t)shift(r[op->m], op->a, op->imm, &x), op->b + 1, &c->q);
            NEXT;
        case OP_USAT:
            x = 0;
            r[op->d] = unsigned_saturate((int32_t)shift(r[op->m], op->a, op->imm, &x),
                                         op->b, &c->q);
            NEXT;
        case OP_SSAT16:
            a = saturate(HALF(r[op->m], 0), op->b + 1, &c->q);
            b = saturate(HALF(r[op->m], 1), op->b + 1, &c->q);
            r[op->d] = (a & 0xffff) | b << 16;
            NEXT;
        case OP_USAT16:
            a = unsigned_saturate(HALF(r[op->m], 0), op->b, &c->q);
            b = unsigned_saturate(HALF(r[op->m], 1), op->b, &c->q);
            r[op->d] = (a & 0xffff) | b << 16;
            NEXT;
        case OP_PKHBT: r[op->d] = (r[op->n] & 0xffff) | (r[op->m] << op->imm & 0xffff0000); NEXT;
        case OP_PKHTB:
            r[op->d] = (r[op->n] & 0xffff0000) |
                       ((uint32_t)((int32_t)r[op->m] >> (op->imm < 32 ? op->imm : 31)) & 0xffff);
            NEXT;

        case OP_NOP: NEXT;
        case OP_WFI: c->asleep = true; goto out;
        case OP_CPS:
            if (op->imm & 2)
                c->primask = op->a;
            if (op->imm & 1)
                c->faultmask = op->a;
            if (op->a)
                NEXT;
            c->recheck = true;
            goto out;
        case OP_MRS: SAVE(); r[op->d] = mrs(c, op->imm); NEXT;
        case OP_MSR:
            SAVE();
            msr(c, op->imm, r[op->n], op->a);
            LOAD();
            if (c->leave)
                goto out;
            NEXT;
#define FPU() do { if (!c->fpu_ready) { \
        c->left = left; fpu_enter(c); left = c->left; if (c->fault) goto fault; } } while (0)
        case OP_V: FPU(); fpu_do(&c->fpu, op->a, op->d, op->n, op->imm); NEXT;
        case OP_VLDR: {
            uint32_t at = r[op->n] + op->imm, lo, hi = 0;
            FPU();
            READ(lo, at, 4, uint32_t);
            if (op->a == 2) {
                READ(hi, at + 4, 4, uint32_t);
                c->fpu.s[op->d + 1] = hi;
            }
            c->fpu.s[op->d] = lo;
            DONE;
        }
        case OP_VSTR:
            FPU();
            for (unsigned i = 0; i < op->a; i++)
                WRITE(r[op->n] + op->imm + i * 4, c->fpu.s[op->d + i], 4);
            DONE;
        case OP_VLDM: {
            uint32_t at = r[op->n] - (op->a & 2 ? op->imm * 4 : 0), got;
            FPU();
            for (unsigned i = 0; i < op->imm; i++) {
                READ(got, at + i * 4, 4, uint32_t);
                c->fpu.s[op->d + i] = got;
            }
            if (op->a & 1)
                r[op->n] = op->a & 2 ? at : at + op->imm * 4;
            DONE;
        }
        case OP_VSTM: {
            uint32_t at = r[op->n] - (op->a & 2 ? op->imm * 4 : 0);
            FPU();
            for (unsigned i = 0; i < op->imm; i++)
                WRITE(at + i * 4, c->fpu.s[op->d + i], 4);
            if (op->a & 1)
                r[op->n] = op->a & 2 ? at : at + op->imm * 4;
            DONE;
        }
        case OP_VPUT: FPU(); c->fpu.s[op->n] = r[op->d]; NEXT;
        case OP_VGET: FPU(); r[op->d] = c->fpu.s[op->n]; NEXT;
        case OP_VPUT2:
            FPU();
            c->fpu.s[op->n] = r[op->d];
            c->fpu.s[op->n + 1] = r[op->m];
            NEXT;
        case OP_VGET2:
            FPU();
            r[op->d] = c->fpu.s[op->n];
            r[op->m] = c->fpu.s[op->n + 1];
            NEXT;
        case OP_VMSR: FPU(); c->fpu.scr = r[op->d] & FPSCR_BITS; NEXT;
        case OP_VMRS:
            FPU();
            if (op->d != 15) {
                r[op->d] = c->fpu.scr;
                NEXT;
            }
            n = c->fpu.scr;
            z = ~c->fpu.scr & 1u << 30;
            cy = c->fpu.scr >> 29 & 1;
            v = c->fpu.scr << 3;
            NEXT;
        case OP_BREAK:
            left += COST(op);
            count--;
            c->fault = DEBUGGER;
            c->debug->halt = HALT_BREAK;
            goto fault;
        case OP_NOCP: raise_fault(c, USAGEFAULT, CFSR_NOCP); goto fault;
        case OP_SVC: c->fault = SVCALL; goto out;     /* a HardFault where masked */
        default:
            if (c->m->trap && c->m->trap(c->m, PC_OF(op), r)) {
                target = r[14];
                goto indirect;
            }
            raise_fault(c, USAGEFAULT, CFSR_UNDEF);
            goto fault;
        }

    indirect:
        if (c->exception && target >= 0xf0000000u) {
            c->exc_return = target;
            goto out;
        }
        if (!(target & 1)) {
            c->pc = target;
            raise_fault(c, USAGEFAULT, CFSR_INVSTATE);
            SAVE();
            c->instructions += count;
            return;
        }
        target &= ~1u;
        if (target - g->base < g->size) {
            struct op *to = &g->ops[(target - g->base) >> 1];
            left -= TAKEN(next, to);
            next = to;
            if (left_now || left <= 0)
                goto out;
            NEXT;
        }
        left -= TAKEN(next, next);
        if (left_now || left <= 0) {
            c->pc = target;
            SAVE();
            c->instructions += count;
            return;
        }
    enter:
        if (target - c->ram.base < c->ram.size) {
            g = &c->ram;
            fetch = 0;
            busy = ~0u;
        } else if (target - c->flash.base < c->flash.size) {
            g = &c->flash;
            fetch = c->fetch;
            busy = fetch ? 0 : ~0u;
        } else if (target - c->ram2.base < c->ram2.size) {
            g = &c->ram2;
            fetch = 0;
            busy = ~0u;
        } else {
            c->pc = target;
            SAVE();
            if (!rom_routine(c, target))
                raise_fault(c, BUSFAULT, CFSR_IBUS);
            c->instructions += count;
            return;
        }
        next = &g->ops[(target - g->base) >> 1];
    }

fault:
    next = op;
out:
    c->pc = PC_OF(next);
    SAVE();
    c->instructions += count;
}

static void wake_time(struct cpu *c, uint64_t until)
{
    uint64_t end = until << NS_SHIFT;
    if (c->m->next_event != NEVER && c->m->next_event << NS_SHIFT < end)
        end = c->m->next_event << NS_SHIFT;
    if (c->systick_ctrl & 1 && c->systick_load && c->systick_at < end)
        end = c->systick_at;
    c->time = end;                          /* left as cycles is set by the caller */
}

/* ---- for a debugger ---- */
static struct region *region_of(struct cpu *c, uint32_t addr)
{
    return addr - c->ram.base < c->ram.size ? &c->ram :
           addr - c->ram2.base < c->ram2.size ? &c->ram2 :
           addr - c->flash.base < c->flash.size ? &c->flash : NULL;
}

void cpu_debug(struct cpu *c, bool on)
{
    if (on && !c->debug)
        c->debug = calloc(1, sizeof *c->debug);
    if (on || !c->debug)
        return;
    for (unsigned i = 0; i < ARRAY(c->debug->breaks); i++)
        if (c->debug->breaks[i].addr)
            cpu_break(c, c->debug->breaks[i].addr, false);
    free(c->debug);
    c->debug = NULL;
}

enum cpu_halt cpu_halted(const struct cpu *c, struct cpu_watch *hit)
{
    if (hit && c->debug)
        *hit = c->debug->hit;
    return c->debug ? c->debug->halt : HALT_NONE;
}

void cpu_step(struct cpu *c) { c->debug->step = true; }

bool cpu_break(struct cpu *c, uint32_t addr, bool on)
{
    struct debug *d = c->debug;
    addr = unalias(c->m, addr & ~1u);
    struct region *g = region_of(c, addr);
    unsigned i = 0;
    while (i < ARRAY(d->breaks) && d->breaks[i].addr != addr)
        i++;
    if (!g || on == (i < ARRAY(d->breaks)))
        return g;
    struct op *o = &g->ops[(addr - g->base) >> 1];
    if (!on) {
        d->breaks[i].addr = 0;
        if (o->fn == OP_BREAK)
            *o = d->breaks[i].op;
        return true;
    }
    for (i = 0; i < ARRAY(d->breaks) && d->breaks[i].addr; i++) {}
    if (i == ARRAY(d->breaks))
        return false;
    d->breaks[i].addr = addr;
    plant(d, g, addr - g->base);
    return true;
}

bool cpu_watch(struct cpu *c, struct cpu_watch w, bool on)
{
    struct debug *d = c->debug;
    w.addr = unalias(c->m, w.addr);
    for (unsigned i = 0; i < ARRAY(d->watches); i++) {
        struct cpu_watch *o = &d->watches[i];
        if (on ? !o->size : o->addr == w.addr && o->size == w.size &&
                            o->read == w.read && o->write == w.write) {
            *o = on ? w : (struct cpu_watch){ 0 };
            d->watching += on ? 1 : -1;
            return true;
        }
    }
    return !on;
}

/* One instruction: it ends at a branch's target, as the slice has no time
 * left, or at a breakpoint on what follows it. */
static void one_instruction(struct cpu *c)
{
    struct debug *d = c->debug;
    struct region *g = region_of(c, c->pc);
    uint32_t here = c->pc, after = 0;
    bool here_too = false, after_too = false;

    if (g) {
        struct op *o = &g->ops[(here - g->base) >> 1];
        for (unsigned i = 0; i < ARRAY(d->breaks); i++)
            here_too |= d->breaks[i].addr == here;
        if (here_too)
            cpu_break(c, here, false);
        if (o->fn == OP_DECODE)
            decode(d, g, here - g->base);
        after = here + o->len * 2;
        for (unsigned i = 0; i < ARRAY(d->breaks); i++)
            after_too |= d->breaks[i].addr == after;
        cpu_break(c, after, true);
    }
    run_slice(c);
    if (after && !after_too)
        cpu_break(c, after, false);
    if (here_too)
        cpu_break(c, here, true);
    if (c->fault == DEBUGGER && d->halt == HALT_BREAK)
        c->fault = 0;
}

/* After an instruction or a slice: true to come back from cpu_run(). */
static bool halts(struct cpu *c)
{
    struct debug *d = c->debug;
    if (c->fault == DEBUGGER) {
        c->fault = 0;
        return true;
    }
    if (c->fault && c->fault != SVCALL)     /* taken when it goes on */
        d->halt = HALT_FAULT;
    else
        d->halt = d->step ? HALT_STEP : HALT_NONE;
    return d->halt;
}

uint32_t cpu_get(struct cpu *c, enum cpu_register n)
{
    if (n < REG_PC)
        return c->r[n];
    if (n >= REG_S0)
        return n == REG_FPSCR ? c->fpu.scr : c->fpu.s[n - REG_S0];
    switch (n) {
    case REG_PC: return c->pc;
    case REG_XPSR: return psr(c);
    case REG_MSP: return mrs(c, 8);
    case REG_PSP: return mrs(c, 9);
    case REG_PRIMASK: return c->primask;
    case REG_BASEPRI: return c->basepri;
    case REG_FAULTMASK: return c->faultmask;
    default: return c->control;
    }
}

void cpu_set(struct cpu *c, enum cpu_register n, uint32_t v)
{
    if (n < REG_PC) {
        c->r[n] = v;
    } else if (n >= REG_S0) {
        *(n == REG_FPSCR ? &c->fpu.scr : &c->fpu.s[n - REG_S0]) =
            n == REG_FPSCR ? v & FPSCR_BITS : v;
    } else if (n == REG_PC) {
        if (c->pc != (v & ~1u))
            c->fault = 0;                   /* the fault it halted for is off */
        c->pc = v & ~1u;
    } else if (n == REG_XPSR) {
        set_flags(c, v);
        c->ge = v >> 16 & 15;
    } else {
        static const uint8_t special[] = { 8, 9, 16, 17, 19, 20 };
        msr(c, special[n - REG_MSP], v, 0);
    }
}

bool cpu_read(struct cpu *c, uint32_t addr, uint8_t *to, uint32_t n)
{
    const uint8_t *p = guest_ptr(c->m, addr, n);
    if (p) {
        memcpy(to, p, n);
        return true;
    }
    for (uint32_t size; n; addr += size, to += size, n -= size) {
        if (addr >> 20 != 0xe00 && !is_io(c->m, addr) && addr >= c->m->rom_size)
            return false;
        size = !(addr & 3) && n >= 4 ? 4 : !(addr & 1) && n >= 2 ? 2 : 1;
        uint32_t v = slow_read(c, addr, size);
        memcpy(to, &v, size);
    }
    return true;
}

bool cpu_write(struct cpu *c, uint32_t addr, const uint8_t *from, uint32_t n)
{
    uint8_t *p = guest_ptr(c->m, addr, n);
    if (p) {
        memcpy(p, from, n);
        guest_wrote(c->m, addr, n);
        return true;
    }
    for (uint32_t size; n; addr += size, from += size, n -= size) {
        if (addr >> 20 != 0xe00 && !is_io(c->m, addr))
            return false;
        size = !(addr & 3) && n >= 4 ? 4 : !(addr & 1) && n >= 2 ? 2 : 1;
        slow_write(c, addr, get(from, size), size);
    }
    return true;
}

void cpu_run(struct cpu *c, uint64_t until)
{
    struct machine *m = c->m;
    if (c->fault)                           /* the debugger has seen it */
        take_fault(c);
    uint64_t at = now(c);

    while (at >> NS_SHIFT < until && !m->stop) {
        bool step = c->debug && c->debug->step;
        if (step)
            c->asleep = false;
        m->now = at >> NS_SHIFT;
        if (m->next_event <= m->now)
            m->run_events(m);
        if (m->clock_changed) {
            m->clock_changed = false;
            set_clock(c);
        }
        if (c->systick_ctrl & 1 && c->systick_load && at >= c->systick_at) {
            c->systick_ctrl |= 0x10000;
            if (c->systick_ctrl & 2)
                set_bit(c->pending, SYSTICK, true);
            c->systick_at += systick_period(c, c->systick_load + 1);
            c->recheck = true;
        }
        if (m->irq_changed)
            set_level(c);
        if (m->stop)
            break;

        uint64_t begin = cycles_now(c);
        c->left = 0;
        c->time = at;
        c->cycle = begin;
        if ((c->recheck || c->asleep) && !step) {
            unsigned e = most_urgent(c);
            c->recheck = false;
            /* WFI wakes for what PRIMASK holds back, too */
            uint32_t mask = c->primask;
            c->primask = 0;
            bool wakes = e && group_priority(c, priority_of(c, e)) < current_priority(c);
            c->primask = mask;
            if (wakes)
                c->asleep = false;
            if (wakes && group_priority(c, priority_of(c, e)) < current_priority(c)) {
                take(c, e);
                if (m->stop)
                    break;
            }
        }
        if (c->called && !step) {
            take_call(c);
            if (m->stop)
                break;
        }
        wake_time(c, until);
        if (c->asleep) {
            if (c->time > at) {
                c->idle += c->time - at;
                c->cycle = begin + (c->time - at) / c->per_cycle;
            } else {
                c->time = at;
            }
            c->left = 0;
            at = c->time;
            continue;
        }
        int64_t taken = -c->left;           /* cycles take() used */
        int64_t cycles = c->time > at && !step ? (int64_t)((c->time - at) / c->per_cycle) + 1 : 1;
        c->time = at + (uint64_t)cycles * c->per_cycle;
        c->cycle = begin + (uint64_t)cycles;
        c->left = cycles - taken;
        c->leave = false;
        if (step)
            one_instruction(c);
        else if (c->left > 0)
            run_slice(c);
        if (c->exc_return) {
            uint32_t how = c->exc_return;
            c->exc_return = 0;
            return_from_exception(c, how);
        }
        if (c->debug && halts(c)) {
            c->debug->step = false;
            at = now(c);
            break;
        }
        if (c->fault)
            take_fault(c);
        at = now(c);
    }
    m->now = at >> NS_SHIFT;
}

/* ---- setting up ---- */
static void region_new(struct region *g, uint8_t *mem, uint32_t base, uint32_t size)
{
    if (!mem)
        return;
    g->mem = mem;
    g->base = base;
    g->size = size;
    /* past the end: ops a straight run off it lands on */
    g->ops = (struct op *)calloc(size / 2 + 4, sizeof *g->ops) + 1;
    g->has_ops = calloc((size >> PAGE_SHIFT) + 2, 1);
}

struct cpu *cpu_new(struct machine *m)
{
    struct cpu *c = calloc(1, sizeof *c);
    c->m = m;
    region_new(&c->ram, m->ram, m->ram_base, m->ram_size);
    region_new(&c->ram2, m->ram2, m->ram2_base, m->ram2_size);
    region_new(&c->flash, m->flash, m->flash_base, m->flash_size);
    m->core = c;
    m->written = written;
    cpu_reset(c);
    return c;
}

static void region_free(struct region *g)
{
    if (g->ops)
        free(g->ops - 1);
    free(g->has_ops);
}

void cpu_free(struct cpu *c)
{
    region_free(&c->ram);
    region_free(&c->ram2);
    region_free(&c->flash);
    free(c->debug);
    free(c);
}

void cpu_reset(struct cpu *c)
{
    struct machine *m = c->m;
    struct cpu old = *c;

    memset(c, 0, sizeof *c);
    c->m = m;
    c->ram = old.ram;
    c->ram2 = old.ram2;
    c->flash = old.flash;
    c->debug = old.debug;
    c->instructions = old.instructions;
    c->idle = old.idle;
    c->time = m->now << NS_SHIFT;
    drop_code(&c->ram, 0, c->ram.size);
    if (c->ram2.size)
        drop_code(&c->ram2, 0, c->ram2.size);
    c->r[13] = m->sp;
    c->r[14] = m->lr;
    c->pc = m->entry & ~1u;
    c->z = 1;
    c->vtor = m->vtor;
    c->primask = 1;
    c->ccr = 0x200;
    memset(c->priority + SYSTICK, m->irq_priority, sizeof c->priority - SYSTICK);
    c->fpccr = ASPEN | LSPEN;
    c->enabled[0] = 1u << NMI | 1u << HARDFAULT | 1u << SVCALL | 1u << DEBUGMON |
                    1u << PENDSV | 1u << SYSTICK;
    c->recheck = true;
    m->irq_changed = true;
    set_clock(c);
}

void cpu_interrupt(struct cpu *c, uint32_t function, uint32_t r0, uint32_t r1)
{
    c->called = true;
    c->call[0] = function;
    c->call[1] = r0;
    c->call[2] = r1;
}

uint64_t cpu_instructions(const struct cpu *c) { return c->instructions; }
uint64_t cpu_idle(const struct cpu *c) { return c->idle >> NS_SHIFT; }

void cpu_registers(const struct cpu *c, uint32_t r[17])
{
    memcpy(r, c->r, 15 * 4);
    r[15] = c->pc;
    r[16] = psr(c);
}
