/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The Tengsen TS28 board: a 240x320 panel, a two-finger touch panel, five keys
 * on a resistor ladder and the on/off key. */
#include <string.h>
#include "ft5x06.h"
#include "lark.h"
#include "panel.h"

enum { PIN_PANEL_RESET = 5, PIN_TOUCH_INT = 26, PIN_TOUCH_RESET = 27, PIN_TE = 35,
       PIN_BACKLIGHT = 55, PIN_SD_DETECT = 64, PIN_PHONES = 63 };
enum { ADC_BATTERY = 1, ADC_KEYS = 5 };
#define BATTERY_MV      3990u
#define REPORT_NS       10000000u   /* between a held touch's reports; a guess */

/* measured on the player */
static const struct { const char *name; unsigned level; } ladder[] = {
    { "back", 0x0000 }, { "play", 0x083c }, { "menu", 0x1084 },
    { "voldown", 0x18f4 }, { "volup", 0x2140 },
};
#define KEYS (sizeof ladder / sizeof *ladder)

static unsigned adc(struct lark *l, unsigned channel)
{
    if (channel == ADC_BATTERY)
        return BATTERY_MV * 16384 / 4800;
    if (channel == ADC_KEYS)
        for (unsigned i = 0; i < KEYS; i++)
            if (*lark_keys(l) & 1u << i)
                return ladder[i].level;
    return 0x31c0;
}

static bool pin(struct lark *l, unsigned n)
{
    if (n == PIN_SD_DETECT)
        return !lark_machine(l)->card;
    return n != PIN_PHONES;         /* low: a plug in the jack */
}

static void out(struct lark *l, unsigned n, bool high)
{
    if (n == PIN_TOUCH_RESET)
        ft5x06_reset(lark_i2c(l), high);
}

static void key(struct lark *l, const char *name, bool down)
{
    if (!strcmp(name, "power"))
        lark_pmu_key(l, down);
    for (unsigned i = 0; i < KEYS; i++)
        if (!strcmp(name, ladder[i].name))
            *lark_keys(l) = down ? *lark_keys(l) | 1u << i : *lark_keys(l) & ~(1u << i);
}

/* Each report pulls INT low for a moment. */
static void report(struct lark *l)
{
    lark_pin_edge(l, PIN_TOUCH_INT, false);
    lark_board_timer(l, ft5x06_fingers(lark_i2c(l))
                        ? lark_machine(l)->now + REPORT_NS : NEVER, report);
}

static void touch(struct machine *m, int id, int x, int y, bool down)
{
    struct lark *l = (struct lark *)m;
    if (id < 0)
        return;
    ft5x06_touch(lark_i2c(l), id, x, y, down);
    lark_board_timer(l, m->now, report);
}

static const struct lark_board ts28 = {
    .width = 240, .height = 320, .te_period_us = 20360, .te_high_us = 65,
    .pin_te = PIN_TE, .pin_panel_reset = PIN_PANEL_RESET,
    .pin_backlight = PIN_BACKLIGHT, .pwm_backlight = 6,
    .adc = adc, .pin = pin, .out = out, .key = key,
};

struct machine *ts28_new(uint8_t *flash, uint32_t flash_size, struct sdcard *card)
{
    struct lark *l = lark_new(&ts28, flash, flash_size, card);
    lark_attach_i2c(l, ft5x06_new(0x62));
    lark_machine(l)->touch = touch;
    return lark_machine(l);
}
