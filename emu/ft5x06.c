/* SPDX-License-Identifier: GPL-2.0-or-later */
/* As far as Rockbox's button-ts28.c uses it: a register pointer, the report
 * from register 2 on, three ID registers and hibernation. */
#include <stdlib.h>
#include <string.h>
#include "ft5x06.h"

#define FINGERS     2
#define POWER_MODE  0xa5
#define HIBERNATE   0x03

struct ft5x06 {
    struct i2c_device bus;                  /* first */
    uint8_t reg, vendor;
    bool pointer;                           /* the next byte sets reg */
    bool in_reset, asleep;
    struct finger { bool down; int x, y; } finger[FINGERS], report[FINGERS];
                                            /* report: as the read began */
};

static bool start(struct i2c_device *d, bool read)
{
    struct ft5x06 *c = (struct ft5x06 *)d;
    c->pointer = !read;
    if (read)
        memcpy(c->report, c->finger, sizeof c->report);
    return !c->in_reset && !c->asleep;
}

static void write(struct i2c_device *d, uint8_t byte)
{
    struct ft5x06 *c = (struct ft5x06 *)d;
    if (c->pointer) {
        c->reg = byte;
        c->pointer = false;
        return;
    }
    if (c->reg == POWER_MODE && byte == HIBERNATE)
        c->asleep = true;
    c->reg++;
}

unsigned ft5x06_fingers(const struct i2c_device *d)
{
    const struct ft5x06 *c = (const struct ft5x06 *)d;
    return c->finger[0].down + c->finger[1].down;
}

/* The report's points, six bytes each: event and X high, X low, id and Y
 * high, Y low, two more. The fingers that are down come first. */
static uint8_t point(const struct ft5x06 *c, unsigned n, unsigned byte)
{
    enum { HELD = 2 };
    for (unsigned id = 0; id < FINGERS; id++) {
        const struct finger *f = &c->report[id];
        if (!f->down || n--)
            continue;
        switch (byte) {
        case 0: return HELD << 6 | f->x >> 8;
        case 1: return f->x;
        case 2: return id << 4 | f->y >> 8;
        case 3: return f->y;
        }
        return 0;
    }
    return byte < 4 ? 0xff : 0;
}

static uint8_t read(struct i2c_device *d)
{
    struct ft5x06 *c = (struct ft5x06 *)d;
    uint8_t reg = c->reg++;
    if (reg == 2)
        return c->report[0].down + c->report[1].down;
    if (reg >= 3 && reg < 3 + 6 * FINGERS)
        return point(c, (reg - 3) / 6, (reg - 3) % 6);
    return reg == 0xa8 ? c->vendor : 0;
}

struct i2c_device *ft5x06_new(uint8_t vendor)
{
    struct ft5x06 *c = calloc(1, sizeof *c);
    c->bus = (struct i2c_device){ .address = FT5X06_ADDRESS, .start = start, .write = write,
                                  .read = read };
    c->vendor = vendor;
    return &c->bus;
}

void ft5x06_touch(struct i2c_device *d, unsigned finger, int x, int y, bool down)
{
    struct ft5x06 *c = (struct ft5x06 *)d;
    if (finger >= FINGERS)
        return;
    c->finger[finger].down = down;
    c->finger[finger].x = x & 0xfff;
    c->finger[finger].y = y & 0xfff;
}

void ft5x06_reset(struct i2c_device *d, bool high)
{
    struct ft5x06 *c = (struct ft5x06 *)d;
    c->in_reset = !high;
    if (high)
        c->asleep = false;
}
