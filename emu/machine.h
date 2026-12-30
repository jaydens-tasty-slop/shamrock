/* SPDX-License-Identifier: GPL-2.0-or-later */
/* What a CPU core and a player's hardware say to each other. The hardware
 * (SoC, board) is plain C with no knowledge of the core that runs it; the
 * core maps RAM and flash itself and sends everything else to io_read and
 * io_write. Time is guest nanoseconds. */
#ifndef SHAMROCK_MACHINE_H
#define SHAMROCK_MACHINE_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define NEVER UINT64_MAX
#define ROM_UNKNOWN UINT32_MAX

enum stop_reason { RUNNING, STOP_POWER_OFF, STOP_DOWNLOAD_MODE, STOP_WATCHDOG,
                   STOP_REBOOT, STOP_FAULT };

struct machine {
    /* memory the core runs from */
    uint8_t *ram;   uint32_t ram_base, ram_size;
    uint32_t ram_alias;             /* another address of the same RAM, or 0 */
    uint8_t *ram2;  uint32_t ram2_base, ram2_size;  /* a second one, or NULL */
    uint8_t *flash; uint32_t flash_base, flash_size;
    /* the state the core starts in */
    uint32_t entry, sp, lr, vtor, cpuid;
    unsigned irqs;
    uint8_t *pmu;                   /* the PMU's 256 registers, or NULL */
    uint8_t irq_priority;           /* of each interrupt and SysTick, as the boot ROM leaves it */
    uint32_t systick_ref_hz;        /* the external SysTick clock */
    uint32_t io_base, io_size, io2_base, io2_size;  /* what io_read answers */
    /* The boot ROM at address 0, which Shamrock doesn't have: it reads as 0.
     * On the player a read through NULL lands there and doesn't fault. */
    uint32_t rom_size;
    /* A call into it: does what the routine does, given r0 to r3, and answers
     * the time it takes (ns) or ROM_UNKNOWN. NULL: the call faults. */
    uint32_t (*rom_call)(struct machine *, uint32_t addr, const uint32_t *r);

    /* set by the core: guest time now (ns), and an interrupt line's level */
    uint64_t now;
    uint32_t irq_level[8];
    bool irq_changed;

    /* set by the hardware */
    uint32_t cpu_hz;                /* follows the clock registers */
    uint32_t flash_fetch_ns;        /* one uncached 32-bit flash fetch */
    unsigned cpu_percent;           /* the host's doing: below 100 the CPU alone is slower */
    bool clock_changed;             /* any of those did */
    uint64_t next_event;            /* when to call run_events */
    enum stop_reason stop;

    uint32_t (*io_read)(struct machine *, uint32_t addr, unsigned size);
    void (*io_write)(struct machine *, uint32_t addr, uint32_t v, unsigned size);
    void (*run_events)(struct machine *);
    void (*reset)(struct machine *);
    void (*free)(struct machine *);
    void (*key)(struct machine *, const char *name, bool down);
    void (*touch)(struct machine *, int id, int x, int y, bool down);

    /* the core's: guest memory was written behind its back (guest_wrote) */
    void (*written)(void *core, uint32_t addr, uint32_t n);
    void *core;

    /* An undefined instruction was reached: true if that did what the
     * function there does (r: the registers), and it returns. NULL: a fault. */
    bool (*trap)(struct machine *, uint32_t addr, uint32_t *r);

    struct mic *mic;                /* the host's: what the microphone hears; NULL: nothing */

    /* outputs */
    struct panel *panel;
    struct sdcard *card;
    struct usb_port *usb;           /* NULL: not modelled */
    struct btc *bt;                 /* its Bluetooth controller; NULL: the same */
    unsigned brightness;            /* 0..100 */
    bool mic_on;                    /* it records from its microphone */
    void (*audio)(void *ctx, const int16_t *stereo, unsigned frames, unsigned rate);
    void (*log)(void *ctx, const char *text);
    void *ctx;
    int64_t wall_epoch;             /* the clock at guest time 0, s since 1970,
                                       local time */
};

static inline void irq_line(struct machine *m, unsigned n, bool level)
{
    uint32_t bit = 1u << (n & 31), old = m->irq_level[n >> 5];
    m->irq_level[n >> 5] = level ? old | bit : old & ~bit;
    if (m->irq_level[n >> 5] != old)
        m->irq_changed = true;
}

/* An address in ram_alias's view as the one in ram's. */
static inline uint32_t unalias(const struct machine *m, uint32_t addr)
{
    return m->ram_alias && addr - m->ram_alias < m->ram_size
           ? addr - m->ram_alias + m->ram_base : addr;
}

/* Guest memory for DMA: a pointer to n bytes at addr, or NULL. */
static inline uint8_t *guest_ptr(struct machine *m, uint32_t addr, uint32_t n)
{
    addr = unalias(m, addr);
    if (addr - m->ram_base < m->ram_size && n <= m->ram_size - (addr - m->ram_base))
        return m->ram + (addr - m->ram_base);
    if (addr - m->ram2_base < m->ram2_size &&
        n <= m->ram2_size - (addr - m->ram2_base))
        return m->ram2 + (addr - m->ram2_base);
    if (addr - m->flash_base < m->flash_size &&
        n <= m->flash_size - (addr - m->flash_base))
        return m->flash + (addr - m->flash_base);
    return NULL;
}

static inline void guest_wrote(struct machine *m, uint32_t addr, uint32_t n)
{
    if (m->written)
        m->written(m->core, addr, n);
}

void machine_log(struct machine *m, const char *fmt, ...)
    __attribute__((format(printf, 2, 3)));

/* A player: takes the whole flash's image and an SD card (NULL: none), and
 * keeps both. */
struct machine *yp3_new(uint8_t *flash, uint32_t flash_size, struct sdcard *card);
struct machine *yp3c_new(uint8_t *flash, uint32_t flash_size, struct sdcard *card);
struct machine *yp3a2_new(uint8_t *flash, uint32_t flash_size, struct sdcard *card);
struct machine *yp3t28m_new(uint8_t *flash, uint32_t flash_size, struct sdcard *card);
struct machine *yp4_new(uint8_t *flash, uint32_t flash_size, struct sdcard *card);
struct machine *m7_new(uint8_t *flash, uint32_t flash_size, struct sdcard *card);
struct machine *d30_new(uint8_t *flash, uint32_t flash_size, struct sdcard *card);
struct machine *ts17_new(uint8_t *flash, uint32_t flash_size, struct sdcard *card);
struct machine *ts28_new(uint8_t *flash, uint32_t flash_size, struct sdcard *card);

/* The SoC's: frees the machine; and as after a reset, RAM and registers. */
static inline void machine_free(struct machine *m) { m->free(m); }
static inline void machine_reset(struct machine *m) { m->reset(m); }
#endif
