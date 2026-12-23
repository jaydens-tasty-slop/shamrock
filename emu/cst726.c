/* SPDX-License-Identifier: GPL-2.0-or-later */
/* As far as Rockbox's touch-yp3.c uses it: a register pointer, a report at
 * 0, and the sleep command. */
#include <stdlib.h>
#include "cst726.h"

enum { DOWN = 0, HELD = 2 };                /* a report's event */
#define POWER_MODE  0xa5
#define SLEEP       0x03

struct cst726 {
    struct i2c_device bus;                  /* first */
    uint8_t reg;
    bool pointer;                           /* the next byte sets reg */
    bool in_reset, asleep;
    bool down, reported;
    int x, y;
};

static bool start(struct i2c_device *d, bool read)
{
    struct cst726 *c = (struct cst726 *)d;
    c->pointer = !read;
    return !c->in_reset && !c->asleep;
}

static void write(struct i2c_device *d, uint8_t byte)
{
    struct cst726 *c = (struct cst726 *)d;
    if (c->pointer) {
        c->reg = byte;
        c->pointer = false;
        return;
    }
    if (c->reg == POWER_MODE && byte == SLEEP)
        c->asleep = true;
    c->reg++;
}

static uint8_t read(struct i2c_device *d)
{
    struct cst726 *c = (struct cst726 *)d;
    int event;
    switch (c->reg++) {
    case 2: return c->down;                 /* fingers */
    case 3:
        event = c->reported ? HELD : DOWN;
        c->reported = c->down;
        return c->down ? event << 6 | c->x >> 8 : 0;
    case 4: return c->down ? c->x : 0;
    case 5: return c->down ? c->y >> 8 : 0;
    case 6: return c->down ? c->y : 0;
    case 0xa6: return 0x14;                 /* the version a real one gave */
    }
    return 0;                               /* and its chip ID, 0xa8 */
}

struct i2c_device *cst726_new(void)
{
    struct cst726 *c = calloc(1, sizeof *c);
    c->bus = (struct i2c_device){ .address = 0x15, .start = start, .write = write,
                                  .read = read };
    return &c->bus;
}

void cst726_touch(struct i2c_device *d, int x, int y, bool down)
{
    struct cst726 *c = (struct cst726 *)d;
    if (!down)
        c->reported = false;
    c->down = down;
    c->x = x & 0xfff;
    c->y = y & 0xfff;
}

void cst726_reset(struct i2c_device *d, bool high)
{
    struct cst726 *c = (struct cst726 *)d;
    c->in_reset = !high;
    if (high)
        c->asleep = false;
}
