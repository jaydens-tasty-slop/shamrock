/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The Lark chip's USB device controller: a control endpoint and four others,
 * each with an IN and an OUT side. */
#ifndef SHAMROCK_LARKUSB_H
#define SHAMROCK_LARKUSB_H
#include "machine.h"
#include "usb.h"

#define LARKUSB_SIZE 0x1000u

struct larkusb;
/* wake: the chip gives the host a turn. */
struct larkusb *larkusb_new(struct machine *m, unsigned irq, void (*wake)(struct usb_port *));
struct usb_port *larkusb_port(struct larkusb *u);
void larkusb_reset(struct larkusb *u);
void larkusb_power(struct larkusb *u, bool clock, bool out_of_reset);  /* else: registers lost */
void larkusb_cable(struct larkusb *u, bool in);
uint32_t larkusb_read(struct larkusb *u, unsigned reg, unsigned size);
void larkusb_write(struct larkusb *u, unsigned reg, uint32_t v, unsigned size);
#endif
