/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The YP3-T28M board: the YP3's chip with a 240x320 ST7789-family panel, a
 * CST726 touch chip, Vol+ and Vol- on the ADC key ladder, and Power on the
 * PMU. */
#include <string.h>
#include "cst726.h"
#include "panel.h"
#include "rda5807.h"
#include "sl6801.h"

enum { VOL_UP = 1, VOL_DOWN = 2 };
#define TOUCH_RESET (1u << 6)       /* GPIO1.6 */

static unsigned adc(struct sl6801 *s, unsigned channel)
{
    uint32_t k = *sl6801_keys(s);
    if (channel != 1)
        return 0xfff;
    /* inside the bands Rockbox reads as each key; the levels were never
     * measured on this board */
    return k & VOL_UP ? 0x1c8 : k & VOL_DOWN ? 0x810 : 0xe74;
}

static bool pad(struct sl6801 *s, unsigned bank, unsigned pin, int pull)
{
    struct machine *m = sl6801_machine(s);
    if (bank == 1 && pin == 19)
        return panel_in_blank(m->panel, m->now);
    return pull > 0;
}

static void out(struct sl6801 *s, unsigned bank, uint32_t pins, bool high)
{
    if (bank == 1 && pins & TOUCH_RESET)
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

static const struct sl6801_board yp3t28m = {
    .width = 240, .height = 320,
    .lcd_byte_ns = 127, .lcd_div = 6,   /* measured: a 128x160 frame in 5.2 ms */
    .backlight_pwm = 3,
    .firm = 0xe000,
    .adc = adc, .pad = pad, .out = out, .key = key,
};

struct machine *yp3t28m_new(uint8_t *flash, uint32_t flash_size, struct sdcard *card)
{
    struct sl6801 *s = sl6801_new(&yp3t28m, flash, flash_size, card);
    struct machine *m = sl6801_machine(s);
    sl6801_attach_i2c(s, cst726_new());
    sl6801_attach_i2c(s, rda5807_new(m));
    m->touch = touch;
    return m;
}
