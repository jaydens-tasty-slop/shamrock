/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The D30 board (SL6806): a 240x296 NV3030B panel on a quad-SPI-style bus, a
 * touch chip on the second I2C bus that reports as the YP3-T28M's does, Vol+
 * and Vol- on an ADC ladder, and Power on the PMU. */
#include <string.h>
#include "cst726.h"
#include "sl6801.h"

enum { VOL_UP = 1, VOL_DOWN = 2 };
enum { PHONES = 44, TOUCH_RESET = 48, CARD_IN = 49, PANEL_RESET = 39 };

static unsigned adc(struct sl6801 *s, unsigned channel)
{
    uint32_t k = *sl6801_keys(s);
    if (channel != 0)
        return 0xfff;
    /* the middle of the driver's bands */
    return k & VOL_DOWN ? 256 : k & VOL_UP ? 2096 : 0xfff;
}

static bool pad(struct sl6801 *s, unsigned bank, unsigned pin, int pull)
{
    unsigned n = bank * 32 + pin;
    (void)s;
    /* GUESS: PHONES low is plugged in, as on the YP4 */
    return n != PHONES && n != CARD_IN && pull > 0;
}

static void out(struct sl6801 *s, unsigned bank, uint32_t pins, bool high)
{
    if (bank == TOUCH_RESET / 32 && pins >> TOUCH_RESET % 32 & 1)
        cst726_reset(sl6801_i2c(s, CST726_ADDRESS), high);
}

static void key(struct sl6801 *s, const char *name, bool down)
{
    uint32_t *k = sl6801_keys(s);
    uint32_t bit = !strcmp(name, "volup") ? VOL_UP :
                   !strcmp(name, "voldown") ? VOL_DOWN : 0;
    if (!strcmp(name, "power"))
        sl6801_pmu_key(s, down);
    *k = down ? *k | bit : *k & ~bit;
}

static void touch(struct machine *m, int id, int x, int y, bool down)
{
    if (id == 0)                    /* the chip reports one finger */
        cst726_touch(sl6801_i2c((struct sl6801 *)m, CST726_ADDRESS), x, y, down);
}

static const struct sl6801_board d30 = {
    .sl6806 = true,
    .width = 240, .height = 296, .row_offset = 12,
    .normal_inverted = true,            /* its init list turns it over; the player's picture is right */
    .panel_reset = PANEL_RESET, .lcd_quad = true, .backlight_pwm = 3,
    .lcd_byte_ns = 107, .lcd_div = 10,  /* measured: a frame in 15.2 ms */
    .te_period_us = 16700,          /* a guess until it is measured */
    .firm = 0x10000,
    .corner_radius = 66,            /* Rockbox's LCD_CORNER_RADIUS (config/d30.h) */
    .i2c_bus = 1,
    .adc = adc, .pad = pad, .out = out, .key = key,
};

struct machine *d30_new(uint8_t *flash, uint32_t flash_size, struct sdcard *card)
{
    struct sl6801 *s = sl6801_new(&d30, flash, flash_size, card);
    struct machine *m = sl6801_machine(s);
    sl6801_attach_i2c(s, cst726_new());
    m->touch = touch;
    return m;
}
