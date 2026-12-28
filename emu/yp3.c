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

/* The YP3-C, a clip player: no Up and Down; M, the volume keys, Left and
 * Right on the ladder, the lowest level held counts (levels measured) */
static const struct { const char *name; unsigned level; } clip_keys[] = {
    { "m", 0x037 }, { "volup", 0x516 }, { "voldown", 0x810 },
    { "left", 0xabb }, { "right", 0xd74 },
};
enum { CLIP_KEYS = sizeof clip_keys / sizeof *clip_keys };

static unsigned clip_adc(struct sl6801 *s, unsigned channel)
{
    for (unsigned i = 0; channel == 1 && i < CLIP_KEYS; i++)
        if (*sl6801_keys(s) >> i & 1)
            return clip_keys[i].level;
    return 0xfff;
}

static bool clip_pad(struct sl6801 *s, unsigned bank, unsigned pin, int pull)
{
    (void)s, (void)bank, (void)pin;
    return pull > 0;
}

static void clip_key(struct sl6801 *s, const char *name, bool down)
{
    uint32_t *k = sl6801_keys(s);
    if (!strcmp(name, "select"))
        sl6801_pmu_key(s, down);
    for (unsigned i = 0; i < CLIP_KEYS; i++)
        if (!strcmp(name, clip_keys[i].name))
            *k = down ? *k | 1u << i : *k & ~(1u << i);
}

struct machine *yp3c_new(uint8_t *flash, uint32_t flash_size, struct sdcard *card)
{
    static struct sl6801_board yp3c;
    yp3c = yp3;
    yp3c.stock_firm_len = 0x192868;
    yp3c.adc = clip_adc;
    yp3c.pad = clip_pad;
    yp3c.key = clip_key;
    struct sl6801 *s = sl6801_new(&yp3c, flash, flash_size, card);
    sl6801_attach_i2c(s, rda5807_new(sl6801_machine(s)));
    return sl6801_machine(s);
}

/* The YP3-A2 (rockbox issue 65). From its stock firmware (F-0324 to F-0326):
 * the panel's reset on GPIO1.4 and GPIO1.10 low, taken here as its chip
 * select. The key levels are measured, but for Up + Left; the card on one line
 * is the worse of two guesses. */
static unsigned yp3a2_adc(struct sl6801 *s, unsigned channel)
{
    uint32_t k = *sl6801_keys(s);
    if (channel != 1)
        return 0xfff;
    return k & RIGHT ? 0x053 : (k & (UP | LEFT)) == (UP | LEFT) ? 0x378 :
           k & LEFT ? 0x3fa : k & UP ? 0xa17 : k & DOWN ? 0xbeb : 0xfff;
}

struct machine *yp3a2_new(uint8_t *flash, uint32_t flash_size, struct sdcard *card)
{
    static struct sl6801_board yp3a2;
    yp3a2 = yp3;
    yp3a2.col_offset = yp3a2.row_offset = 0;
    yp3a2.stock_firm_len = 0x1cb8c0;
    yp3a2.panel_reset = 32 + 4;
    yp3a2.panel_select = 32 + 10;
    yp3a2.card_one_line = true;
    yp3a2.adc = yp3a2_adc;
    yp3a2.pad = clip_pad;
    struct sl6801 *s = sl6801_new(&yp3a2, flash, flash_size, card);
    sl6801_attach_i2c(s, rda5807_new(sl6801_machine(s)));
    return sl6801_machine(s);
}

struct machine *yp3_new(uint8_t *flash, uint32_t flash_size, struct sdcard *card)
{
    struct sl6801 *s = sl6801_new(&yp3, flash, flash_size, card);
    sl6801_attach_i2c(s, rda5807_new(sl6801_machine(s)));
    return sl6801_machine(s);
}
