/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The YP3 board: a 128x160 GC9106 panel, Up and Down on the ADC key ladder,
 * Left and Right on GPIO3.12, the centre key on the PMU. */
#include <string.h>
#include "rda5807.h"
#include "sl6801.h"

enum { UP = 1, DOWN = 2, LEFT = 4, RIGHT = 8 };

static unsigned adc(struct sl6801 *s, unsigned channel)
{
    uint32_t k = *sl6801_keys(s);
    if (channel != 1)
        return 0xfff;
    return k & DOWN ? 0x023 : k & UP ? 0x791 : 0xe74;   /* measured */
}

static bool pad(struct sl6801 *s, unsigned bank, unsigned pin, int pull)
{
    uint32_t k = *sl6801_keys(s);
    if (bank == 3 && pin == 12 && k & RIGHT)
        return false;
    if (bank == 3 && pin == 12 && k & LEFT)
        return true;
    return pull > 0;
}

static void key(struct sl6801 *s, const char *name, bool down)
{
    static const char *const names[] = { "up", "down", "left", "right" };
    uint32_t *k = sl6801_keys(s);
    if (!strcmp(name, "select"))
        sl6801_pmu_key(s, down);
    for (unsigned i = 0; i < 4; i++)
        if (!strcmp(name, names[i]))
            *k = down ? *k | 1u << i : *k & ~(1u << i);
}

static const struct sl6801_board yp3 = {
    .width = 128, .height = 160, .col_offset = 2, .row_offset = 1,
    .normal_inverted = true,
    .lcd_byte_ns = 127, .lcd_div = 6,   /* measured: a 128x160 frame in 5.2 ms */
    .backlight_pwm = 3,
    .firm = 0xe000,
    .stock_firm_len = 0x192b18,
    .adc = adc, .pad = pad, .key = key,
};

struct machine *yp3_new(uint8_t *flash, uint32_t flash_size, struct sdcard *card)
{
    struct sl6801 *s = sl6801_new(&yp3, flash, flash_size, card);
    sl6801_attach_i2c(s, rda5807_new(sl6801_machine(s)));
    return sl6801_machine(s);
}
