/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The Tengsen boards: the TS17, a 128x160 panel and eight keys, and the TS28, a
 * 240x320 panel, a two-finger touch panel and six keys. All keys but the on/off
 * key and the TS17's Vol+ are on one resistor ladder. */
#include <string.h>
#include "ft5x06.h"
#include "lark.h"
#include "panel.h"
#include "rda5807.h"

enum { PIN_PANEL_RESET = 5, PIN_TE = 35, PIN_BACKLIGHT = 55, PIN_SD_DETECT = 64 };
enum { TS17_VOLUP = 27 };
enum { TS28_TOUCH_INT = 26, TS28_TOUCH_RESET = 27, TS28_PHONES = 63 };
enum { ADC_BATTERY = 1, ADC_KEYS = 5 };
#define BATTERY_MV      3990u
#define NO_KEY          0x31c0u
#define REPORT_NS       10000000u   /* between a held touch's reports; a guess */

/* The ladder's steps, measured on the players: the lowest key held counts */
struct step { const char *name; unsigned level; };
static const struct step ts17_ladder[] = {
    { "left", 0x0000 }, { "select", 0x083c }, { "up", 0x1078 },
    { "right", 0x18e0 }, { "down", 0x211c }, { "voldown", 0x2954 }, { NULL, NO_KEY },
};
static const struct step ts28_ladder[] = {
    { "back", 0x0000 }, { "play", 0x083c }, { "menu", 0x1084 },
    { "voldown", 0x18f4 }, { "volup", 0x2140 }, { NULL, NO_KEY },
};
#define VOLUP_KEY   (1u << 31)      /* the TS17's, in lark_keys() beside the steps */

static unsigned adc(struct lark *l, unsigned channel, const struct step *s)
{
    if (channel == ADC_BATTERY)
        return BATTERY_MV * 16384 / 4800;
    if (channel == ADC_KEYS)
        for (uint32_t keys = *lark_keys(l); s->name && !(keys & 1); keys >>= 1)
            s++;
    else
        return NO_KEY;
    return s->level;
}

static void set_key(struct lark *l, uint32_t key, bool down)
{
    *lark_keys(l) = down ? *lark_keys(l) | key : *lark_keys(l) & ~key;
}

static void press(struct lark *l, const char *name, bool down, const struct step *s)
{
    if (!strcmp(name, "power"))
        lark_pmu_key(l, down);
    for (uint32_t key = 1; s->name; s++, key <<= 1)
        if (!strcmp(name, s->name))
            set_key(l, key, down);
}

static unsigned ts17_adc(struct lark *l, unsigned channel)
{
    return adc(l, channel, ts17_ladder);
}

static bool ts17_pin(struct lark *l, unsigned n)
{
    if (n == PIN_SD_DETECT)
        return !lark_machine(l)->card;
    return n != TS17_VOLUP || !(*lark_keys(l) & VOLUP_KEY);
}

static void ts17_out(struct lark *l, unsigned n, bool high)
{
    (void)l, (void)n, (void)high;
}

static void ts17_key(struct lark *l, const char *name, bool down)
{
    press(l, name, down, ts17_ladder);
    if (!strcmp(name, "volup"))
        set_key(l, VOLUP_KEY, down);
}

static unsigned ts28_adc(struct lark *l, unsigned channel)
{
    return adc(l, channel, ts28_ladder);
}

static bool ts28_pin(struct lark *l, unsigned n)
{
    if (n == PIN_SD_DETECT)
        return !lark_machine(l)->card;
    return n != TS28_PHONES;        /* low: a plug in the jack */
}

static void ts28_out(struct lark *l, unsigned n, bool high)
{
    if (n == TS28_TOUCH_RESET)
        ft5x06_reset(lark_i2c(l, FT5X06_ADDRESS), high);
}

static void ts28_key(struct lark *l, const char *name, bool down)
{
    press(l, name, down, ts28_ladder);
}

/* Each report pulls INT low for a moment. */
static void report(struct lark *l)
{
    lark_pin_edge(l, TS28_TOUCH_INT, false);
    lark_board_timer(l, ft5x06_fingers(lark_i2c(l, FT5X06_ADDRESS))
                        ? lark_machine(l)->now + REPORT_NS : NEVER, report);
}

static void ts28_touch(struct machine *m, int id, int x, int y, bool down)
{
    struct lark *l = (struct lark *)m;
    if (id < 0)
        return;
    ft5x06_touch(lark_i2c(l, FT5X06_ADDRESS), id, x, y, down);
    lark_board_timer(l, m->now, report);
}

#define TENGSEN .pin_te = PIN_TE, .pin_panel_reset = PIN_PANEL_RESET, \
                .pin_backlight = PIN_BACKLIGHT, .pwm_backlight = 6

/* The panels' TE: measured */
static const struct lark_board ts17 = {
    TENGSEN, .width = 128, .height = 160, .te_period_us = 16600, .te_high_us = 3600,
    .adc = ts17_adc, .pin = ts17_pin, .out = ts17_out, .key = ts17_key,
};
static const struct lark_board ts28 = {
    TENGSEN, .width = 240, .height = 320, .te_period_us = 20360, .te_high_us = 65,
    .adc = ts28_adc, .pin = ts28_pin, .out = ts28_out, .key = ts28_key,
};

struct machine *ts17_new(uint8_t *flash, uint32_t flash_size, struct sdcard *card)
{
    struct lark *l = lark_new(&ts17, flash, flash_size, card);
    lark_attach_i2c(l, rda5807_new(lark_machine(l)));
    return lark_machine(l);
}

struct machine *ts28_new(uint8_t *flash, uint32_t flash_size, struct sdcard *card)
{
    struct lark *l = lark_new(&ts28, flash, flash_size, card);
    lark_attach_i2c(l, ft5x06_new(0x62));
    lark_attach_i2c(l, rda5807_new(lark_machine(l)));
    lark_machine(l)->touch = ts28_touch;
    return lark_machine(l);
}
