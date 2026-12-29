/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The Lark chip's Bluetooth: a controller with a processor of its own, which
 * shares memory with the core. Ours runs no code: the controller is btc.c. */
#ifndef SHAMROCK_LARKBT_H
#define SHAMROCK_LARKBT_H
#include "btc.h"
#include "machine.h"

struct larkbt;
struct larkbt *larkbt_new(struct machine *m, unsigned irq, void (*wake)(struct machine *));
void larkbt_free(struct larkbt *b);
struct btc *larkbt_controller(struct larkbt *b);
/* Rockbox loads the controller's code from the manufacturer's files in the
 * flash. Shamrock has none of those: here come two of the same names without
 * any code, where the flash holds nothing yet. */
void larkbt_files(uint8_t *nor, uint32_t size);
void larkbt_run(struct larkbt *b, bool on);     /* it has power, clocks and no reset */
void larkbt_doorbell(struct larkbt *b);
void larkbt_clear_irq(struct larkbt *b);
uint64_t larkbt_next(const struct larkbt *b);
void larkbt_turn(struct larkbt *b);
#endif
