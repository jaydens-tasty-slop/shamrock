/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The Actions "Lark" SoC, as far as Rockbox's own drivers use it. */
#ifndef SHAMROCK_LARK_H
#define SHAMROCK_LARK_H
#include "i2c.h"
#include "machine.h"

struct lark;
/* What differs per board. */
struct lark_board {
    unsigned width, height;
    unsigned te_period_us, te_high_us;      /* the panel's TE output */
    int pin_te, pin_panel_reset, pin_backlight, pwm_backlight;
    /* The PMU's ADC, channel n, 14 bits */
    unsigned (*adc)(struct lark *l, unsigned channel);
    /* An input pin's level, unless it is the TE. */
    bool (*pin)(struct lark *l, unsigned pin);
    /* A pin driven to a level. */
    void (*out)(struct lark *l, unsigned pin, bool high);
    void (*key)(struct lark *l, const char *name, bool down);
};
struct lark *lark_new(const struct lark_board *board, uint8_t *flash,
                      uint32_t flash_size, struct sdcard *card);
struct machine *lark_machine(struct lark *l);
/* The PMU's on/off key, and USB power in the socket. */
void lark_pmu_key(struct lark *l, bool down);
void lark_usb_power(struct lark *l, bool on);
/* A falling or rising edge on an input pin. */
void lark_pin_edge(struct lark *l, unsigned pin, bool rising);
/* The chips on I2C bus 0, freed with the machine; lark_i2c: the one at an
 * address, or NULL. */
void lark_attach_i2c(struct lark *l, struct i2c_device *d);
struct i2c_device *lark_i2c(struct lark *l, uint8_t address);
/* The board's timer: calls tick at guest time `at` (NEVER: not any more). */
void lark_board_timer(struct lark *l, uint64_t at, void (*tick)(struct lark *l));
/* The board's own bits: which keys are down. */
uint32_t *lark_keys(struct lark *l);
#endif
