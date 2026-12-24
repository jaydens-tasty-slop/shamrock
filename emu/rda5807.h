/* SPDX-License-Identifier: GPL-2.0-or-later */
/* An RDA5807 FM radio with a few stations that don't exist, each playing a
 * few notes over and over. */
#ifndef SHAMROCK_RDA5807_H
#define SHAMROCK_RDA5807_H
#include "i2c.h"
#include "machine.h"

#define RDA5807_ADDRESS 0x10
struct i2c_device *rda5807_new(const struct machine *m);
#endif
