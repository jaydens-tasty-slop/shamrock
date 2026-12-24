/* SPDX-License-Identifier: GPL-2.0-or-later */
/* A touch chip with FocalTech's FT5x06 register map, two fingers. */
#ifndef SHAMROCK_FT5X06_H
#define SHAMROCK_FT5X06_H
#include "i2c.h"

#define FT5X06_ADDRESS 0x38
struct i2c_device *ft5x06_new(uint8_t vendor);
void ft5x06_touch(struct i2c_device *d, unsigned finger, int x, int y, bool down);
unsigned ft5x06_fingers(const struct i2c_device *d);
/* Its reset pin. */
void ft5x06_reset(struct i2c_device *d, bool high);
#endif
