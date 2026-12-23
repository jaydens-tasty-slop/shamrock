/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The YP4 board (SL6806): a 240x296 GC9307 panel, six keys on two ADC
 * ladders, the centre key, which is also the power key, on the PMU. */
#include <string.h>
#include "sl6801.h"

enum { PHONES = 37 };               /* low: plugged in */

/* The ladders' keys; the levels are the middle of the driver's bands. */
static const struct { const char *name; unsigned channel, level; } ladder[] = {
    { "menu", 0, 500 }, { "back", 0, 1900 }, { "up", 0, 3350 },
    { "down", 9, 400 }, { "left", 9, 1800 }, { "right", 9, 3350 },
};
enum { KEYS = sizeof ladder / sizeof *ladder };

static unsigned adc(struct sl6801 *s, unsigned channel)
{
    for (unsigned i = 0; i < KEYS; i++)
        if (ladder[i].channel == channel && *sl6801_keys(s) >> i & 1)
            return ladder[i].level;
    return 0xfff;
}

static bool pad(struct sl6801 *s, unsigned bank, unsigned pin, int pull)
{
    (void)s;
    return bank * 32 + pin != PHONES && pull > 0;
}

static void key(struct sl6801 *s, const char *name, bool down)
{
    uint32_t *k = sl6801_keys(s);
    if (!strcmp(name, "select"))
        sl6801_pmu_key(s, down);
    for (unsigned i = 0; i < KEYS; i++)
        if (!strcmp(name, ladder[i].name))
            *k = down ? *k | 1u << i : *k & ~(1u << i);
}

static const struct sl6801_board yp4 = {
    .sl6806 = true,
    .width = 240, .height = 296,
    .corner_radius = 64,            /* Rockbox's LCD_CORNER_RADIUS (config/yp4.h) */
    .lcd_byte_ns = 125, .lcd_div = 3,   /* measured: a frame in 18.1 ms */
    .firm = 0x10000,
    .adc = adc, .pad = pad, .key = key,
};

struct machine *yp4_new(uint8_t *flash, uint32_t flash_size, struct sdcard *card)
{
    return sl6801_machine(sl6801_new(&yp4, flash, flash_size, card));
}
