/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The CST726 touch chip: one finger, in panel pixels. */
#ifndef SHAMROCK_CST726_H
#define SHAMROCK_CST726_H
#include "i2c.h"

#define CST726_ADDRESS 0x15
struct i2c_device *cst726_new(void);
void cst726_touch(struct i2c_device *d, int x, int y, bool down);
/* Its reset input; going high wakes it. */
void cst726_reset(struct i2c_device *d, bool high);
#endif
