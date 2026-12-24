/* SPDX-License-Identifier: GPL-2.0-or-later */
/* A chip on an I2C bus, as the bus's controller sees it. The chip's own
 * struct starts with this one. A bus is a list of them. */
#ifndef SHAMROCK_I2C_H
#define SHAMROCK_I2C_H
#include <stdbool.h>
#include <stdint.h>

struct i2c_device {
    uint8_t address;                                /* 7 bits */
    bool (*start)(struct i2c_device *, bool read);  /* does it answer? */
    void (*write)(struct i2c_device *, uint8_t byte);
    uint8_t (*read)(struct i2c_device *);
    /* its analogue output from guest time `at` on; NULL: it has none */
    void (*sound)(struct i2c_device *, uint64_t at, int16_t *stereo,
                  unsigned frames, unsigned rate);
    struct i2c_device *next;                        /* on the same bus */
};
void i2c_attach(struct i2c_device **bus, struct i2c_device *d);
/* The chip at an address, or NULL. */
struct i2c_device *i2c_find(struct i2c_device *bus, uint8_t address);
/* A START and its address byte: the chip that answers, or NULL. */
struct i2c_device *i2c_start(struct i2c_device *bus, uint8_t byte);
/* What the chip with a sound output plays; silence without one. */
void i2c_sound(struct i2c_device *bus, uint64_t at, void *stereo, unsigned frames,
               unsigned rate);
void i2c_free(struct i2c_device *bus);
#endif
