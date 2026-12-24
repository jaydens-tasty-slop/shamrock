/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stdlib.h>
#include <string.h>
#include "i2c.h"

void i2c_attach(struct i2c_device **bus, struct i2c_device *d)
{
    d->next = *bus;
    *bus = d;
}

struct i2c_device *i2c_find(struct i2c_device *bus, uint8_t address)
{
    while (bus && bus->address != address)
        bus = bus->next;
    return bus;
}

struct i2c_device *i2c_start(struct i2c_device *bus, uint8_t byte)
{
    struct i2c_device *d = i2c_find(bus, byte >> 1);
    return d && d->start(d, byte & 1) ? d : NULL;
}

void i2c_sound(struct i2c_device *bus, uint64_t at, void *stereo, unsigned frames,
               unsigned rate)
{
    while (bus && !bus->sound)
        bus = bus->next;
    if (bus)
        bus->sound(bus, at, stereo, frames, rate);
    else
        memset(stereo, 0, frames * 4);
}

void i2c_free(struct i2c_device *bus)
{
    while (bus) {
        struct i2c_device *next = bus->next;
        free(bus);
        bus = next;
    }
}
