/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The M7 board (SL6806): a 128x160 ST7735S panel on an 8-bit bus, seven
 * touch keys on an I2C chip, two volume keys on an ADC ladder and the power
 * key on the PMU. */
#include <stdlib.h>
#include <string.h>
#include "sl6801.h"

enum { PHONES = 37, CARD_SUPPLY = 36 };     /* PHONES low: plugged in */
enum { VOL_UP = 1, VOL_DOWN = 2 };

#define KEYS_ADDRESS 0x2c
/* The key chip: register 0x31's second byte has a bit per key touched. */
#define KEYS_REG 0x31
struct touch_keys {
    struct i2c_device d;            /* first */
    uint8_t down, reg;
    unsigned at;                    /* bytes since the START */
};

static bool start(struct i2c_device *d, bool read)
{
    (void)read;
    ((struct touch_keys *)d)->at = 0;
    return true;
}

static void write(struct i2c_device *d, uint8_t byte)
{
    struct touch_keys *t = (struct touch_keys *)d;
    if (t->at++ == 0)
        t->reg = byte;
}

static uint8_t read(struct i2c_device *d)
{
    struct touch_keys *t = (struct touch_keys *)d;
    return t->at++ == 1 && t->reg == KEYS_REG ? t->down : 0;
}

static unsigned adc(struct sl6801 *s, unsigned channel)
{
    uint32_t k = *sl6801_keys(s);
    if (channel != 0)
        return 0xfff;
    return k & VOL_DOWN ? 38 : k & VOL_UP ? 2790 : 0xfff;   /* measured */
}

static bool pad(struct sl6801 *s, unsigned bank, unsigned pin, int pull)
{
    (void)s;
    return bank * 32 + pin != PHONES && pull > 0;
}

static void key(struct sl6801 *s, const char *name, bool down)
{
    static const char *const touch[] = { "down", "left", "up", "select", "right",
                                         "menu", "back" };
    struct touch_keys *t = (struct touch_keys *)sl6801_i2c(s, KEYS_ADDRESS);
    uint32_t *k = sl6801_keys(s);
    uint32_t bit = !strcmp(name, "volup") ? VOL_UP :
                   !strcmp(name, "voldown") ? VOL_DOWN : 0;
    if (!strcmp(name, "power"))
        sl6801_pmu_key(s, down);
    *k = down ? *k | bit : *k & ~bit;
    for (unsigned i = 0; i < sizeof touch / sizeof *touch; i++)
        if (!strcmp(name, touch[i]))
            t->down = down ? t->down | 1u << i : t->down & ~(1u << i);
}

static const struct sl6801_board m7 = {
    .sl6806 = true,
    .width = 128, .height = 160,
    .lcd_byte_ns = 83, .lcd_div = 8,    /* measured: a frame in 3.7 ms */
    .firm = 0xc000,
    .sp = 0x0083a208u,                  /* measured */
    .card_supply = CARD_SUPPLY,
    .adc = adc, .pad = pad, .key = key,
};

struct machine *m7_new(uint8_t *flash, uint32_t flash_size, struct sdcard *card)
{
    struct sl6801 *s = sl6801_new(&m7, flash, flash_size, card);
    struct touch_keys *t = calloc(1, sizeof *t);
    t->d = (struct i2c_device){ .address = KEYS_ADDRESS, .start = start, .write = write,
                                .read = read };
    sl6801_attach_i2c(s, &t->d);
    return sl6801_machine(s);
}
