/* SPDX-License-Identifier: GPL-2.0-or-later */
/* A chip on an I2C bus, as the bus's controller sees it. The chip's own
 * struct starts with this one. */
#ifndef SHAMROCK_I2C_H
#define SHAMROCK_I2C_H
#include <stdbool.h>
#include <stdint.h>

struct i2c_device {
    uint8_t address;                                /* 7 bits */
    bool (*start)(struct i2c_device *, bool read);  /* does it answer? */
    void (*write)(struct i2c_device *, uint8_t byte);
    uint8_t (*read)(struct i2c_device *);
};
#endif
