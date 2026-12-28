/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The SL6801 SoC and its sibling, the SL6806, as far as Rockbox's own
 * drivers use them. */
#ifndef SHAMROCK_SL6801_H
#define SHAMROCK_SL6801_H
#include "i2c.h"
#include "machine.h"

struct sl6801;
/* What differs per board. */
struct sl6801_board {
    unsigned width, height, col_offset, row_offset;
    unsigned corner_radius;         /* of the glass over the panel, 0: square corners */
    bool normal_inverted;
    unsigned lcd_byte_ns, lcd_div;  /* a byte of a frame's time at that divider */
    bool sl6806;                    /* the chip */
    bool lcd_quad;                  /* the panel's bus: commands in a header */
    unsigned te_period_us;          /* the panel's TE reaches the controller, so often; 0: it doesn't */
    unsigned backlight_pwm;         /* its PWM channel */
    unsigned panel_reset;           /* the pin, if not the chip's usual */
    unsigned i2c_bus;               /* the one its I2C chip is on */
    uint32_t firm;                  /* where the firmware is in the flash */
    uint32_t stock_firm_len;        /* what the partition table says; it names
                                       the board to Rockbox (the SL6801's) */
    uint32_t sp;                    /* the boot loader's stack (0: the chip's usual) */
    unsigned panel_select;          /* a pin that must be held low for the panel to
                                       listen, and only after its reset pin has
                                       pulsed; 0: it always listens */
    bool card_one_line;             /* DAT1 to DAT3 aren't wired */
    unsigned card_supply;           /* an output pin the SD card needs high, or 0 */
    /* ADC channel n, 12 bits */
    unsigned (*adc)(struct sl6801 *s, unsigned channel);
    /* A plain input pad nothing here drives: its level, given the pull
     * (-1 down, 0 none, 1 up). */
    bool (*pad)(struct sl6801 *s, unsigned bank, unsigned pin, int pull);
    /* Output latches set or cleared; NULL: nothing listens. */
    void (*out)(struct sl6801 *s, unsigned bank, uint32_t pins, bool high);
    void (*key)(struct sl6801 *s, const char *name, bool down);
};
struct sl6801 *sl6801_new(const struct sl6801_board *board, uint8_t *flash,
                          uint32_t flash_size, struct sdcard *card);
struct machine *sl6801_machine(struct sl6801 *s);
/* The PMU's key input (the centre key). */
void sl6801_pmu_key(struct sl6801 *s, bool down);
/* The chips on the board's i2c_bus, freed with the machine; sl6801_i2c: the
 * one at an address, or NULL. */
void sl6801_attach_i2c(struct sl6801 *s, struct i2c_device *d);
struct i2c_device *sl6801_i2c(struct sl6801 *s, uint8_t address);
/* The board's own bits: which keys are down. */
extern uint32_t *sl6801_keys(struct sl6801 *s);
#endif
